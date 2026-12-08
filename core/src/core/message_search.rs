// SPDX-License-Identifier: GPL-3.0-or-later
//! Search across all rooms (the main page's pulley, 0.9): the messages
//! this phone has (the SDK's event cache, decrypted, so encrypted rooms
//! too, but only what was synced or paged) and the server's /search
//! (unencrypted rooms only, far back), one list by event id.
//! (part of `impl Core`, split out of core.rs; the items it uses live there)
//!
//! The term is never logged: the log lines name the ask, counts and times.

use std::collections::{HashMap, HashSet};

use matrix_sdk::cross_process_lock::MappedCrossProcessLockState;
use matrix_sdk::ruma::api::client::filter::RoomEventFilter;
use matrix_sdk::ruma::api::client::search::search_events::v3 as search_events;

use super::*;

/// One message found: its room, its event, who wrote it and when, and its
/// text as it reads now (the newest edit's, where it was edited).
#[derive(Clone, Debug, PartialEq)]
pub(crate) struct Hit {
    pub room_id: String,
    pub event_id: String,
    pub sender: String,
    pub ts: u64,
    pub body: String,
}

/// The fields of a message event a search reads, from its raw JSON.
#[derive(Deserialize)]
struct Lite {
    #[serde(rename = "type")]
    kind: Option<String>,
    event_id: Option<String>,
    sender: Option<String>,
    origin_server_ts: Option<u64>,
    room_id: Option<String>,
    #[serde(default)]
    content: LiteContent,
}

#[derive(Deserialize, Default)]
struct LiteContent {
    body: Option<String>,
    #[serde(rename = "m.relates_to")]
    relates_to: Option<LiteRelation>,
    #[serde(rename = "m.new_content")]
    new_content: Option<LiteNew>,
}

#[derive(Deserialize)]
struct LiteRelation {
    rel_type: Option<String>,
    event_id: Option<String>,
}

#[derive(Deserialize)]
struct LiteNew {
    body: Option<String>,
}

/// A message read from its JSON: an original, or an edit (`replaces`, its
/// text the new one).
#[derive(Clone, Debug, PartialEq)]
pub(crate) struct Msg {
    pub room_id: Option<String>,
    pub event_id: String,
    pub sender: String,
    pub ts: u64,
    pub body: String,
    pub replaces: Option<String>,
}

/// A message event's JSON as a `Msg`; none for anything else (a name, a
/// topic, a redacted message, a reaction).
pub(crate) fn message_of(json: &str) -> Option<Msg> {
    let lite: Lite = serde_json::from_str(json).ok()?;
    if lite.kind.as_deref() != Some("m.room.message") {
        return None;
    }
    let edit = lite
        .content
        .relates_to
        .as_ref()
        .filter(|r| r.rel_type.as_deref() == Some("m.replace"))
        .and_then(|r| r.event_id.clone());
    let body = match &edit {
        Some(_) => lite.content.new_content.and_then(|n| n.body),
        None => lite.content.body,
    }?;
    Some(Msg {
        room_id: lite.room_id,
        event_id: lite.event_id?,
        sender: lite.sender?,
        ts: lite.origin_server_ts?,
        body,
        replaces: edit,
    })
}

/// The words of a term, lower case; a message matches when its text holds
/// every one of them, anywhere and in any case.
pub(crate) fn words_of(term: &str) -> Vec<String> {
    term.split_whitespace().map(str::to_lowercase).collect()
}

pub(crate) fn matches(words: &[String], body: &str) -> bool {
    if words.is_empty() {
        return false;
    }
    let text = body.to_lowercase();
    words.iter().all(|w| text.contains(w.as_str()))
}

/// One room's scan of the phone's messages, a chunk at a time from the
/// newest: each original with its newest edit's text (only an edit by its
/// own sender counts, as the timeline shows it), matched on that text; an
/// edit itself is never a hit. Edits are newer than what they change, so
/// a chunk's edits are taken before its originals, and an edit's text is
/// kept (no more) until its original comes. Nothing else of a chunk is
/// kept after it was matched.
pub(crate) struct RoomScan<'a> {
    room_id: &'a str,
    words: &'a [String],
    edits: HashMap<String, Msg>,
    pub hits: Vec<Hit>,
}

impl<'a> RoomScan<'a> {
    pub(crate) fn new(room_id: &'a str, words: &'a [String]) -> Self {
        RoomScan { room_id, words, edits: HashMap::new(), hits: Vec::new() }
    }

    pub(crate) fn chunk(&mut self, msgs: Vec<Msg>) {
        let mut originals = Vec::new();
        for m in msgs {
            match m.replaces.clone() {
                Some(target) => {
                    if self.edits.get(&target).is_none_or(|e| m.ts >= e.ts) {
                        self.edits.insert(target, m);
                    }
                }
                None => originals.push(m),
            }
        }
        for o in originals {
            let body = match self.edits.remove(&o.event_id) {
                Some(e) if e.sender == o.sender => e.body,
                _ => o.body,
            };
            if matches(self.words, &body) {
                self.hits.push(Hit { room_id: self.room_id.to_owned(), event_id: o.event_id, sender: o.sender, ts: o.ts, body });
            }
        }
    }
}

/// The hits among one room's messages, all at once (tests).
#[cfg(test)]
pub(crate) fn room_hits(room_id: &str, msgs: Vec<Msg>, words: &[String]) -> Vec<Hit> {
    let mut scan = RoomScan::new(room_id, words);
    scan.chunk(msgs);
    scan.hits
}

/// One room's messages in an event cache store, read a chunk at a time
/// from the newest back (the store's linked chunk of the room's timeline),
/// at most `budget` events; the budget left over is given back. Only one
/// chunk's events are in memory at a time.
pub(crate) async fn scan_store_room<S>(store: &S, room_id: &RoomId, words: &[String], budget: &mut usize) -> Vec<Hit>
where
    S: matrix_sdk_base::event_cache::store::EventCacheStore + ?Sized,
{
    use matrix_sdk_base::linked_chunk::{ChunkContent, LinkedChunkId};
    let id = LinkedChunkId::Room(room_id);
    let mut scan = RoomScan::new(room_id.as_str(), words);
    let Ok((mut chunk, _)) = store.load_last_chunk(id).await else { return Vec::new() };
    while let Some(c) = chunk.take() {
        if *budget == 0 {
            break;
        }
        if let ChunkContent::Items(events) = c.content {
            let take = events.len().min(*budget);
            *budget -= take;
            // newest last in a chunk: the newest `take` of them
            let skip = events.len() - take;
            let msgs: Vec<Msg> = events.iter().skip(skip).filter_map(|e| message_of(e.raw().json().get())).collect();
            drop(events);
            scan.chunk(msgs);
        }
        chunk = store.load_previous_chunk(id, c.identifier).await.ok().flatten();
    }
    scan.hits
}

/// The hits of a server's answer: messages in rooms we are in (`joined`),
/// an edit standing for its original with its new text (the server
/// indexes the edit's "* new text" on its own). Once per event, the first
/// (the newest, in the order asked for) kept.
pub(crate) fn server_hits(results: &[String], joined: impl Fn(&str) -> bool) -> Vec<Hit> {
    let mut seen = HashSet::new();
    let mut out = Vec::new();
    for json in results {
        let Some(m) = message_of(json) else { continue };
        let Some(room_id) = m.room_id.clone() else { continue };
        if !joined(&room_id) {
            continue;
        }
        let event_id = m.replaces.clone().unwrap_or(m.event_id);
        if !seen.insert(event_id.clone()) {
            continue;
        }
        out.push(Hit { room_id, event_id, sender: m.sender, ts: m.ts, body: m.body });
    }
    out
}

/// The phone's hits and the server's as one list, newest first, each event
/// once: the phone's copy wins (decrypted, with its newest edit).
pub(crate) fn merge(local: Vec<Hit>, server: Vec<Hit>) -> Vec<Hit> {
    let mut seen: HashSet<String> = local.iter().map(|h| h.event_id.clone()).collect();
    let mut all = local;
    for h in server {
        if seen.insert(h.event_id.clone()) {
            all.push(h);
        }
    }
    all.sort_by(|a, b| b.ts.cmp(&a.ts));
    all
}

/// A long message's text for the page, cut at SEARCH_BODY_CHARS: the page
/// shows a few lines around the first match.
fn capped(body: &str) -> String {
    match body.char_indices().nth(SEARCH_BODY_CHARS) {
        Some((at, _)) => body[..at].to_owned(),
        None => body.to_owned(),
    }
}

/// The /search request: room messages' text, newest first, no context
/// around them, one page of `limit` (the next with `next_batch`).
pub(crate) fn server_request(term: &str, next_batch: Option<&str>, limit: u32) -> search_events::Request {
    let mut criteria = search_events::Criteria::new(term.to_owned());
    criteria.keys = Some(vec![search_events::SearchKeys::ContentBody]);
    criteria.order_by = Some(search_events::OrderBy::Recent);
    criteria.event_context = search_events::EventContext::new();
    criteria.event_context.before_limit = UInt::MIN;
    criteria.event_context.after_limit = UInt::MIN;
    criteria.event_context.include_profile = false;
    let mut filter = RoomEventFilter::default();
    filter.limit = Some(UInt::from(limit));
    criteria.filter = filter;
    let mut categories = search_events::Categories::new();
    categories.room_events = Some(criteria);
    let mut req = search_events::Request::new(categories);
    req.next_batch = next_batch.map(str::to_owned);
    req
}

impl Core {
    /// "search_messages": the phone's matches first ("message_search",
    /// `source` "device"), then, with the server's answer, the merged list
    /// ("server"); a later page (`next_batch`) asks the server alone and
    /// sends its new hits ("server_more"). `ask` comes back on each, so
    /// the page drops an older search's answers. Every ask ends in a
    /// server answer, `failed` where the server would not search; this
    /// command never answers with an error.
    pub(crate) async fn search_messages(&self, term: &str, ask: u64, next_batch: Option<&str>) -> Result<()> {
        let more = if next_batch.is_none() { "server" } else { "server_more" };
        // not logged in (an account of the merged view going away): an
        // answer all the same, the page waits for one from each account
        let Ok(client) = self.client().await else {
            self.emit(json!({"ev": "message_search", "ask": ask, "source": more, "hits": [], "next_batch": null, "failed": true}));
            return Ok(());
        };
        let words = words_of(term);
        self.search_ask.store(ask, std::sync::atomic::Ordering::Release);
        let first = next_batch.is_none();
        let mut local = Vec::new();
        if first && !words.is_empty() {
            let t = std::time::Instant::now();
            let (hits, rooms, events) = self.device_hits(&client, &words, ask).await;
            tracing::debug!(target: "rustrx::perf", ask, rooms, events, hits = hits.len(),
                            ms = t.elapsed().as_millis() as u64, "search_device");
            // beside the scan, the search index's finds (search_index.rs)
            let t = std::time::Instant::now();
            let (found, read) = self.index_hits(&client, &words, ask).await;
            tracing::debug!(target: "rustrx::perf", ask, read, hits = found.len(),
                            ms = t.elapsed().as_millis() as u64, "search_index");
            local = super::search_index::merge_phone(hits, found);
            self.emit(json!({"ev": "message_search", "ask": ask, "source": "device",
                             "hits": self.hits_json(&client, &local).await, "rooms": rooms}));
        }
        let t = std::time::Instant::now();
        let answer = if words.is_empty() {
            Ok((Vec::new(), None))
        } else {
            match client.send(server_request(term, next_batch, SEARCH_SERVER_PAGE)).await {
                Ok(r) => {
                    let raws: Vec<String> = r.search_categories.room_events.results.iter()
                        .filter_map(|x| x.result.as_ref().map(|e| e.json().get().to_owned()))
                        .collect();
                    let joined = |id: &str| {
                        RoomId::parse(id).ok().and_then(|id| client.get_room(&id)).is_some_and(|r| r.state() == RoomState::Joined)
                    };
                    Ok((server_hits(&raws, joined), r.search_categories.room_events.next_batch))
                }
                Err(e) => Err(e),
            }
        };
        let (hits, next, failed) = match answer {
            Ok((server, next)) => (if first { merge(local, server) } else { server }, next, false),
            Err(e) => {
                // the error names neither the term nor the request's body
                tracing::info!(ask, "message search: the server did not search: {}",
                               e.as_client_api_error().map(|c| c.status_code.to_string()).unwrap_or_else(|| "no answer".to_owned()));
                (if first { local } else { Vec::new() }, None, true)
            }
        };
        tracing::debug!(target: "rustrx::perf", ask, hits = hits.len(), failed, ms = t.elapsed().as_millis() as u64, "search_server");
        self.emit(json!({"ev": "message_search", "ask": ask, "source": more,
                         "hits": self.hits_json(&client, &hits).await, "next_batch": next, "failed": failed}));
        Ok(())
    }

    /// The phone's matches: every joined room's messages in the event
    /// cache store, a chunk at a time (scan_store_room), at most
    /// SEARCH_ROOM_EVENTS per room and SEARCH_DEVICE_EVENTS in all, the
    /// store's lock held for one room's read; the hits kept are the newest
    /// SEARCH_DEVICE_MAX. Stops early when a newer ask came.
    async fn device_hits(&self, client: &Client, words: &[String], ask: u64) -> (Vec<Hit>, usize, usize) {
        let mut hits = Vec::new();
        let (mut rooms, mut total) = (0, SEARCH_DEVICE_EVENTS);
        for room in client.joined_rooms() {
            if self.search_ask.load(std::sync::atomic::Ordering::Acquire) != ask || total == 0 {
                break;
            }
            let Ok(state) = client.event_cache_store().lock().await else { continue };
            let store = match &state {
                MappedCrossProcessLockState::Clean(s) | MappedCrossProcessLockState::Dirty(s) => s,
            };
            let mut budget = super::search_index::scan_room_events().min(total);
            let before = budget;
            hits.extend(scan_store_room(&**store, room.room_id(), words, &mut budget).await);
            drop(state);
            total -= before - budget;
            rooms += 1;
            if hits.len() > 2 * SEARCH_DEVICE_MAX {
                hits.sort_by(|a: &Hit, b: &Hit| b.ts.cmp(&a.ts));
                hits.truncate(SEARCH_DEVICE_MAX);
            }
        }
        hits.sort_by(|a, b| b.ts.cmp(&a.ts));
        hits.truncate(SEARCH_DEVICE_MAX);
        (hits, rooms, SEARCH_DEVICE_EVENTS - total)
    }

    /// The hits as the page shows them: with the room's name and the
    /// sender's name in it (looked up once per room and person).
    async fn hits_json(&self, client: &Client, hits: &[Hit]) -> Vec<Value> {
        let mut names: HashMap<(String, String), String> = HashMap::new();
        let mut rooms: HashMap<String, Option<Room>> = HashMap::new();
        let mut out = Vec::with_capacity(hits.len());
        for h in hits {
            let room = rooms
                .entry(h.room_id.clone())
                .or_insert_with(|| RoomId::parse(&h.room_id).ok().and_then(|id| client.get_room(&id)))
                .clone();
            let key = (h.room_id.clone(), h.sender.clone());
            let sender_name = match names.get(&key) {
                Some(n) => n.clone(),
                None => {
                    let n = match (&room, UserId::parse(h.sender.as_str())) {
                        (Some(r), Ok(u)) => member_name(r, &u).await,
                        _ => h.sender.clone(),
                    };
                    names.insert(key, n.clone());
                    n
                }
            };
            out.push(json!({
                "room_id": h.room_id, "room_name": room.as_ref().map(room_name).unwrap_or_else(|| h.room_id.clone()),
                "event_id": h.event_id, "sender": h.sender, "sender_name": sender_name, "ts": h.ts,
                "body": capped(&h.body),
            }));
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn msg(id: &str, sender: &str, ts: u64, body: &str) -> String {
        json!({"type": "m.room.message", "event_id": id, "sender": sender, "origin_server_ts": ts,
               "room_id": "!r:x", "content": {"msgtype": "m.text", "body": body}})
        .to_string()
    }

    fn edit(id: &str, sender: &str, ts: u64, of: &str, body: &str) -> String {
        json!({"type": "m.room.message", "event_id": id, "sender": sender, "origin_server_ts": ts,
               "room_id": "!r:x", "content": {"msgtype": "m.text", "body": format!("* {body}"),
               "m.new_content": {"msgtype": "m.text", "body": body},
               "m.relates_to": {"rel_type": "m.replace", "event_id": of}}})
        .to_string()
    }

    fn parsed(jsons: &[String]) -> Vec<Msg> {
        jsons.iter().filter_map(|j| message_of(j)).collect()
    }

    fn hit(id: &str, ts: u64) -> Hit {
        Hit { room_id: "!r:x".into(), event_id: id.into(), sender: "@a:x".into(), ts, body: id.into() }
    }

    /// Every word, any case, anywhere in the text.
    /// Planted-bug: match any one word instead of all (`any` for `all`).
    #[test]
    fn all_words_in_any_case() {
        let w = words_of("  Hello   WORLD ");
        assert_eq!(w, vec!["hello", "world"]);
        assert!(matches(&w, "world, hello there"));
        assert!(!matches(&w, "hello there"));
        assert!(!matches(&[], "anything"));
    }

    /// Only messages: a topic or a name the server indexes too is no hit,
    /// nor is a redacted message without a body.
    /// Planted-bug: drop the type check in message_of.
    #[test]
    fn only_messages_with_text() {
        let topic = json!({"type": "m.room.topic", "event_id": "$t", "sender": "@a:x", "origin_server_ts": 1,
                           "room_id": "!r:x", "content": {"topic": "hello", "body": "hello"}}).to_string();
        let redacted = json!({"type": "m.room.message", "event_id": "$x", "sender": "@a:x", "origin_server_ts": 1,
                              "content": {}}).to_string();
        assert!(message_of(&topic).is_none());
        assert!(message_of(&redacted).is_none());
        assert_eq!(message_of(&msg("$m", "@a:x", 5, "hello")).unwrap().body, "hello");
    }

    /// An edited message is found by its new text, under its own id, and
    /// no longer by the old text; the edit is never a hit of its own.
    /// Planted-bug: let room_hits match the original's old body.
    #[test]
    fn an_edit_counts_under_its_original() {
        let msgs = parsed(&[msg("$o", "@a:x", 1, "old words"), edit("$e1", "@a:x", 2, "$o", "fresh apple"),
                            edit("$e2", "@a:x", 3, "$o", "fresh banana")]);
        let w = words_of("banana");
        let got = room_hits("!r:x", msgs.clone(), &w);
        assert_eq!(got.len(), 1);
        assert_eq!(got[0].event_id, "$o");
        assert_eq!(got[0].body, "fresh banana");
        assert_eq!(got[0].ts, 1);
        assert!(room_hits("!r:x", msgs.clone(), &words_of("old")).is_empty());
        // the older edit's text is gone too
        assert!(room_hits("!r:x", msgs, &words_of("apple")).is_empty());
    }

    /// Someone else's "edit" does not change a message.
    /// Planted-bug: drop the sender check in room_hits.
    #[test]
    fn a_foreign_edit_is_ignored() {
        let msgs = parsed(&[msg("$o", "@a:x", 1, "hello"), edit("$e", "@mallory:x", 2, "$o", "pwned")]);
        assert!(room_hits("!r:x", msgs.clone(), &words_of("pwned")).is_empty());
        assert_eq!(room_hits("!r:x", msgs, &words_of("hello")).len(), 1);
    }

    /// The server's edit stands for its original; an original and its edit
    /// both found are one hit, the newer (first) text kept; rooms we are not
    /// in are left out.
    /// Planted-bug: key the de-duplication by the edit's own id.
    #[test]
    fn server_hits_map_edits_and_skip_foreign_rooms() {
        let mut other = serde_json::from_str::<Value>(&msg("$z", "@a:x", 9, "hello")).unwrap();
        other["room_id"] = json!("!gone:x");
        let results = vec![edit("$e", "@a:x", 7, "$o", "hello again"), msg("$o", "@a:x", 3, "hello"), other.to_string()];
        let got = server_hits(&results, |r| r == "!r:x");
        assert_eq!(got.len(), 1);
        assert_eq!(got[0].event_id, "$o");
        assert_eq!(got[0].body, "hello again");
    }

    /// One list, newest first, each event once, the phone's copy kept.
    /// Planted-bug: let merge keep the server's copy (or both).
    #[test]
    fn merge_dedupes_by_event_and_prefers_the_phone() {
        let mut phone = hit("$b", 5);
        phone.body = "decrypted".into();
        let mut server = hit("$b", 5);
        server.body = "server".into();
        let got = merge(vec![hit("$a", 1), phone], vec![server, hit("$c", 9), hit("$c", 9)]);
        let ids: Vec<&str> = got.iter().map(|h| h.event_id.as_str()).collect();
        assert_eq!(ids, vec!["$c", "$b", "$a"]);
        assert_eq!(got[1].body, "decrypted");
    }

    /// A room in a real store, written as the event cache writes it: one
    /// linked chunk of `per_chunk` events per chunk, oldest first.
    async fn stored_room(store: &matrix_sdk_sqlite::SqliteEventCacheStore, room: &RoomId, jsons: Vec<String>, per_chunk: usize) {
        use matrix_sdk_base::event_cache::store::EventCacheStore;
        use matrix_sdk_base::linked_chunk::{ChunkIdentifier, LinkedChunkId, Position, Update};
        let mut updates = Vec::new();
        for (i, part) in jsons.chunks(per_chunk).enumerate() {
            let id = ChunkIdentifier::new(i as u64);
            updates.push(Update::NewItemsChunk {
                previous: (i > 0).then(|| ChunkIdentifier::new(i as u64 - 1)),
                new: id,
                next: None,
            });
            let items = part
                .iter()
                .map(|j| {
                    let mut v: Value = serde_json::from_str(j).unwrap();
                    v.as_object_mut().unwrap().remove("room_id");
                    matrix_sdk_base::deserialized_responses::TimelineEvent::from_plaintext(
                        matrix_sdk::ruma::serde::Raw::from_json_string(v.to_string()).unwrap(),
                    )
                })
                .collect();
            updates.push(Update::PushItems { at: Position::new(id, 0), items });
        }
        store.handle_linked_chunk_updates(LinkedChunkId::Room(room), updates).await.unwrap();
    }

    fn temp_store(name: &str) -> (std::path::PathBuf, tokio::runtime::Runtime, matrix_sdk_sqlite::SqliteEventCacheStore) {
        let dir = std::env::temp_dir().join(format!("rustrx-search-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let rt = tokio::runtime::Runtime::new().unwrap();
        let store = rt.block_on(matrix_sdk_sqlite::SqliteEventCacheStore::open(&dir, Some("test-key"))).unwrap();
        (dir, rt, store)
    }

    /// The store is read a chunk at a time from the newest: an edit in a
    /// newer chunk than its original still gives the original its text,
    /// and the budget stops the reading at the newest events.
    /// Planted-bug: walk the chunks oldest first (load_all_chunks order),
    /// or take a chunk's oldest events when the budget runs short.
    #[test]
    fn the_store_is_read_newest_first_within_a_budget() {
        let (dir, rt, store) = temp_store("paged");
        let room = RoomId::parse("!r:x").unwrap();
        let mut jsons = vec![msg("$o", "@a:x", 1, "old words")];
        for i in 2..30 {
            jsons.push(msg(&format!("$f{i}"), "@b:x", i, "filler"));
        }
        jsons.push(edit("$e", "@a:x", 30, "$o", "fresh banana"));
        jsons.push(msg("$n", "@b:x", 31, "banana bread"));
        rt.block_on(stored_room(&store, &room, jsons, 8));
        let w = words_of("banana");
        let mut budget = 1000;
        let got = rt.block_on(scan_store_room(&store, &room, &w, &mut budget));
        let ids: Vec<&str> = got.iter().map(|h| h.event_id.as_str()).collect();
        assert_eq!(ids, vec!["$n", "$o"]);
        assert_eq!(got[1].body, "fresh banana");
        assert_eq!(budget, 1000 - 31);
        // three events only: the newest three, the newest hit among them
        let mut budget = 3;
        let got = rt.block_on(scan_store_room(&store, &room, &w, &mut budget));
        assert_eq!(budget, 0);
        assert_eq!(got.iter().map(|h| h.event_id.as_str()).collect::<Vec<_>>(), vec!["$n"]);
        drop(store);
        let _ = std::fs::remove_dir_all(dir);
    }

    fn peak_kib() -> u64 {
        let s = std::fs::read_to_string("/proc/self/status").unwrap();
        s.lines().find(|l| l.starts_with("VmHWM:")).and_then(|l| l.split_whitespace().nth(1)).unwrap().parse().unwrap()
    }

    /// Peak memory of a search over a store of realistic size, the
    /// paged scan against reading every room's messages at once (the
    /// first build's get_room_events). Run alone, on a desktop:
    /// cargo test --release -- --ignored search_peak --test-threads=1 --nocapture
    #[test]
    #[ignore]
    fn search_peak_memory() {
        let rooms: usize = std::env::var("SEARCH_PEAK_ROOMS").ok().and_then(|v| v.parse().ok()).unwrap_or(30);
        let per_room: usize = std::env::var("SEARCH_PEAK_EVENTS").ok().and_then(|v| v.parse().ok()).unwrap_or(5000);
        let (dir, rt, store) = temp_store("peak");
        let text = "lorem ipsum dolor sit amet consectetur adipiscing elit sed do eiusmod tempor ".repeat(3);
        let ids: Vec<OwnedRoomId> = (0..rooms).map(|r| RoomId::parse(format!("!room{r}:x")).unwrap()).collect();
        for (r, room) in ids.iter().enumerate() {
            let jsons = (0..per_room)
                .map(|i| msg(&format!("$e{r}-{i}"), "@a:x", i as u64, &format!("{text} {i} {}", if i % 97 == 0 { "needle" } else { "" })))
                .collect();
            rt.block_on(stored_room(&store, room, jsons, 128));
        }
        let size: u64 = std::fs::read_dir(&dir).unwrap().map(|e| e.unwrap().metadata().unwrap().len()).sum();
        let w = words_of("needle");
        // the peak starts again from here (clear_refs 5)
        std::fs::write("/proc/self/clear_refs", "5").unwrap();
        let base = peak_kib();
        let t = std::time::Instant::now();
        let mut total = SEARCH_DEVICE_EVENTS;
        let mut hits = 0;
        for room in &ids {
            let mut budget = SEARCH_ROOM_EVENTS.min(total);
            let before = budget;
            hits += rt.block_on(scan_store_room(&store, room, &w, &mut budget)).len();
            total -= before - budget;
        }
        let paged = (peak_kib() - base, t.elapsed().as_millis(), hits, SEARCH_DEVICE_EVENTS - total);
        std::fs::write("/proc/self/clear_refs", "5").unwrap();
        let base = peak_kib();
        let t = std::time::Instant::now();
        let mut hits = 0;
        for room in &ids {
            use matrix_sdk_base::event_cache::store::EventCacheStore;
            let stored = rt.block_on(store.get_room_events(room, Some("m.room.message"), None)).unwrap();
            let msgs: Vec<Msg> = stored.iter().filter_map(|e| message_of(e.raw().json().get())).collect();
            drop(stored);
            hits += room_hits(room.as_str(), msgs, &w).len();
        }
        let all = (peak_kib() - base, t.elapsed().as_millis(), hits);
        println!("search_peak: rooms={rooms} events_per_room={per_room} store_bytes={size}");
        println!("search_peak: paged peak_kib={} ms={} hits={} events_read={}", paged.0, paged.1, paged.2, paged.3);
        println!("search_peak: all_at_once peak_kib={} ms={} hits={}", all.0, all.1, all.2);
        drop(store);
        let _ = std::fs::remove_dir_all(dir);
    }

    /// The query asks for message text, newest first, no context, the
    /// page's size, and the next page by its token.
    /// Planted-bug: order by rank, or ask for context events.
    #[test]
    fn the_server_query() {
        let req = server_request("hello", Some("tok"), 30);
        assert_eq!(req.next_batch.as_deref(), Some("tok"));
        let c = req.search_categories.room_events.as_ref().unwrap();
        assert_eq!(c.search_term, "hello");
        assert_eq!(c.order_by, Some(search_events::OrderBy::Recent));
        assert_eq!(c.keys, Some(vec![search_events::SearchKeys::ContentBody]));
        assert_eq!(c.event_context.before_limit, UInt::MIN);
        assert_eq!(c.event_context.after_limit, UInt::MIN);
        assert!(!c.event_context.include_profile);
        assert_eq!(c.filter.limit, Some(UInt::from(30u32)));
        assert!(server_request("hello", None, 30).next_batch.is_none());
    }
}
