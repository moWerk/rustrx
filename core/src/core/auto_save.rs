// SPDX-License-Identifier: GPL-3.0-or-later
//! Received pictures, videos, sounds and files saved by themselves into
//! the phone's folders (doctorflynt's wish, 0.8.7): "Save received media"
//! (Settings > App, off by default) and a room's own choice (Default,
//! Save, Do not save), kept on this device. Only what arrives after the
//! choice was made, never one's own, at most the UI's size limit, and not
//! where the room's pictures wait for a tap ("Load pictures and videos
//! automatically"): such a one is saved once the user loads it
//! ("auto_save_loaded"). The UI sends its part of the choice
//! ("auto_save_config"); without it nothing is saved. A file goes into the
//! UI's private staging folder first ("auto_saved"): the UI checks it as
//! it checks a file to open (OpenCheck) and places it ("place_saved"), or
//! drops it. A message decrypted only after the sync that brought it (its
//! keys came later) is seen when the SDK's redecryptor reports it, if it
//! was sent within AUTO_SAVE_LATE_WINDOW_MS. Two accounts in one room
//! save a file once in a process (`claim`).
//! (part of `impl Core`)

use super::*;
use super::timeline::{export_extension, export_names, export_new_file, mime_of, place_same_or_new_file};
use matrix_sdk::event_cache::RedecryptorReport;
use matrix_sdk::ruma::events::room::message::Relation;
use matrix_sdk::ruma::serde::Raw;
use std::collections::VecDeque;

/// Where the rooms' choices are kept, in the state store (a logout takes
/// them along with it), and the event ids saved already.
const AUTO_SAVE_STORE_KEY: &[u8] = b"rustrx.auto_save";
const AUTO_SAVED_STORE_KEY: &[u8] = b"rustrx.auto_saved";

/// A room's choice.
#[derive(Serialize, Deserialize, Clone, Copy, PartialEq, Eq, Debug, Default)]
#[serde(rename_all = "snake_case")]
pub(crate) enum Mode {
    /// as "Save received media" says
    #[default]
    Default,
    Save,
    Never,
}

impl Mode {
    fn from_name(name: &str) -> Option<Mode> {
        match name {
            "default" => Some(Mode::Default),
            "save" => Some(Mode::Save),
            "never" => Some(Mode::Never),
            _ => None,
        }
    }
    fn name(self) -> &'static str {
        match self {
            Mode::Default => "default",
            Mode::Save => "save",
            Mode::Never => "never",
        }
    }
}

/// A room's choice and when it was made (ms): only what was sent after it
/// counts, so a room back to Default does not save what came while it was
/// on Do not save.
#[derive(Serialize, Deserialize, Clone, Copy, PartialEq, Eq, Debug)]
pub(crate) struct Choice {
    mode: Mode,
    since: u64,
}

/// The UI's part ("auto_save_config"): the switch and when it went on, the
/// media autoload setting, the size limit and the staging folder.
#[derive(Clone, Debug, PartialEq)]
pub(crate) struct Config {
    on: bool,
    since: u64,
    autoload: String,
    max_bytes: u64,
    staging_dir: PathBuf,
}

pub(crate) struct AutoSave {
    config: std::sync::Mutex<Option<Config>>,
    /// one write of the choices or the saved ids at a time
    write: Mutex<()>,
    slots: tokio::sync::Semaphore,
}

impl Default for AutoSave {
    fn default() -> Self {
        AutoSave { config: std::sync::Mutex::new(None), write: Mutex::new(()),
                   slots: tokio::sync::Semaphore::new(AUTO_SAVE_FETCHES_AT_ONCE) }
    }
}

/// Whether a room's pictures and videos wait for a tap, as the UI's
/// app.mediaLoadsIn says (harbour-rustrx.qml, media-previews.js): "never",
/// or "private" outside direct chats and the rooms MSC4278 counts as
/// private (invite, knock, restricted, knock_restricted); any other value
/// loads.
fn held(autoload: &str, is_dm: bool, join_rule: &str) -> bool {
    match autoload {
        "never" => true,
        "private" => !(is_dm || matches!(join_rule, "invite" | "knock" | "restricted" | "knock_restricted")),
        _ => false,
    }
}

/// The files being saved or saved in this process, by any account's core
/// (room and event id): two accounts in one room saved the same file
/// twice (0.8.7). The oldest dropped past AUTO_SAVED_KEPT. A later start
/// does not know them; each account's store then still saves an event
/// once for itself.
static CLAIMED: std::sync::Mutex<VecDeque<String>> = std::sync::Mutex::new(VecDeque::new());

fn claim_key(room_id: &str, event_id: &str) -> String {
    format!("{room_id} {event_id}")
}

/// The file taken for this account; false when another account (or this
/// one) has it already.
fn claim(key: &str) -> bool {
    let mut claimed = CLAIMED.lock().unwrap_or_else(|e| e.into_inner());
    note_saved(&mut claimed, key)
}

/// Given back after it was not saved: another account may save it.
fn unclaim(key: &str) {
    CLAIMED.lock().unwrap_or_else(|e| e.into_inner()).retain(|k| k != key);
}

/// Whether a message decrypted late was sent recently enough to be saved.
fn late_enough(ts: u64, now: u64) -> bool {
    now.saturating_sub(ts) <= AUTO_SAVE_LATE_WINDOW_MS
}

/// Whether a message's raw content names a file (the sync handler's and the
/// late path's check before deserializing it whole).
fn names_a_file(raw: &Raw<OriginalSyncRoomMessageEvent>) -> bool {
    #[derive(Deserialize)]
    struct Content {
        msgtype: Option<String>,
    }
    raw.get_field::<String>("type").ok().flatten().as_deref() == Some("m.room.message")
        && raw.get_field::<Content>("content").ok().flatten().and_then(|c| c.msgtype)
            .is_some_and(|t| matches!(t.as_str(), "m.image" | "m.video" | "m.audio" | "m.file"))
}

/// What the choice needs to know of a received file.
#[derive(Clone, Copy, Debug)]
struct Received {
    ts: u64,
    size: Option<u64>,
    held: bool,
}

/// Whether a received file is saved: the room's choice, else the switch;
/// sent after the one that applies was made (a switch without its time
/// counts as off); not waiting for a tap; its size known and within the
/// limit (the size is the sender's word: the fetched bytes are counted
/// again).
fn wanted(cfg: &Config, choice: Option<Choice>, r: Received) -> bool {
    let since = match choice {
        Some(Choice { mode: Mode::Never, .. }) => return false,
        Some(Choice { mode: Mode::Save, since }) => since,
        _ if !cfg.on => return false,
        _ => cfg.since.max(choice.map_or(0, |c| c.since)),
    };
    since > 0 && r.ts >= since && !r.held && r.size.is_some_and(|s| s <= cfg.max_bytes)
}

/// `wanted`, and never in restricted mode (0.9.7): decrypted files would
/// leave the app for folders every app reads; the switch and the rooms'
/// choices stay as they are, for relaxed mode.
fn saved(cfg: &Config, choice: Option<Choice>, r: Received, restricted: bool) -> bool {
    !restricted && wanted(cfg, choice, r)
}

/// A message's file: its size and whether it is a voice message; None for
/// anything else (text, a location, a sticker) and for an edit.
fn media_of(content: &RoomMessageEventContent) -> Option<(Option<u64>, bool)> {
    if matches!(content.relates_to, Some(Relation::Replacement(_))) {
        return None;
    }
    let size = |s: Option<UInt>| s.map(u64::from);
    match &content.msgtype {
        MessageType::Image(c) => Some((size(c.info.as_ref().and_then(|i| i.size)), false)),
        MessageType::Video(c) => Some((size(c.info.as_ref().and_then(|i| i.size)), false)),
        MessageType::Audio(c) => Some((size(c.info.as_ref().and_then(|i| i.size)), c.voice.is_some())),
        MessageType::File(c) => Some((size(c.info.as_ref().and_then(|i| i.size)), false)),
        _ => None,
    }
}

/// A staged file: directly in a folder directly under `staging`, by plain
/// names only (no "..", no other folder).
fn staged_in(staging: &std::path::Path, path: &std::path::Path) -> bool {
    use std::path::Component;
    match path.strip_prefix(staging) {
        Ok(rest) => {
            let parts: Vec<Component> = rest.components().collect();
            parts.len() == 2 && parts.iter().all(|c| matches!(c, Component::Normal(_)))
        }
        Err(_) => false,
    }
}

impl Core {
    fn auto_save_config(&self) -> Option<Config> {
        self.auto_save.config.lock().ok().and_then(|c| c.clone())
    }

    /// "auto_save_config": the UI's part of the choice, for this login.
    pub(crate) fn set_auto_save_config(&self, on: bool, since: u64, autoload: &str, max_bytes: u64, staging_dir: &str) -> Result<()> {
        let staging_dir = PathBuf::from(staging_dir);
        if !staging_dir.is_absolute() {
            bail!("the staging folder is no absolute path");
        }
        let cfg = Config { on, since, autoload: autoload.to_owned(), max_bytes, staging_dir };
        tracing::info!(on, since, autoload, max_bytes, "auto save: config");
        if let Ok(mut c) = self.auto_save.config.lock() {
            *c = Some(cfg);
        }
        Ok(())
    }

    /// Received messages of every room, as the sync brings them (decrypted
    /// where the keys were there): a file to save is fetched beside the sync.
    pub(crate) fn install_auto_save_handler(&'static self, client: &Client) {
        client.add_event_handler(move |raw: Raw<OriginalSyncRoomMessageEvent>, room: Room| async move {
            // nothing chosen yet: not even deserialized
            if self.auto_save_config().is_none() || !names_a_file(&raw) {
                return;
            }
            let Ok(ev) = raw.deserialize() else { return };
            self.rt.spawn(async move {
                if let Err(e) = self.auto_save_received(&room, &ev, false).await {
                    tracing::info!(event = %ev.event_id, "auto save: {e:#}");
                }
            });
        });
    }

    /// Messages the SDK decrypted after their sync (the redecryptor, R2D2:
    /// their keys came later), in every room, one after another: each read
    /// from the event cache only (a key backup can resolve thousands; no
    /// fetch from the server), saved as one from the sync would be if it was
    /// sent within AUTO_SAVE_LATE_WINDOW_MS. For the login's life.
    pub(crate) async fn auto_save_late_task(&'static self, client: Client) {
        let Some(cache) = client.event_cache() else { return };
        let mut reports = cache.subscribe_to_decryption_reports();
        while let Some(report) = reports.next().await {
            let (room_id, events) = match report {
                Ok(RedecryptorReport::ResolvedUtds { room_id, events }) => (room_id, events),
                Ok(_) => continue,
                // more than the channel holds came at once: those are not seen
                Err(e) => {
                    tracing::info!("auto save: decryption reports missed ({e})");
                    continue;
                }
            };
            if self.auto_save_config().is_none() {
                continue;
            }
            let Some(room) = client.get_room(&room_id) else { continue };
            let Ok((room_cache, _handles)) = cache.room(&room_id).await else { continue };
            for event_id in events {
                let Ok(Some(event)) = room_cache.find_event(&event_id).await else { continue };
                let raw: Raw<OriginalSyncRoomMessageEvent> = event.raw().clone().cast_unchecked();
                if !names_a_file(&raw) {
                    continue;
                }
                let Ok(ev) = raw.deserialize() else { continue };
                if !late_enough(u64::from(ev.origin_server_ts.0), now_ms()) {
                    tracing::debug!(room = %room_id, event = %event_id, "auto save: decrypted late, too old");
                    continue;
                }
                tracing::info!(event = %event_id, "auto save: decrypted late");
                if let Err(e) = self.auto_save_received(&room, &ev, false).await {
                    tracing::info!(event = %event_id, "auto save: {e:#}");
                }
            }
        }
    }

    /// "auto_save_loaded": the user loaded a file the room's setting held
    /// back; it is saved now if the choice says so.
    pub(crate) async fn auto_save_loaded(&self, room_id: &str, event_id: &str) -> Result<()> {
        if self.auto_save_config().is_none() {
            return Ok(());
        }
        let room = self.room(room_id).await?;
        let event = room.load_or_fetch_event(&EventId::parse(event_id)?, None).await?;
        let Ok(ev) = serde_json::from_str::<OriginalSyncRoomMessageEvent>(event.raw().json().get()) else { return Ok(()) };
        self.auto_save_received(&room, &ev, true).await
    }

    /// One received message: fetched into the staging folder when the
    /// choice says so ("auto_saved"). loaded: the user loaded it (no hold).
    async fn auto_save_received(&self, room: &Room, ev: &OriginalSyncRoomMessageEvent, loaded: bool) -> Result<()> {
        let Some(cfg) = self.auto_save_config() else { return Ok(()) };
        let client = room.client();
        if client.user_id() == Some(&*ev.sender) {
            return Ok(());
        }
        let Some((size, voice)) = media_of(&ev.content) else { return Ok(()) };
        let choice = Self::auto_save_read(&client).await?.get(room.room_id().as_str()).copied();
        let held = !loaded && {
            let is_dm = room.is_direct().await.unwrap_or(false);
            held(&cfg.autoload, is_dm, join_rule_name(room.join_rule().as_ref()))
        };
        let received = Received { ts: u64::from(ev.origin_server_ts.0), size, held };
        if !saved(&cfg, choice, received, crate::restricted()) {
            tracing::debug!(room = %room.room_id(), event = %ev.event_id, ?received, "auto save: not wanted");
            return Ok(());
        }
        let event_id = ev.event_id.as_str();
        // another account in this room has it (or is fetching it)
        let key = claim_key(room.room_id().as_str(), event_id);
        if !claim(&key) {
            tracing::debug!(room = %room.room_id(), event = %event_id, "auto save: taken in this process already");
            return Ok(());
        }
        match self.auto_saved_mark(&client, event_id).await {
            Ok(true) => {}
            // this account saved it before: it stays taken
            Ok(false) => return Ok(()),
            Err(e) => {
                unclaim(&key);
                return Err(e);
            }
        }
        let staged = self.auto_save_fetch(room, ev, voice, &cfg).await;
        // not saved after all (a weak network, a logout): a later tap, or
        // another account, may try again
        if staged.is_err() {
            self.auto_saved_unmark(&client, event_id).await;
            unclaim(&key);
        }
        staged
    }

    /// The file fetched and written into the staging folder ("auto_saved").
    async fn auto_save_fetch(&self, room: &Room, ev: &OriginalSyncRoomMessageEvent, voice: bool, cfg: &Config) -> Result<()> {
        let client = room.client();
        let event_id = ev.event_id.as_str();
        let generation = self.generation().await;
        let _slot = self.auto_save.slots.acquire().await?;
        let msgtype = &ev.content.msgtype;
        let bytes = match msgtype {
            MessageType::Image(c) => Self::fetch_media(&client, c, false).await?,
            MessageType::Video(c) => Self::fetch_media(&client, c, false).await?,
            MessageType::Audio(c) => Self::fetch_media(&client, c, false).await?,
            MessageType::File(c) => Self::fetch_media(&client, c, false).await?,
            _ => return Ok(()),
        }
        .context("media not available")?;
        if bytes.len() as u64 > cfg.max_bytes {
            // (stays marked: it would be just as large again)
            tracing::info!(event = %event_id, bytes = bytes.len(), "auto save: larger than it said, not saved");
            return Ok(());
        }
        self.same_login(generation).await?;
        let (first, second) = export_names(Some(msgtype), event_id, export_extension(&bytes, mime_of(msgtype)));
        let safe: String = event_id.chars().filter(|c| c.is_ascii_alphanumeric()).collect();
        let dir = cfg.staging_dir.join(format!("auto-{safe}"));
        let path = tokio::task::spawn_blocking(move || export_new_file(&dir, &[&first, &second], &bytes))
            .await
            .map_err(|e| anyhow!("auto save: {e}"))??;
        tracing::info!(event = %event_id, "auto save: staged");
        self.emit(json!({"ev": "auto_saved", "room_id": room.room_id().as_str(), "event_id": event_id,
                         "path": path.to_string_lossy(), "voice": voice}));
        Ok(())
    }

    /// "place_saved": a staged file into the folder the UI picked for it, a
    /// new file under its name or, taken, with the event id before it, then
    /// that name numbered (place_names); a name that holds these very bytes
    /// already (a tap again, Save after a tap) is kept and answered instead
    /// of a new copy (place_same_or_new_file, the guards of
    /// export_new_file); the staged copy goes either way. Answered by
    /// "media_placed".
    pub(crate) async fn place_saved(&self, path: &str, dest_dir: &str, event_id: &str, auto: bool) -> Result<()> {
        let staging = self.auto_save_config().map(|c| c.staging_dir).context("no staging folder yet")?;
        let path = PathBuf::from(path);
        if !staged_in(&staging, &path) {
            bail!("not a staged file");
        }
        let name = path.file_name().and_then(|n| n.to_str()).context("no file name")?.to_owned();
        let names = place_names(&name, event_id);
        let dest = PathBuf::from(dest_dir);
        let staged = path.clone();
        let placed = tokio::task::spawn_blocking(move || -> Result<PathBuf> {
            let bytes = std::fs::read(&staged)?;
            place_same_or_new_file(&dest, &names, &bytes)
        })
        .await
        .map_err(|e| anyhow!("place: {e}"));
        tokio::fs::remove_file(&path).await.ok();
        if let Some(dir) = path.parent() {
            tokio::fs::remove_dir(dir).await.ok();
        }
        let placed = placed??;
        self.emit(json!({"ev": "media_placed", "event_id": event_id, "path": placed.to_string_lossy(), "auto": auto}));
        Ok(())
    }

    /// A room's choice: "auto_save" (`mode`: default, save, never).
    pub(crate) async fn auto_save(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let kept = Self::auto_save_read(&room.client()).await?;
        let mode = kept.get(room.room_id().as_str()).map_or(Mode::Default, |c| c.mode);
        self.emit(json!({"ev": "auto_save", "room_id": room.room_id().as_str(), "mode": mode.name()}));
        Ok(())
    }

    /// A room's new choice, from now on.
    pub(crate) async fn set_auto_save(&self, room_id: &str, mode: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let mode = Mode::from_name(mode).with_context(|| format!("not a choice: {mode}"))?;
        let client = room.client();
        {
            let _one = self.auto_save.write.lock().await;
            let mut kept = Self::auto_save_read(&client).await?;
            kept.insert(room.room_id().to_string(), Choice { mode, since: now_ms() });
            client.state_store().set_custom_value_no_read(AUTO_SAVE_STORE_KEY, serde_json::to_vec(&kept)?).await?;
        }
        tracing::info!(mode = mode.name(), "auto save: set");
        self.auto_save(room_id).await
    }

    async fn auto_save_read(client: &Client) -> Result<HashMap<String, Choice>> {
        match client.state_store().get_custom_value(AUTO_SAVE_STORE_KEY).await? {
            Some(bytes) => Ok(serde_json::from_slice(&bytes).unwrap_or_else(|e| {
                tracing::info!("auto save: kept choices unreadable, none kept: {e}");
                HashMap::new()
            })),
            None => Ok(HashMap::new()),
        }
    }

    /// The event noted as saved; false when it was already (the sync and a
    /// tap, or the sync bringing it again, save it once).
    async fn auto_saved_mark(&self, client: &Client, event_id: &str) -> Result<bool> {
        let _one = self.auto_save.write.lock().await;
        let mut saved: std::collections::VecDeque<String> = match client.state_store().get_custom_value(AUTO_SAVED_STORE_KEY).await? {
            Some(bytes) => serde_json::from_slice(&bytes).unwrap_or_default(),
            None => Default::default(),
        };
        if !note_saved(&mut saved, event_id) {
            return Ok(false);
        }
        client.state_store().set_custom_value_no_read(AUTO_SAVED_STORE_KEY, serde_json::to_vec(&saved)?).await?;
        Ok(true)
    }
}

impl Core {
    /// The event taken out of the saved ones again.
    async fn auto_saved_unmark(&self, client: &Client, event_id: &str) {
        let _one = self.auto_save.write.lock().await;
        let Ok(Some(bytes)) = client.state_store().get_custom_value(AUTO_SAVED_STORE_KEY).await else { return };
        let mut saved: std::collections::VecDeque<String> = serde_json::from_slice(&bytes).unwrap_or_default();
        saved.retain(|s| s != event_id);
        if let Ok(v) = serde_json::to_vec(&saved) {
            client.state_store().set_custom_value_no_read(AUTO_SAVED_STORE_KEY, v).await.ok();
        }
    }
}

/// The event id into the saved ones, the oldest dropped past
/// AUTO_SAVED_KEPT; false when it was there.
/// The names a saved copy may take, in order: its own, with the event id's
/// letters and digits before it, then that one as `-2`, `-3` ... before
/// the extension (account::numbered_names), PLACE_NAMES in all.
fn place_names(name: &str, event_id: &str) -> Vec<String> {
    let safe: String = event_id.chars().filter(|c| c.is_ascii_alphanumeric()).collect();
    let mut names = vec![name.to_owned()];
    names.extend(super::account::numbered_names(&format!("{safe}-{name}"), PLACE_NAMES - 1));
    names
}

/// How many names a saved copy may try before place_saved gives up.
const PLACE_NAMES: usize = 100;

fn note_saved(saved: &mut std::collections::VecDeque<String>, event_id: &str) -> bool {
    if saved.iter().any(|s| s == event_id) {
        return false;
    }
    saved.push_back(event_id.to_owned());
    while saved.len() > AUTO_SAVED_KEPT {
        saved.pop_front();
    }
    true
}

fn now_ms() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cfg(on: bool, since: u64) -> Config {
        Config { on, since, autoload: "always".into(), max_bytes: 100, staging_dir: PathBuf::from("/s") }
    }
    fn got(ts: u64, size: Option<u64>) -> Received {
        Received { ts, size, held: false }
    }

    /// Off by default: the switch saves only what came after it went on, a
    /// room's choice beats it either way, and a room back to Default does
    /// not save what came while it was something else.
    /// Planted-bug: `r.ts > since`, or the room's Save ignored while the
    /// switch is off, or Default without the room's own time.
    #[test]
    fn the_choice_and_its_time_decide() {
        assert!(!wanted(&cfg(false, 0), None, got(50, Some(1))));
        assert!(!wanted(&cfg(false, 10), None, got(50, Some(1))));
        assert!(wanted(&cfg(true, 10), None, got(10, Some(1))));
        assert!(!wanted(&cfg(true, 10), None, got(9, Some(1))));
        // on, but without the time it went on: nothing
        assert!(!wanted(&cfg(true, 0), None, got(50, Some(1))));
        let save = Choice { mode: Mode::Save, since: 20 };
        assert!(wanted(&cfg(false, 0), Some(save), got(20, Some(1))));
        assert!(!wanted(&cfg(false, 0), Some(save), got(19, Some(1))));
        let never = Choice { mode: Mode::Never, since: 1 };
        assert!(!wanted(&cfg(true, 1), Some(never), got(50, Some(1))));
        let back = Choice { mode: Mode::Default, since: 40 };
        assert!(!wanted(&cfg(true, 10), Some(back), got(30, Some(1))));
        assert!(wanted(&cfg(true, 10), Some(back), got(40, Some(1))));
    }

    /// Restricted mode saves nothing, the switch on or a room on Save;
    /// relaxed is `wanted` as it was.
    /// Planted-bug: `saved` ignores `restricted`, or a room's Save wins over it.
    #[test]
    fn restricted_mode_saves_nothing() {
        let save = Choice { mode: Mode::Save, since: 1 };
        assert!(saved(&cfg(true, 1), None, got(5, Some(1)), false));
        assert!(!saved(&cfg(true, 1), None, got(5, Some(1)), true));
        assert!(saved(&cfg(false, 0), Some(save), got(5, Some(1)), false));
        assert!(!saved(&cfg(false, 0), Some(save), got(5, Some(1)), true));
    }

    /// The size must be known and within the limit; a held one waits.
    /// Planted-bug: `is_none_or` for the size, or `s < max_bytes`.
    #[test]
    fn unknown_large_and_held_files_are_not_saved() {
        let c = cfg(true, 1);
        assert!(wanted(&c, None, got(5, Some(100))));
        assert!(!wanted(&c, None, got(5, Some(101))));
        assert!(!wanted(&c, None, got(5, None)));
        assert!(!wanted(&c, None, Received { ts: 5, size: Some(1), held: true }));
    }

    /// The same rule as the UI's app.mediaLoadsIn: never holds everything,
    /// private holds all but direct chats and invite-only rooms, always and
    /// an unknown value hold nothing.
    /// Planted-bug: "private" holding invite-only rooms, or an unknown
    /// value as "never".
    #[test]
    fn held_as_the_ui_loads() {
        assert!(held("never", true, "invite"));
        assert!(!held("private", true, "public"));
        assert!(!held("private", false, "invite"));
        assert!(held("private", false, "public"));
        // MSC4278's private rooms (media-previews.js privateRoom)
        assert!(!held("private", false, "knock"));
        assert!(!held("private", false, "restricted"));
        assert!(!held("private", false, "knock_restricted"));
        // no join rule known: public, as the MSC says
        assert!(held("private", false, ""));
        assert!(held("private", false, "custom"));
        assert!(!held("always", false, "public"));
        assert!(!held("", false, "public"));
    }

    /// Pictures, videos, sounds and files only; voice is told; an edit
    /// never. Planted-bug: the Replacement check dropped (an edited
    /// caption saved the file again), or voice always false.
    #[test]
    fn only_files_and_not_their_edits() {
        let parse = |v: Value| serde_json::from_value::<RoomMessageEventContent>(v).unwrap();
        let image = parse(json!({"msgtype": "m.image", "body": "a.jpg", "url": "mxc://a/b", "info": {"size": 7}}));
        assert_eq!(media_of(&image), Some((Some(7), false)));
        let voice = parse(json!({"msgtype": "m.audio", "body": "v.ogg", "url": "mxc://a/b",
                                 "org.matrix.msc3245.voice": {}}));
        assert_eq!(media_of(&voice), Some((None, true)));
        assert_eq!(media_of(&parse(json!({"msgtype": "m.text", "body": "hi"}))), None);
        let edit = parse(json!({"msgtype": "m.image", "body": "* a.jpg", "url": "mxc://a/b",
                                "m.new_content": {"msgtype": "m.image", "body": "a.jpg", "url": "mxc://a/b"},
                                "m.relates_to": {"rel_type": "m.replace", "event_id": "$x"}}));
        assert_eq!(media_of(&edit), None);
    }

    /// place_saved takes only a file in a folder of its own under the
    /// staging folder. Planted-bug: `starts_with` alone (a ".." or a file
    /// deeper down passes).
    #[test]
    fn only_staged_files_are_placed() {
        let s = std::path::Path::new("/cache/saving");
        assert!(staged_in(s, std::path::Path::new("/cache/saving/x1/a.jpg")));
        assert!(!staged_in(s, std::path::Path::new("/cache/saving/a.jpg")));
        assert!(!staged_in(s, std::path::Path::new("/cache/saving/x1/y/a.jpg")));
        assert!(!staged_in(s, std::path::Path::new("/cache/saving/../x1/a.jpg")));
        assert!(!staged_in(s, std::path::Path::new("/cache/saving/x1/../../etc")));
        assert!(!staged_in(s, std::path::Path::new("/home/x1/a.jpg")));
    }

    /// A file saved again (a tap again, Save after a tap) is the one saved
    /// before: no error, no second copy, the same path. The jp26's log, tap
    /// twice, gave a "<event id>-" copy, then "entity already exists".
    /// Planted-bug: place with export_new_file again, or compare only the
    /// size (a different file of the same size taken as this one).
    #[test]
    fn the_same_file_again_is_the_one_saved() {
        let dir = crate::testutil::test_path("place-same").join("Rustrx");
        let names = place_names("log.txt", "$ev1:x");
        let first = place_same_or_new_file(&dir, &names, b"the log").unwrap();
        assert_eq!(first, dir.join("log.txt"));
        for _ in 0..3 {
            assert_eq!(place_same_or_new_file(&dir, &names, b"the log").unwrap(), first);
        }
        assert_eq!(std::fs::read_dir(&dir).unwrap().count(), 1);
        // same size, other bytes: another file, under the next name
        let other = place_same_or_new_file(&dir, &names, b"the lag").unwrap();
        assert_eq!(other, dir.join("ev1x-log.txt"));
        assert_eq!(std::fs::read(&first).unwrap(), b"the log");
        // and that one, again, is itself
        assert_eq!(place_same_or_new_file(&dir, &names, b"the lag").unwrap(), other);
        std::fs::remove_dir_all(dir.parent().unwrap()).ok();
    }

    /// A different file under the name gets the next free one: with the
    /// event id before it, then numbered before the extension; never
    /// "entity already exists" while a name is free, and past the last name
    /// an error that says so. Planted-bug: only the two names of before
    /// (the third different file fails with AlreadyExists), or a number
    /// after the extension.
    #[test]
    fn a_different_file_gets_a_free_name() {
        let base = crate::testutil::test_path("place-other");
        let dir = base.join("Rustrx");
        let names = place_names("log.txt", "$ev1:x");
        assert_eq!(names.len(), PLACE_NAMES);
        assert_eq!(&names[..3], &["log.txt", "ev1x-log.txt", "ev1x-log-2.txt"]);
        assert_eq!(names[PLACE_NAMES - 1], format!("ev1x-log-{}.txt", PLACE_NAMES - 1));
        for i in 0..PLACE_NAMES {
            let p = place_same_or_new_file(&dir, &names, format!("file {i}").as_bytes()).unwrap();
            assert_eq!(p, dir.join(&names[i]));
        }
        let full = place_same_or_new_file(&dir, &names, b"one more").unwrap_err().to_string();
        assert!(full.contains("no free name"), "{full}");
        assert!(!full.contains("already exists"), "{full}");
        // every one of them is still itself
        assert_eq!(place_same_or_new_file(&dir, &names, b"file 57").unwrap(), dir.join(&names[57]));
        std::fs::remove_dir_all(&base).ok();
    }

    /// A name that is a link (even to these very bytes), a FIFO or a
    /// folder is not the file saved before: never followed, never waited
    /// on, the next name taken; the folder itself a link is refused.
    /// Planted-bug: open the name without O_NOFOLLOW (the link to the same
    /// bytes is answered), or without O_NONBLOCK (the FIFO hangs the test).
    #[test]
    fn a_link_or_fifo_is_not_the_file() {
        let base = crate::testutil::test_path("place-link");
        let (dir, private) = (base.join("Rustrx"), base.join("private"));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::create_dir_all(&private).unwrap();
        std::fs::write(private.join("secret"), b"the log").unwrap();
        std::os::unix::fs::symlink(private.join("secret"), dir.join("log.txt")).unwrap();
        let fifo = std::ffi::CString::new(dir.join("ev1x-log.txt").to_str().unwrap()).unwrap();
        assert_eq!(unsafe { libc::mkfifo(fifo.as_ptr(), 0o600) }, 0);
        std::fs::create_dir(dir.join("ev1x-log-2.txt")).unwrap();
        let names = place_names("log.txt", "$ev1:x");
        let p = place_same_or_new_file(&dir, &names, b"the log").unwrap();
        assert_eq!(p, dir.join("ev1x-log-3.txt"));
        assert_eq!(std::fs::read(&p).unwrap(), b"the log");
        // the folder swapped for a link to the private one
        let linked = base.join("Linked");
        std::os::unix::fs::symlink(&private, &linked).unwrap();
        assert!(place_same_or_new_file(&linked, &names, b"x").is_err());
        assert!(!private.join("log.txt").exists());
        std::fs::remove_dir_all(&base).ok();
    }

    /// Two accounts' cores in one process save an event once; given back
    /// after a failure, the other may take it. Planted-bug: no claim (each
    /// account's own store alone let both save), or unclaim leaving it.
    #[test]
    fn one_file_once_across_accounts() {
        let key = claim_key("!r:x", "$claim-test-1");
        assert!(claim(&key));
        assert!(!claim(&key));
        // another room's event of the same id is another file
        assert!(claim(&claim_key("!other:x", "$claim-test-1")));
        unclaim(&key);
        assert!(claim(&key));
    }

    /// A message decrypted late is saved only when sent within the window.
    /// Planted-bug: `<` instead of `<=`, or the window ignored (a key
    /// backup's whole history saved).
    #[test]
    fn late_decryptions_only_recent() {
        let now = 10 * AUTO_SAVE_LATE_WINDOW_MS;
        assert!(late_enough(now, now));
        assert!(late_enough(now - AUTO_SAVE_LATE_WINDOW_MS, now));
        assert!(!late_enough(now - AUTO_SAVE_LATE_WINDOW_MS - 1, now));
        // a clock ahead of ours: not old
        assert!(late_enough(now + 5000, now));
    }

    /// Only file messages pass before the whole event is read. Planted-bug:
    /// the type check dropped (an m.room.encrypted with a msgtype field).
    #[test]
    fn only_file_messages_are_read() {
        let raw = |v: Value| Raw::<OriginalSyncRoomMessageEvent>::from_json(serde_json::value::to_raw_value(&v).unwrap());
        assert!(names_a_file(&raw(json!({"type": "m.room.message", "content": {"msgtype": "m.image"}}))));
        assert!(names_a_file(&raw(json!({"type": "m.room.message", "content": {"msgtype": "m.file"}}))));
        assert!(!names_a_file(&raw(json!({"type": "m.room.message", "content": {"msgtype": "m.text"}}))));
        assert!(!names_a_file(&raw(json!({"type": "m.room.encrypted", "content": {"msgtype": "m.image"}}))));
        assert!(!names_a_file(&raw(json!({"type": "m.room.message", "content": {}}))));
    }

    /// Each event is saved once, and the list stays bounded. Planted-bug:
    /// no check for one there, or `pop_back`.
    #[test]
    fn an_event_is_saved_once() {
        let mut saved = std::collections::VecDeque::new();
        assert!(note_saved(&mut saved, "$a"));
        assert!(!note_saved(&mut saved, "$a"));
        for i in 0..AUTO_SAVED_KEPT {
            note_saved(&mut saved, &format!("$n{i}"));
        }
        assert_eq!(saved.len(), AUTO_SAVED_KEPT);
        assert!(!saved.contains(&"$a".to_owned()));
        assert_eq!(saved.back().map(String::as_str), Some(format!("$n{}", AUTO_SAVED_KEPT - 1).as_str()));
    }
}
