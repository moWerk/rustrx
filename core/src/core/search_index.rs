// SPDX-License-Identifier: GPL-3.0-or-later
//! The search index (0.9.3): the SDK's index per room (matrix-sdk's
//! experimental-search, tantivy), on disk in the store's folder, encrypted
//! under a key derived from the store's key. The SDK puts into it every
//! message the event cache gets (sync, a room's paging, a late
//! decryption); a backfill of our own pages the history of the encrypted
//! rooms back to their start, while the phone charges on Wi-Fi, a batch at
//! a time. The search across rooms (message_search.rs) takes the index's
//! finds as candidates beside its scan of the newest messages, each one
//! read again from the store and matched as the scan matches.
//! (part of `impl Core`; the items it uses live in core.rs)
//!
//! Why our own backfill: the SDK's (EventCache::run_search_backfill) runs
//! only with its automatic back-pagination, which also pages every room
//! for its latest event and its read receipts; and paging through a room's
//! event cache keeps what was paged in memory until the room's last
//! subscriber goes. Here each batch is a /messages request of its own
//! (Room::messages, decrypted), its events saved beside the room's
//! timeline in the event cache's store (save_event: what the index needs
//! to find an event's edits, and what a search reads a hit's text from),
//! then given to the index. The open timeline never sees them.
//!
//! Nothing here logs a term, a message or an event id.

use std::collections::{BTreeMap, HashMap};
use std::path::{Path, PathBuf};

use matrix_sdk::cross_process_lock::MappedCrossProcessLockState;
use matrix_sdk::room::MessagesOptions;
use matrix_sdk::ruma::api::client::filter::RoomEventFilter;
use matrix_sdk::search_index::SearchIndexStoreKind;
use zeroize::Zeroizing;

use super::message_search::{matches, message_of, Hit, Msg};
use super::*;

/// The index's folder, in the store's: whatever removes the store
/// (logout, the server ending the session, a lost key) removes the index.
pub(crate) const SEARCH_INDEX_DIR: &str = "search-index";
/// In that folder: the backfill's progress (in the state store) belongs to
/// this index. A progress without it is from an index that was removed.
const INDEX_MARKER: &str = "rustrx-index-v1";
/// The backfill's progress per room, and its switch, in the state store
/// (encrypted with the store, gone with it).
const PROGRESS_KEY: &[u8] = b"rustrx-search-backfill";
const OFF_KEY: &[u8] = b"rustrx-search-backfill-off";
/// The key's derivation: HKDF-SHA256 of the store's key, with a salt and
/// an info of its own, so the index's key is none of the store's keys
/// (the databases' wrapping key is an HKDF of the same bytes under the
/// SDK's labels, session.json's seal another).
const KEY_SALT: &[u8] = b"rustrx-search-index";
const KEY_INFO: &[u8] = b"rustrx search index key v1";
/// Events asked per /messages request, the pause after each batch, how
/// often a backfill that waits looks at the phone again, and how often
/// one that has finished looks for new rooms.
const BACKFILL_BATCH: u32 = 100;
const BACKFILL_PAUSE: Duration = Duration::from_secs(2);
const BACKFILL_WAIT: Duration = Duration::from_secs(60);
const BACKFILL_IDLE: Duration = Duration::from_secs(30 * 60);
/// After a batch the server refused for its rate limit (429), the backfill
/// rests this long, doubling with each refusal in a row up to
/// BACKFILL_LIMITED_MAX (or until the next wake: the switch, charging on
/// Wi-Fi again); a batch that goes through starts over. The SDK itself
/// retries a limited request for many minutes first (Beeper, 12-29: about
/// 50 such answers an hour, all night).
const BACKFILL_LIMITED_FIRST: Duration = Duration::from_secs(60 * 60);
const BACKFILL_LIMITED_MAX: Duration = Duration::from_secs(16 * 60 * 60);

/// The rest after the `n`th rate-limited batch in a row (1 the first).
fn limited_rest(n: u32) -> Duration {
    BACKFILL_LIMITED_FIRST.saturating_mul(1u32 << n.saturating_sub(1).min(8)).min(BACKFILL_LIMITED_MAX)
}
/// What the server sends of a room's history: messages (encrypted or
/// not), stickers and redactions; no state, no reactions.
const BACKFILL_TYPES: [&str; 4] = ["m.room.encrypted", "m.room.message", "m.sticker", "m.room.redaction"];
/// The index's finds read per search, newest first.
const INDEX_CANDIDATES: usize = 300;

/// A switch or the battery's state changed: a waiting backfill looks
/// again (every core's; each reads its own switch).
static BACKFILL_WAKE: tokio::sync::Notify = tokio::sync::Notify::const_new();

/// The index's key: 32 bytes of HKDF-SHA256 over the store's key, as hex
/// (the SDK takes a high-entropy string and expands it with its own HKDF
/// into an AES-256-CTR key and an HMAC-SHA256 key).
pub(crate) fn index_key(store_key: &str) -> Zeroizing<String> {
    let hk = hkdf::Hkdf::<sha2_11::Sha256>::new(Some(KEY_SALT), store_key.as_bytes());
    let mut okm = Zeroizing::new([0u8; 32]);
    hk.expand(KEY_INFO, okm.as_mut_slice()).expect("32 bytes is a valid HKDF-SHA256 length");
    Zeroizing::new(okm.iter().map(|b| format!("{b:02x}")).collect())
}

pub(crate) fn index_dir(store_dir: &Path) -> PathBuf {
    store_dir.join(SEARCH_INDEX_DIR)
}

/// The store's folder holds a store: anything in it but the index's
/// folder. An index folder alone (written late, after a wipe) must not
/// make the next login's new store look like an old unencrypted one
/// (store_passphrase), nor the account's state "unencrypted".
pub(crate) fn store_in_use(store_dir: &Path) -> bool {
    std::fs::read_dir(store_dir)
        .map(|rd| rd.filter_map(|e| e.ok()).any(|e| e.file_name() != SEARCH_INDEX_DIR))
        .unwrap_or(false)
}

/// 32 random bytes as hex, for an index that lives one run (no store key).
fn run_key() -> Option<Zeroizing<String>> {
    use std::io::Read;
    let mut bytes = Zeroizing::new([0u8; 32]);
    std::fs::File::open("/dev/urandom").ok()?.read_exact(bytes.as_mut_slice()).ok()?;
    Some(Zeroizing::new(bytes.iter().map(|b| format!("{b:02x}")).collect()))
}

/// Where and how the client keeps its index. A store made anew (no event
/// cache database yet) has no index of an earlier one: a folder left over
/// (a wipe while a commit ran) goes first. Without the store's key (a
/// store from before sailfish-secrets) the index is encrypted under a key
/// of this run only, and emptied at every start: the SDK's other choice,
/// an index in memory, would grow with every message as long as Rustrx
/// runs.
pub(crate) fn store_kind(store_dir: &Path, store_key: Option<&str>) -> SearchIndexStoreKind {
    let dir = index_dir(store_dir);
    if !store_dir.join(EVENT_CACHE_DB).exists() || store_key.is_none() {
        std::fs::remove_dir_all(&dir).ok();
    }
    match store_key.map(index_key).or_else(run_key) {
        Some(key) => SearchIndexStoreKind::EncryptedDirectory(dir, key.to_string()),
        // no randomness: nothing on disk, and nothing kept either
        None => SearchIndexStoreKind::InMemory,
    }
}

/// The phone charges: a supply that is not the battery is online.
/// `supplies`: each one's type and online file, as /sys/class/power_supply
/// has them.
pub(crate) fn charging(supplies: &[(String, String)]) -> bool {
    supplies.iter().any(|(kind, online)| kind.trim() != "Battery" && online.trim() == "1")
}

/// The default route goes out through Wi-Fi (wlan*), from /proc/net/route:
/// a VPN's or a cable's default route is not Wi-Fi, nor is none.
pub(crate) fn on_wifi(route: &str) -> bool {
    route.lines().skip(1).any(|line| {
        let f: Vec<&str> = line.split_whitespace().collect();
        // Iface Destination Gateway Flags ...: 0.0.0.0, flag RTF_UP
        f.len() > 3
            && f[1] == "00000000"
            && u32::from_str_radix(f[3], 16).is_ok_and(|flags| flags & 1 == 1)
            && f[0].starts_with("wlan")
    })
}

/// TEST ONLY: whether the three test switches below (environment
/// variables) count. Set at the backfill's start from the dev-commands
/// file in the data folder (as dev_ring); off before that and without it.
static DEV_ENV: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

/// A test switch's value, only with dev commands on.
fn dev_env(name: &str) -> Option<String> {
    if !DEV_ENV.load(std::sync::atomic::Ordering::Relaxed) {
        return None;
    }
    std::env::var(name).ok()
}

/// Charging and on Wi-Fi, read from the files (both readable inside the
/// sandbox). TEST ONLY (dev commands on): RUSTRX_INDEX_ALWAYS=1 skips the check.
fn phone_allows() -> bool {
    if dev_env("RUSTRX_INDEX_ALWAYS").is_some_and(|v| v == "1") {
        return true;
    }
    let supplies: Vec<(String, String)> = std::fs::read_dir("/sys/class/power_supply")
        .map(|rd| {
            rd.filter_map(|e| e.ok())
                .map(|e| {
                    let p = e.path();
                    (std::fs::read_to_string(p.join("type")).unwrap_or_default(),
                     std::fs::read_to_string(p.join("online")).unwrap_or_default())
                })
                .collect()
        })
        .unwrap_or_default();
    charging(&supplies) && on_wifi(&std::fs::read_to_string("/proc/net/route").unwrap_or_default())
}

/// One batch's events and where its time went: the request, the saving
/// into the store, the index.
struct BatchTimes {
    events: usize,
    utd: usize,
    saved: usize,
    net_ms: u64,
    store_ms: u64,
    index_ms: u64,
}

/// An event without the relations the server bundled into it
/// (`unsigned.m.relations`), as the event cache stores its own (they go
/// stale with the next reaction or edit).
fn strip_relations(ev: &mut matrix_sdk::deserialized_responses::TimelineEvent) {
    use matrix_sdk::deserialized_responses::TimelineEventKind;
    fn strip<T>(raw: &mut matrix_sdk::ruma::serde::Raw<T>) {
        let Ok(mut v) = serde_json::from_str::<Value>(raw.json().get()) else { return };
        let removed = v.get_mut("unsigned").and_then(Value::as_object_mut).and_then(|u| u.remove("m.relations")).is_some();
        if removed {
            if let Ok(r) = matrix_sdk::ruma::serde::Raw::from_json_string(v.to_string()) {
                *raw = r;
            }
        }
    }
    match &mut ev.kind {
        TimelineEventKind::Decrypted(d) => {
            d.unsigned_encryption_info = None;
            strip(&mut d.event);
        }
        TimelineEventKind::UnableToDecrypt { event, .. } | TimelineEventKind::PlainText { event } => strip(event),
    }
}

/// The newest events a search scans per room: SEARCH_ROOM_EVENTS. TEST
/// ONLY: RUSTRX_SEARCH_SCAN sets fewer, so that the index's finds beyond
/// the scan show on a phone whose rooms the scan reads whole.
pub(crate) fn scan_room_events() -> usize {
    dev_env("RUSTRX_SEARCH_SCAN").and_then(|v| v.parse().ok()).unwrap_or(SEARCH_ROOM_EVENTS).min(SEARCH_ROOM_EVENTS)
}

/// A room's history is done when the server gives no older token, the
/// start; or when a batch brought nothing and the token did not move (a
/// server that would page in place forever). An empty batch with a new
/// token (a page of events the filter left out) goes on.
pub(crate) fn batch_done(from: Option<&str>, end: Option<&str>, events: usize) -> bool {
    end.is_none() || (events == 0 && end == from)
}

/// How far a room's history went into the index.
#[derive(Serialize, Deserialize, Default, Clone, Debug, PartialEq)]
pub(crate) struct RoomProgress {
    /// the token the next older batch starts from (none before the first)
    #[serde(default)]
    from: Option<String>,
    /// the oldest message's time reached, ms
    #[serde(default)]
    oldest: Option<u64>,
    /// back to the room's start
    #[serde(default)]
    done: bool,
}

#[derive(Serialize, Deserialize, Default, Clone, Debug, PartialEq)]
pub(crate) struct Progress {
    #[serde(default)]
    rooms: BTreeMap<String, RoomProgress>,
}

/// The room the next batch is for: of `rooms` (the encrypted rooms we
/// are in, newest first), not done, the one not begun yet, else the one
/// whose history reached the least far back. So every room is indexed
/// back to one date before any goes further. The open room too: the
/// batches never touch its timeline.
pub(crate) fn next_room<'a>(p: &Progress, rooms: &'a [String]) -> Option<&'a String> {
    let open = rooms.iter().filter(|r| !p.rooms.get(*r).is_some_and(|rp| rp.done));
    let mut best: Option<(&String, u64)> = None;
    for r in open {
        let reached = p.rooms.get(r).and_then(|rp| rp.oldest).unwrap_or(u64::MAX);
        if best.is_none_or(|(_, b)| reached > b) {
            best = Some((r, reached));
        }
    }
    best.map(|(r, _)| r)
}

/// How far back every one of `rooms` is indexed: All when each reached
/// its start, else the date all of them reached (the newest of the
/// unfinished rooms' oldest), none while one has not begun.
#[derive(Debug, PartialEq)]
pub(crate) enum BackTo {
    All,
    Date(u64),
    NotYet,
}

pub(crate) fn back_to(p: &Progress, rooms: &[String]) -> BackTo {
    let mut date: Option<u64> = None;
    for r in rooms {
        match p.rooms.get(r) {
            Some(rp) if rp.done => {}
            Some(RoomProgress { oldest: Some(t), .. }) => date = Some(date.map_or(*t, |d| d.max(*t))),
            _ => return BackTo::NotYet,
        }
    }
    date.map_or(BackTo::All, BackTo::Date)
}

/// The index's query for a term's words: each token a word holds (letters
/// and digits, as the index cut the messages), every one required. No
/// character of the term reaches the query parser's syntax (a colon, a
/// quote, a minus), so a term never means a field, a phrase or a negation.
/// None when no word has a token.
pub(crate) fn index_query(words: &[String]) -> Option<String> {
    let tokens: Vec<String> = words
        .iter()
        .flat_map(|w| w.split(|c: char| !c.is_alphanumeric()).filter(|t| !t.is_empty()).map(str::to_lowercase).collect::<Vec<_>>())
        .collect();
    (!tokens.is_empty()).then(|| tokens.iter().map(|t| format!("+\"{t}\"")).collect::<Vec<_>>().join(" "))
}

/// A find of the index as a hit: the index gives the newest valid edit's
/// event for an edited message, which stands for its original (its id,
/// sender and time, the edit's text), as the scan shows it; an edit by
/// someone else, or without its original, is none. The text must match
/// the words as the scan matches them (the index matches whole words).
pub(crate) fn hit_of(room_id: &str, found: Msg, original: Option<Msg>, words: &[String]) -> Option<Hit> {
    let hit = match (&found.replaces, original) {
        (None, _) => Hit { room_id: room_id.to_owned(), event_id: found.event_id, sender: found.sender, ts: found.ts, body: found.body },
        (Some(target), Some(o)) if o.event_id == *target && o.sender == found.sender && o.replaces.is_none() => {
            Hit { room_id: room_id.to_owned(), event_id: o.event_id, sender: o.sender, ts: o.ts, body: found.body }
        }
        _ => return None,
    };
    matches(words, &hit.body).then_some(hit)
}

/// The scan's hits and the index's as one list, newest first, each message
/// once (the scan's copy kept), at most SEARCH_DEVICE_MAX.
pub(crate) fn merge_phone(scan: Vec<Hit>, index: Vec<Hit>) -> Vec<Hit> {
    let mut seen: std::collections::HashSet<String> = scan.iter().map(|h| h.event_id.clone()).collect();
    let mut all = scan;
    for h in index {
        if seen.insert(h.event_id.clone()) {
            all.push(h);
        }
    }
    all.sort_by(|a, b| b.ts.cmp(&a.ts));
    all.truncate(SEARCH_DEVICE_MAX);
    all
}

/// The index's folders of rooms the client no longer knows (forgotten):
/// every subfolder named as a room id that `known` refuses. The marker and
/// anything else stay.
pub(crate) fn stale_rooms(dir: &Path, known: impl Fn(&RoomId) -> bool) -> Vec<PathBuf> {
    let Ok(rd) = std::fs::read_dir(dir) else { return Vec::new() };
    rd.filter_map(|e| e.ok())
        .filter(|e| e.file_type().is_ok_and(|t| t.is_dir()))
        .filter_map(|e| {
            let name = e.file_name().to_str()?.to_owned();
            let id = RoomId::parse(&name).ok()?;
            (!known(&id)).then(|| e.path())
        })
        .collect()
}

/// The bytes of the files under a folder, its subfolders' too; what
/// cannot be read counts nothing (the index's size, storage_info).
pub(crate) fn dir_size(p: &Path) -> u64 {
    std::fs::read_dir(p)
        .map(|rd| {
            rd.filter_map(|e| e.ok())
                .map(|e| match e.metadata() {
                    Ok(m) if m.is_dir() => dir_size(&e.path()),
                    Ok(m) => m.len(),
                    Err(_) => 0,
                })
                .sum()
        })
        .unwrap_or(0)
}

/// The encrypted rooms we are in, newest first. TEST ONLY:
/// RUSTRX_INDEX_ROOM keeps one room (the network tests' DM).
fn backfill_rooms(client: &Client) -> Vec<String> {
    let only = dev_env("RUSTRX_INDEX_ROOM").filter(|r| !r.is_empty());
    let mut rooms: Vec<Room> = client
        .joined_rooms()
        .into_iter()
        .filter(|r| r.encryption_state().is_encrypted())
        .filter(|r| only.as_deref().is_none_or(|o| r.room_id().as_str() == o))
        .collect();
    rooms.sort_by_key(|r| std::cmp::Reverse(r.recency_stamp()));
    rooms.into_iter().map(|r| r.room_id().to_string()).collect()
}

impl Core {
    fn index_path(&self) -> PathBuf {
        index_dir(&self.data_dir.join(STORE_DIR))
    }

    async fn backfill_off(client: &Client) -> bool {
        matches!(client.state_store().get_custom_value(OFF_KEY).await, Ok(Some(_)))
    }

    async fn load_progress(client: &Client) -> Progress {
        match client.state_store().get_custom_value(PROGRESS_KEY).await {
            Ok(Some(bytes)) => serde_json::from_slice(&bytes).unwrap_or_default(),
            _ => Progress::default(),
        }
    }

    async fn save_progress(client: &Client, p: &Progress) {
        if let Ok(bytes) = serde_json::to_vec(p) {
            if let Err(e) = client.state_store().set_custom_value_no_read(PROGRESS_KEY, bytes).await {
                tracing::warn!("search index: progress not saved: {e}");
            }
        }
    }

    /// "search_index": the backfill's switch for this account (`backfill`,
    /// kept in its store; on unless turned off), answered by "storage".
    pub(crate) async fn search_index_config(&self, backfill: Option<bool>) -> Result<()> {
        let client = self.client().await?;
        match backfill {
            Some(false) => client.state_store().set_custom_value_no_read(OFF_KEY, b"1".to_vec()).await?,
            Some(true) => {
                client.state_store().remove_custom_value(OFF_KEY).await?;
            }
            None => {}
        }
        if backfill.is_some() {
            tracing::info!(on = backfill, "search index: backfill switched");
            BACKFILL_WAKE.notify_waiters();
        }
        self.storage_info().await
    }

    /// The index's part of "storage": its size on disk, the backfill's
    /// switch, whether the phone lets it run now (charging on Wi-Fi), and
    /// how far back the encrypted rooms are indexed ("index_all", or
    /// "index_back_to" in ms, null before every room had a batch).
    /// "index_on_disk": false without the store's key (an index of this run
    /// only, no backfill).
    pub(crate) async fn index_storage(&self, client: &Client) -> Value {
        let dir = self.index_path();
        let size = tokio::task::spawn_blocking(move || dir_size(&dir)).await.unwrap_or(0);
        let p = Self::load_progress(client).await;
        let rooms = backfill_rooms(client);
        let (all, date) = match back_to(&p, &rooms) {
            BackTo::All => (true, None),
            BackTo::Date(d) => (false, Some(d)),
            BackTo::NotYet => (false, None),
        };
        json!({
            "search_index": size,
            "index_on_disk": crate::store_key().is_some(),
            "index_backfill": !Self::backfill_off(client).await,
            "index_phone_ready": phone_allows(),
            "index_all": all,
            "index_back_to": date,
        })
    }

    /// The backfill, for as long as this login lives (a login task): the
    /// encrypted rooms' history into the index, one batch every
    /// BACKFILL_PAUSE while the switch is on and the phone charges on
    /// Wi-Fi; it waits otherwise, and goes on where it stopped (the
    /// progress in the state store), also after a restart. None without
    /// the store's key: that index lives one run.
    pub(crate) async fn search_backfill(&'static self, client: Client) {
        if crate::store_key().is_none() || client.event_cache().is_none() {
            return;
        }
        let flag = |d: &std::path::Path| d.join("dev-commands").exists();
        let root = self.data_dir.parent().and_then(std::path::Path::parent);
        DEV_ENV.store(flag(&self.data_dir) || root.is_some_and(flag), std::sync::atomic::Ordering::Relaxed);
        let dir = self.index_path();
        let mut p = Self::load_progress(&client).await;
        // a progress whose index went (the marker with it): from the start
        if !dir.join(INDEX_MARKER).exists() {
            if !p.rooms.is_empty() {
                tracing::info!("search index: new index, its backfill starts again");
            }
            p = Progress::default();
            Self::save_progress(&client, &p).await;
            if std::fs::create_dir_all(&dir).and_then(|()| std::fs::write(dir.join(INDEX_MARKER), b"")).is_err() {
                tracing::warn!("search index: no marker written, no backfill");
                return;
            }
        }
        // forgotten rooms' indexes go
        let stale = stale_rooms(&dir, |id| client.get_room(id).is_some());
        for d in &stale {
            std::fs::remove_dir_all(d).ok();
        }
        if !stale.is_empty() {
            tracing::info!(rooms = stale.len(), "search index: forgotten rooms' indexes removed");
        }
        // what the log said last: once per change
        let mut said = "";
        // rate-limited batches in a row (limited_rest)
        let mut limited = 0u32;
        loop {
            let rooms = backfill_rooms(&client);
            // rooms left meanwhile: their progress goes
            p.rooms.retain(|r, _| rooms.contains(r));
            if Self::backfill_off(&client).await || !phone_allows() {
                if said != "wait" {
                    tracing::info!("search index: backfill waits (off, or not charging on Wi-Fi)");
                    said = "wait";
                }
                let _ = tokio::time::timeout(BACKFILL_WAIT, BACKFILL_WAKE.notified()).await;
                continue;
            }
            let Some(room_id) = next_room(&p, &rooms).cloned() else {
                if said != "done" {
                    tracing::info!(rooms = rooms.len(), "search index: every encrypted room indexed back to its start");
                    said = "done";
                }
                let _ = tokio::time::timeout(BACKFILL_IDLE, BACKFILL_WAKE.notified()).await;
                continue;
            };
            if said != "run" {
                tracing::info!(rooms = rooms.len(), "search index: backfill runs");
                said = "run";
            }
            let t = std::time::Instant::now();
            let mut rp = p.rooms.get(&room_id).cloned().unwrap_or_default();
            match self.backfill_batch(&client, &room_id, &mut rp).await {
                Ok(b) => {
                    tracing::debug!(target: "rustrx::perf", events = b.events, utd = b.utd, saved = b.saved, done = rp.done,
                                    net_ms = b.net_ms, store_ms = b.store_ms, index_ms = b.index_ms,
                                    ms = t.elapsed().as_millis() as u64, "search_backfill_batch");
                    p.rooms.insert(room_id, rp);
                    Self::save_progress(&client, &p).await;
                    limited = 0;
                }
                Err(e) => {
                    // the status only: a request's error can name its URL
                    // (the room, the token)
                    let status = e
                        .downcast_ref::<matrix_sdk::Error>()
                        .and_then(|e| e.as_client_api_error())
                        .map(|c| c.status_code);
                    if status.is_some_and(|s| s.as_u16() == 429) {
                        limited = limited.saturating_add(1);
                        let rest = limited_rest(limited);
                        tracing::info!(minutes = rest.as_secs() / 60, "search index: the server limits requests (429), the backfill rests");
                        said = "";
                        let _ = tokio::time::timeout(rest, BACKFILL_WAKE.notified()).await;
                        continue;
                    }
                    let why = status.map(|s| s.to_string()).unwrap_or_else(|| "no answer, or the store or index refused".to_owned());
                    tracing::info!("search index: a batch failed, again later: {why}");
                    let _ = tokio::time::timeout(BACKFILL_WAIT, BACKFILL_WAKE.notified()).await;
                    continue;
                }
            }
            tokio::time::sleep(BACKFILL_PAUSE).await;
        }
    }

    /// One batch of a room's history, older than where it stopped: asked
    /// from the server (decrypted with the keys the phone has), saved into
    /// the event cache's store beside the room's timeline, given to the
    /// index. The events and the undecryptable among them.
    async fn backfill_batch(&self, client: &Client, room_id: &str, rp: &mut RoomProgress) -> Result<BatchTimes> {
        let id = RoomId::parse(room_id)?;
        let room = client.get_room(&id).context("unknown room")?;
        let mut opts = MessagesOptions::backward().from(rp.from.as_deref());
        opts.limit = UInt::from(BACKFILL_BATCH);
        let mut filter = RoomEventFilter::default();
        filter.types = Some(BACKFILL_TYPES.iter().map(|t| (*t).to_owned()).collect());
        opts.filter = filter;
        let t = std::time::Instant::now();
        let msgs = room.messages(opts).await?;
        let net_ms = t.elapsed().as_millis() as u64;
        let t = std::time::Instant::now();
        let events = msgs.chunk.len();
        let utd = msgs.chunk.iter().filter(|e| e.kind.is_utd()).count();
        let oldest = msgs.chunk.iter().filter_map(|e| e.timestamp()).map(|t| u64::from(t.get())).min();
        let cache = client.event_cache().context("no event cache")?;
        let (room_cache, _handles) = cache.room(&id).await?;
        let mut saved = 0;
        for ev in &msgs.chunk {
            let Some(event_id) = ev.event_id() else { continue };
            // what the store has stays (the room's own rows, which the
            // event cache keeps without bundled relations), unless only
            // this copy could be decrypted
            if room_cache.find_event(&event_id).await.ok().flatten().is_some_and(|had| !had.kind.is_utd() || ev.kind.is_utd()) {
                continue;
            }
            let mut ev = ev.clone();
            strip_relations(&mut ev);
            // the store's lock for one write at a time: the event cache's
            // own writes go between them
            let state = client.event_cache_store().lock().await?;
            let store = match &state {
                MappedCrossProcessLockState::Clean(s) | MappedCrossProcessLockState::Dirty(s) => s,
            };
            store.save_event(&id, ev).await?;
            saved += 1;
        }
        let store_ms = t.elapsed().as_millis() as u64;
        let t = std::time::Instant::now();
        let rules = room.clone_info().room_version_rules_or_default().redaction;
        // the index's commit blocks its thread (tantivy, the SDK's "TODO:
        // This is blocking"): the runtime's worker is handed over first
        let index = async {
            client.search_index().lock().await.bulk_handle_timeline_event(msgs.chunk.into_iter(), &room_cache, &id, &rules).await
        };
        tokio::task::block_in_place(|| self.rt.block_on(index))?;
        let index_ms = t.elapsed().as_millis() as u64;
        rp.done = batch_done(rp.from.as_deref(), msgs.end.as_deref(), events);
        rp.from = msgs.end;
        rp.oldest = match (rp.oldest, oldest) {
            (Some(a), Some(b)) => Some(a.min(b)),
            (a, b) => a.or(b),
        };
        Ok(BatchTimes { events, utd, saved, net_ms, store_ms, index_ms })
    }

    /// The index's finds for a search: the joined rooms' indexes asked for
    /// `words` (whole words), newest first, at most INDEX_CANDIDATES; each
    /// read from the event cache's store and kept when its text matches.
    /// Stops early when a newer ask came. The hits and the finds read.
    pub(crate) async fn index_hits(&self, client: &Client, words: &[String], ask: u64) -> (Vec<Hit>, usize) {
        let Some(query) = index_query(words) else { return (Vec::new(), 0) };
        let Some(cache) = client.event_cache() else { return (Vec::new(), 0) };
        let mut found = Vec::new();
        let mut pages = Box::pin(client.search_messages(query).build());
        while let Some(page) = pages.next().await {
            match page {
                Ok(page) => found.extend(page),
                // the parser's error can quote the query: not logged
                Err(_) => {
                    tracing::info!("search index: the index could not search");
                    break;
                }
            }
            if found.len() >= INDEX_CANDIDATES || self.search_ask.load(std::sync::atomic::Ordering::Acquire) != ask {
                break;
            }
        }
        drop(pages);
        found.truncate(INDEX_CANDIDATES);
        let read = found.len();
        let mut rooms: HashMap<OwnedRoomId, Option<matrix_sdk::event_cache::RoomEventCache>> = HashMap::new();
        let mut hits = Vec::new();
        let mut missing = 0;
        for (room_id, _, event_id) in found {
            if self.search_ask.load(std::sync::atomic::Ordering::Acquire) != ask {
                break;
            }
            let room_cache = match rooms.get(&room_id) {
                Some(c) => c.clone(),
                None => {
                    let c = cache.room(&room_id).await.ok().map(|(c, _)| c);
                    rooms.insert(room_id.clone(), c.clone());
                    c
                }
            };
            let Some(room_cache) = room_cache else { continue };
            let json_of = |e: matrix_sdk::deserialized_responses::TimelineEvent| e.raw().json().get().to_owned();
            let Some(ev) = room_cache.find_event(&event_id).await.ok().flatten() else {
                // in the index, gone from the store (a room's cache cleared)
                missing += 1;
                continue;
            };
            let Some(m) = message_of(&json_of(ev)) else { continue };
            let original = match m.replaces.as_deref().map(EventId::parse) {
                Some(Ok(orig)) => room_cache.find_event(&orig).await.ok().flatten().map(json_of).and_then(|j| message_of(&j)),
                _ => None,
            };
            if let Some(h) = hit_of(room_id.as_str(), m, original, words) {
                hits.push(h);
            }
        }
        if missing > 0 {
            tracing::info!(missing, "search index: finds no longer in the store");
        }
        (hits, read)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A rate-limited backfill rests an hour, then two, four, ... at most
    /// sixteen. Planted-bug: the plain BACKFILL_WAIT (a minute) after a 429,
    /// or no cap (days).
    #[test]
    fn a_rate_limited_backfill_rests_long() {
        let h = Duration::from_secs(3600);
        assert_eq!(limited_rest(1), h);
        assert_eq!(limited_rest(2), 2 * h);
        assert_eq!(limited_rest(4), 8 * h);
        assert_eq!(limited_rest(5), 16 * h);
        assert_eq!(limited_rest(40), 16 * h);
    }
    use crate::testutil::peak_kib;

    const STORE_KEY: &str = "00112233445566778899aabbccddeeff0123456789abcdeffedcba9876543210";

    /// The index's key is the HKDF of the store's key under its own labels:
    /// fixed for a key (the index opens again after a restart), never the
    /// store's key or its plain hash, another for another key. The known
    /// answer pins the derivation: a change of it would make every index
    /// unreadable (the SDK then removes and builds it anew).
    /// Planted-bug: hand the SDK the store's key itself, or derive with
    /// another salt or info (the known answer fails).
    #[test]
    fn the_index_key_is_derived() {
        let k = index_key(STORE_KEY);
        assert_eq!(k.len(), 64);
        assert!(k.bytes().all(|b| b.is_ascii_hexdigit()));
        assert_ne!(k.as_str(), STORE_KEY);
        assert_eq!(*index_key(STORE_KEY), *k, "the same key every time");
        assert_ne!(*index_key("ffeeddccbbaa99887766554433221100fedcba98765432100123456789abcdef"), *k);
        // not the store's key's unkeyed hash either
        use sha2_11::Digest;
        let plain: String = sha2_11::Sha256::digest(STORE_KEY.as_bytes()).iter().map(|b| format!("{b:02x}")).collect();
        assert_ne!(k.as_str(), plain);
        assert_eq!(k.as_str(), KNOWN_INDEX_KEY);
    }
    /// index_key(STORE_KEY), computed once with the labels above
    const KNOWN_INDEX_KEY: &str = "e430687089e414cf7a17c44e4dde0b03317c1e42397822dc668a247be3caa529";

    /// The index lives in the store's folder, so every removal of the store
    /// (logout, session ended, a lost key: wipe_local_data, prove_store_key)
    /// removes it; a new store gets no index left from an earlier one, and
    /// without the store's key the index of an earlier run goes.
    /// Planted-bug: put the index beside the store instead of in it, or
    /// keep a leftover index for a new store.
    #[test]
    fn the_index_goes_with_the_store() {
        let data = crate::testutil::test_path("index-test");
        let store = data.join(STORE_DIR);
        std::fs::create_dir_all(index_dir(&store).join("!r:x")).unwrap();
        assert!(index_dir(&store).starts_with(&store));
        // a store with its databases keeps its index
        std::fs::write(store.join(EVENT_CACHE_DB), b"").unwrap();
        let kind = store_kind(&store, Some(STORE_KEY));
        assert!(index_dir(&store).join("!r:x").exists());
        match kind {
            SearchIndexStoreKind::EncryptedDirectory(d, key) => {
                assert_eq!(d, index_dir(&store));
                assert_eq!(key, *index_key(STORE_KEY));
            }
            other => panic!("not encrypted on disk: {other:?}"),
        }
        // the store removed as wipe_local_data removes it: the index too
        std::fs::remove_dir_all(&store).unwrap();
        assert!(!index_dir(&store).exists());
        // a leftover index in a new store (no event cache yet) goes
        std::fs::create_dir_all(index_dir(&store).join("!r:x")).unwrap();
        store_kind(&store, Some(STORE_KEY));
        assert!(!index_dir(&store).exists());
        // without the store's key: an earlier run's index goes, a key of
        // this run, never one derived from nothing
        std::fs::write(store.join(EVENT_CACHE_DB), b"").unwrap();
        std::fs::create_dir_all(index_dir(&store).join("!r:x")).unwrap();
        match store_kind(&store, None) {
            SearchIndexStoreKind::EncryptedDirectory(_, key) => {
                assert_eq!(key.len(), 64);
                assert_ne!(key, *index_key(""));
            }
            other => panic!("not encrypted on disk: {other:?}"),
        }
        assert!(!index_dir(&store).join("!r:x").exists());
        std::fs::remove_dir_all(&data).ok();
    }

    /// Only forgotten rooms' folders go; the marker and other files stay.
    /// Planted-bug: remove every room folder, or the marker.
    #[test]
    fn forgotten_rooms_indexes_go() {
        let dir = crate::testutil::test_path("index-stale");
        for d in ["!keep:x", "!gone:x", "not-a-room"] {
            std::fs::create_dir_all(dir.join(d)).unwrap();
        }
        std::fs::write(dir.join(INDEX_MARKER), b"").unwrap();
        let stale = stale_rooms(&dir, |id| id.as_str() == "!keep:x");
        assert_eq!(stale, vec![dir.join("!gone:x")]);
        std::fs::remove_dir_all(&dir).ok();
    }

    /// Charging: any supply but the battery online. Wi-Fi: the default
    /// route, up, through wlan*.
    /// Planted-bug: count the battery's online, or take any route's
    /// interface (the local net's route over wlan0 while the default goes
    /// through a VPN).
    #[test]
    fn charging_on_wifi() {
        let s = |v: &[(&str, &str)]| v.iter().map(|(a, b)| (format!("{a}\n"), format!("{b}\n"))).collect::<Vec<_>>();
        assert!(!charging(&s(&[("Battery", "1"), ("USB", "0"), ("Mains", "0")])));
        assert!(charging(&s(&[("Battery", "0"), ("USB", "1")])));
        assert!(charging(&s(&[("Battery", "0"), ("Wireless", "1")])));
        assert!(!charging(&[]));
        let head = "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n";
        let wifi = format!("{head}wlan0\t00000000\t01B0A8C0\t0003\t0\t0\t0\t00000000\t0\t0\t0\nwlan0\t00B0A8C0\t00000000\t0001\t0\t0\t0\t00FFFFFF\t0\t0\t0\n");
        assert!(on_wifi(&wifi));
        let vpn = format!("{head}tun0\t00000000\t00000000\t0001\t0\t0\t0\t00000000\t0\t0\t0\nwlan0\t00B0A8C0\t00000000\t0001\t0\t0\t0\t00FFFFFF\t0\t0\t0\n");
        assert!(!on_wifi(&vpn));
        let mobile = format!("{head}rmnet_data0\t00000000\t00000000\t0001\t0\t0\t0\t00000000\t0\t0\t0\n");
        assert!(!on_wifi(&mobile));
        let down = format!("{head}wlan0\t00000000\t01B0A8C0\t0002\t0\t0\t0\t00000000\t0\t0\t0\n");
        assert!(!on_wifi(&down));
        assert!(!on_wifi(""));
    }

    fn rp(oldest: Option<u64>, done: bool) -> RoomProgress {
        RoomProgress { from: Some("t".into()), oldest, done }
    }

    /// Rooms not begun first (newest first), then the one reached least far
    /// back; done rooms never. "Indexed back to" is the
    /// date every room reached.
    /// Planted-bug: pick the room reached furthest back (min for max), or
    /// let back_to take the oldest date of all.
    #[test]
    fn rooms_go_back_together() {
        let rooms: Vec<String> = ["!a:x", "!b:x", "!c:x"].iter().map(|s| s.to_string()).collect();
        let mut p = Progress::default();
        assert_eq!(next_room(&p, &rooms).map(String::as_str), Some("!a:x"));
        assert_eq!(back_to(&p, &rooms), BackTo::NotYet);
        p.rooms.insert("!a:x".into(), rp(Some(500), false));
        p.rooms.insert("!b:x".into(), rp(Some(800), false));
        assert_eq!(next_room(&p, &rooms).map(String::as_str), Some("!c:x"));
        p.rooms.insert("!c:x".into(), rp(Some(300), true));
        assert_eq!(next_room(&p, &rooms).map(String::as_str), Some("!b:x"));
        assert_eq!(back_to(&p, &rooms), BackTo::Date(800));
        p.rooms.insert("!b:x".into(), rp(Some(100), true));
        assert_eq!(back_to(&p, &rooms), BackTo::Date(500));
        p.rooms.insert("!a:x".into(), rp(Some(50), true));
        assert_eq!(next_room(&p, &rooms), None);
        assert_eq!(back_to(&p, &rooms), BackTo::All);
    }

    /// A room is done at its start (no older token), or when an empty batch
    /// left the token where it was; an empty batch with a new token goes on.
    /// Planted-bug: take an empty batch for the start (a page the filter
    /// emptied would end the room's backfill for good).
    #[test]
    fn done_only_at_the_start() {
        assert!(batch_done(Some("a"), None, 100));
        assert!(batch_done(None, None, 0));
        assert!(!batch_done(Some("a"), Some("b"), 100));
        assert!(!batch_done(Some("a"), Some("b"), 0));
        assert!(!batch_done(None, Some("b"), 0));
        assert!(batch_done(Some("b"), Some("b"), 0));
    }

    /// The store's folder with only an index folder in it holds no store.
    /// Planted-bug: count the index folder (the next login would then take
    /// the new store for an old unencrypted one and leave it unencrypted).
    #[test]
    fn an_index_folder_alone_is_no_store() {
        let store = crate::testutil::test_path("index-inuse").join(STORE_DIR);
        assert!(!store_in_use(&store));
        std::fs::create_dir_all(index_dir(&store).join("!r:x")).unwrap();
        assert!(!store_in_use(&store));
        std::fs::write(store.join(EVENT_CACHE_DB), b"").unwrap();
        assert!(store_in_use(&store));
        std::fs::remove_dir_all(store.parent().unwrap()).ok();
    }

    /// Every token of every word, required, quoted, in lower case; nothing
    /// of the parser's syntax gets through.
    /// Planted-bug: hand the words to the parser as typed (a colon names
    /// a field, a leading minus negates, OR by default).
    #[test]
    fn the_query_is_only_tokens() {
        let w = message_search::words_of("Hello body:x -NOT \"quoted\" http://a.b/c?d=1 ä");
        assert_eq!(index_query(&w).unwrap(),
                   "+\"hello\" +\"body\" +\"x\" +\"not\" +\"quoted\" +\"http\" +\"a\" +\"b\" +\"c\" +\"d\" +\"1\" +\"ä\"");
        assert_eq!(index_query(&message_search::words_of("?! ...")), None);
        assert_eq!(index_query(&[]), None);
    }

    fn m(id: &str, sender: &str, ts: u64, body: &str, replaces: Option<&str>) -> Msg {
        Msg { room_id: None, event_id: id.into(), sender: sender.into(), ts, body: body.into(), replaces: replaces.map(str::to_owned) }
    }

    /// A find that is an edit stands for its original: its id, sender and
    /// time, the edit's text; someone else's edit or a missing original is
    /// none; the text must hold the words as the scan matches them.
    /// Planted-bug: keep the edit's own id (the merge then lists the
    /// message twice), or drop the sender check.
    #[test]
    fn an_index_find_maps_to_its_original() {
        let w = message_search::words_of("banana");
        let h = hit_of("!r:x", m("$e", "@a:x", 9, "fresh banana", Some("$o")), Some(m("$o", "@a:x", 1, "old", None)), &w).unwrap();
        assert_eq!((h.event_id.as_str(), h.ts, h.body.as_str()), ("$o", 1, "fresh banana"));
        assert!(hit_of("!r:x", m("$e", "@m:x", 9, "banana", Some("$o")), Some(m("$o", "@a:x", 1, "old", None)), &w).is_none());
        assert!(hit_of("!r:x", m("$e", "@a:x", 9, "banana", Some("$o")), None, &w).is_none());
        assert!(hit_of("!r:x", m("$e", "@a:x", 9, "banana", Some("$o")), Some(m("$x", "@a:x", 1, "old", None)), &w).is_none());
        // whole word found by the index, but the scan's rule decides
        assert!(hit_of("!r:x", m("$p", "@a:x", 2, "bananas", None), None, &message_search::words_of("bananas split")).is_none());
        assert_eq!(hit_of("!r:x", m("$p", "@a:x", 2, "Banana split", None), None, &w).unwrap().event_id, "$p");
    }

    fn hit(id: &str, ts: u64, body: &str) -> Hit {
        Hit { room_id: "!r:x".into(), event_id: id.into(), sender: "@a:x".into(), ts, body: body.into() }
    }

    /// One list, newest first, each message once, the scan's copy kept,
    /// at most SEARCH_DEVICE_MAX.
    /// Planted-bug: keep the index's copy, or both.
    #[test]
    fn scan_and_index_merge_once() {
        let got = merge_phone(vec![hit("$b", 5, "scan"), hit("$a", 9, "a")], vec![hit("$b", 5, "index"), hit("$c", 1, "c"), hit("$c", 1, "c")]);
        assert_eq!(got.iter().map(|h| h.event_id.as_str()).collect::<Vec<_>>(), vec!["$a", "$b", "$c"]);
        assert_eq!(got[1].body, "scan");
        let many: Vec<Hit> = (0..SEARCH_DEVICE_MAX as u64 + 5).map(|i| hit(&format!("$i{i}"), i, "x")).collect();
        let got = merge_phone(Vec::new(), many);
        assert_eq!(got.len(), SEARCH_DEVICE_MAX);
        assert_eq!(got[0].ts, SEARCH_DEVICE_MAX as u64 + 4);
    }

    /// The index's size per 1000 messages, its speed and its peak memory,
    /// the SDK's encrypted index on its own: ROOMS rooms of PER_ROOM
    /// messages of 6 to 20 words each (a vocabulary of 20 000 words, some
    /// far more often than others), added in batches of BACKFILL_BATCH as
    /// the backfill adds them, then searched. Run alone, on a desktop:
    /// cargo test --release -- --ignored index_size_and_speed --test-threads=1 --nocapture
    #[test]
    #[ignore]
    fn index_size_and_speed() {
        use matrix_sdk::ruma::{MilliSecondsSinceUnixEpoch, OwnedEventId, OwnedUserId};
        use matrix_sdk_search::index::builder::RoomIndexBuilder;
        use matrix_sdk_search::index::{IndexableEvent, RoomIndexOperation};
        let rooms: u64 = std::env::var("INDEX_ROOMS").ok().and_then(|v| v.parse().ok()).unwrap_or(5);
        let per_room: u64 = std::env::var("INDEX_PER_ROOM").ok().and_then(|v| v.parse().ok()).unwrap_or(10_000);
        let dir = crate::testutil::test_path("index-size");
        let key = index_key(STORE_KEY);
        // a small LCG: the same texts every run
        let mut seed: u64 = 0x2545F4914F6CDD1D;
        let mut next = move || {
            seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            seed >> 33
        };
        let word = |n: u64| -> String {
            let syl = ["ka", "lo", "mi", "ne", "ru", "sa", "to", "vi", "ze", "po", "an", "er", "is", "ul"];
            let mut w = String::new();
            let mut n = n + 1;
            while n > 0 {
                w.push_str(syl[(n % syl.len() as u64) as usize]);
                n /= syl.len() as u64;
            }
            w
        };
        std::fs::write("/proc/self/clear_refs", "5").ok();
        let base = peak_kib();
        let t = std::time::Instant::now();
        let mut total = 0u64;
        for r in 0..rooms {
            let room = RoomId::parse(format!("!room{r}:example.org")).unwrap();
            let mut index = RoomIndexBuilder::new_on_disk(dir.clone(), room).encrypted(key.as_str()).build().unwrap();
            let mut ops = Vec::new();
            for i in 0..per_room {
                let words = 6 + next() % 15;
                // a skewed choice: small numbers (common words) far more often
                let body: Vec<String> = (0..words).map(|_| { let a = next() % 20_000; word(a * (next() % 20_000) / 20_000) }).collect();
                let id = OwnedEventId::try_from(format!("${:043}", r * 1_000_000 + i)).unwrap();
                let sender = OwnedUserId::try_from(format!("@user{}:example.org", next() % 20)).unwrap();
                let ts = MilliSecondsSinceUnixEpoch(UInt::new(1_700_000_000_000 + i * 60_000).unwrap());
                ops.push(RoomIndexOperation::Add(IndexableEvent::new(id.clone(), id, sender, Some(ts), body.join(" "))));
                if ops.len() == BACKFILL_BATCH as usize {
                    index.bulk_execute(std::mem::take(&mut ops)).unwrap();
                }
            }
            if !ops.is_empty() {
                index.bulk_execute(ops).unwrap();
            }
            total += per_room;
        }
        let add_ms = t.elapsed().as_millis();
        let add_peak = peak_kib() - base;
        let size = dir_size(&dir);
        // searching: every room opened anew, two words, newest 100
        std::fs::write("/proc/self/clear_refs", "5").ok();
        let base = peak_kib();
        let t = std::time::Instant::now();
        let mut found = 0;
        let mut open = Vec::new();
        for r in 0..rooms {
            let room = RoomId::parse(format!("!room{r}:example.org")).unwrap();
            let index = RoomIndexBuilder::new_on_disk(dir.clone(), room).encrypted(key.as_str()).build().unwrap();
            found += index.search(&format!("+\"{}\" +\"{}\"", word(3), word(7)), 100, None).unwrap().events.len();
            open.push(index);
        }
        let search_ms = t.elapsed().as_millis();
        let search_peak = peak_kib() - base;
        println!("index_size: rooms={rooms} messages={total} bytes={size} bytes_per_1000={}", size * 1000 / total.max(1));
        println!("index_size: add ms={add_ms} per_1000_ms={} peak_kib={add_peak}", add_ms as u64 * 1000 / total.max(1));
        println!("index_size: open+search all rooms ms={search_ms} found={found} peak_kib_open_indexes={search_peak}");
        drop(open);
        std::fs::remove_dir_all(&dir).ok();
    }

}
