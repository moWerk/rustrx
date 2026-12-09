// SPDX-License-Identifier: GPL-3.0-or-later
//! A room's unread counts, stable across openings.
//!
//! Since matrix-sdk 0.20 the SDK counts unread messages in the event cache
//! (read_receipts.rs, compute_unread_counts), again after every
//! back-pagination. When our read receipt's event is not among the events
//! in memory it counts every message in memory instead ("no better
//! receipt"), a floor of the real count: a room opened rose with each
//! page of history (and the first page is sized by that count), and the
//! room closed fell back to the messages of its last chunk (Matrix HQ,
//! 12-02: 20, opened 97, closed 20 again).
//!
//! Here the counts are taken from the events in memory, newest first, as
//! the SDK takes them, up to the read receipt (or one of our own
//! messages, which the SDK takes as one): then they are the SDK's. Short
//! of it, the last count for the same receipt plus what came after that
//! count's newest event, so history paged in never adds to the number and
//! the room closed never falls back. A receipt seen first and out of
//! reach starts from the SDK's count; once the receipt comes into memory
//! (the SDK pages back for it by itself) the count is the real one.
//!
//! A count that is the SDK's "no better receipt" one (first seen with the
//! receipt out of reach and no higher than the messages in memory, or
//! carried on from such a count) is a floor: the room list shows it as
//! "20+" (`Unread::floor`, the room's `unread_floor`, 0.8.9). The SDK's
//! stored count after a start, higher than what memory holds, is shown
//! as it is (the C2 on 12-03 showed "1+" and "8+" for such counts).

use std::collections::HashMap;
use std::sync::{LazyLock, Mutex};

use matrix_sdk::deserialized_responses::TimelineEvent;
use matrix_sdk::ruma::{OwnedEventId, OwnedRoomId, OwnedUserId, UserId};
use matrix_sdk::Room;
use serde_json::Value;

/// Unread messages, notifying ones and mentions.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(crate) struct Counts {
    pub(crate) unread: u64,
    pub(crate) notifications: u64,
    pub(crate) mentions: u64,
}

impl Counts {
    fn max(self, o: Counts) -> Counts {
        Counts {
            unread: self.unread.max(o.unread),
            notifications: self.notifications.max(o.notifications),
            mentions: self.mentions.max(o.mentions),
        }
    }

    fn add(self, o: Counts) -> Counts {
        Counts {
            unread: self.unread + o.unread,
            notifications: self.notifications + o.notifications,
            mentions: self.mentions + o.mentions,
        }
    }
}

/// A room's counts and whether they are only a floor (counted short of
/// the receipt: the real ones may be higher).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(crate) struct Unread {
    pub(crate) counts: Counts,
    pub(crate) floor: bool,
}

impl Unread {
    /// what the room list shows "+" after: a floor with something in it
    pub(crate) fn unread_floor(&self) -> bool {
        self.floor && self.counts.unread > 0
    }
}

/// What one event adds, as the SDK's read_receipts.rs decides it.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub(crate) struct Seen {
    pub(crate) id: Option<OwnedEventId>,
    pub(crate) own: bool,
    pub(crate) unread: bool,
    pub(crate) notifies: bool,
    pub(crate) mentions: bool,
    /// a message of someone else's that mentions the user: what the inbox
    /// keeps of it (inbox.rs; its sender's name looked up later)
    pub(crate) mention: Option<super::inbox::Mention>,
}

/// The last count of a room: for which receipt, up to which event, and
/// whether it was counted from the receipt itself (else: at least).
#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) struct Anchor {
    receipt: Option<OwnedEventId>,
    newest: OwnedEventId,
    counts: Counts,
    exact: bool,
    /// the count is the SDK's "no better receipt" one: every message in
    /// memory, the receipt out of reach (a stored count taken after a
    /// start is not, though not exact either); the list shows "20+"
    floor: bool,
}

/// How the walk ended, for the debug line.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Found {
    /// at the receipt or an own message: what the SDK counts when it finds it
    Receipt,
    /// past the last count's newest event: that count and what came since
    Anchor,
    /// neither in memory
    Neither,
}

/// Where a walk may stop short of the receipt: the newest event of an
/// exact last count for the same receipt (the receipt lies further back).
pub(crate) fn stop_short(prev: Option<&Anchor>, receipt: Option<&OwnedEventId>) -> Option<OwnedEventId> {
    prev.filter(|a| a.exact && a.receipt.as_ref() == receipt).map(|a| a.newest.clone())
}

/// The counts of a room from its events in memory (`newest_first`), its
/// read receipt, the last count and the SDK's counts (`sdk`); the new last
/// count to keep. The receipt or an own message in memory gives the count
/// (as the SDK's). Short of it, the last count for the same receipt plus
/// what came after its newest event: history paged in never adds to it,
/// and the room closed never falls back to the messages of its last
/// chunk. A receipt seen first and out of reach: the SDK's count (a
/// floor; its stored one after a restart).
pub(crate) fn settle(prev: Option<&Anchor>, receipt: Option<&OwnedEventId>, newest_first: &[Seen], sdk: Counts) -> (Counts, Option<Anchor>, Found) {
    let same = prev.filter(|a| a.receipt.as_ref() == receipt);
    let mut tally = Counts::default();
    let mut at_anchor = None;
    let mut found = Found::Neither;
    for ev in newest_first {
        let id = ev.id.as_ref();
        if ev.own || (id.is_some() && id == receipt) {
            found = Found::Receipt;
            break;
        }
        if let Some(a) = same {
            if at_anchor.is_none() && id == Some(&a.newest) {
                at_anchor = Some(tally);
                // an exact count: the receipt lies further back, no need to look
                if a.exact {
                    break;
                }
            }
        }
        if ev.unread {
            tally.unread += 1;
        }
        if ev.notifies {
            tally.notifications += 1;
        }
        if ev.mentions {
            tally.mentions += 1;
        }
    }
    let (counts, exact, floor) = match (found, same) {
        (Found::Receipt, _) => (tally, true, false),
        // the events in memory are the newest ones: without the anchor's
        // event among them they all came after it
        (_, Some(a)) => {
            if at_anchor.is_some() {
                found = Found::Anchor;
            }
            (a.counts.add(at_anchor.unwrap_or(tally)), a.exact, a.floor)
        }
        // seen first: the SDK's (from its store after a restart, else what
        // it counts in memory, as the walk does). A floor where it is no
        // more than the messages in memory: what the SDK counts without
        // the receipt; a higher one is its stored count from before
        (_, None) => (tally.max(sdk), false, sdk.unread <= tally.unread),
    };
    let newest = newest_first.iter().find_map(|e| e.id.clone()).or_else(|| same.map(|a| a.newest.clone()));
    let anchor = newest.map(|newest| Anchor { receipt: receipt.cloned(), newest, counts, exact, floor });
    (counts, anchor, found)
}

/// The SDK's marks_as_unread (read_receipts.rs): a message, sticker, poll
/// or encrypted event from someone else, not an edit, not redacted.
pub(crate) fn marks_unread(ev: &Value, own: &UserId) -> bool {
    if ev.get("sender").and_then(Value::as_str) == Some(own.as_str()) {
        return false;
    }
    let counted = matches!(
        ev.get("type").and_then(Value::as_str),
        Some(
            "m.message"
                | "m.poll.start"
                | "org.matrix.msc3381.poll.start"
                | "m.poll.end"
                | "org.matrix.msc3381.poll.end"
                | "m.room.encrypted"
                | "m.room.message"
                | "m.sticker"
        )
    );
    counted && !is_edit(ev) && !is_redacted(ev)
}

fn is_edit(ev: &Value) -> bool {
    ev.pointer("/content/m.relates_to/rel_type").and_then(Value::as_str) == Some("m.replace")
}

fn is_redacted(ev: &Value) -> bool {
    ev.pointer("/unsigned/redacted_because").is_some_and(|v| !v.is_null())
}

/// `call_room`: the room is a call room, whose call notifications (an
/// encrypted one notifies by the server's rules) count for nothing
/// (call.rs call_room_notice, 0.9.3: the room's line came up on each join)
fn seen(ev: &TimelineEvent, own: &UserId, call_room: bool) -> Seen {
    let v = crate::serialize::raw_value(ev.raw());
    let is_own = v.get("sender").and_then(Value::as_str) == Some(own.as_str());
    let (mut notifies, mut mentions) = (false, false);
    let kind = v.get("type").and_then(Value::as_str).unwrap_or_default();
    let ignored = super::call::call_room_notice(kind, call_room);
    // a redacted event keeps its push actions, with nothing left to notify
    if !is_redacted(&v) && !ignored {
        for a in ev.push_actions().unwrap_or_default() {
            notifies |= a.should_notify();
            mentions |= a.is_highlight();
        }
    }
    let unread = marks_unread(&v, own) && !ignored;
    let id = ev.event_id().map(ToOwned::to_owned);
    // an edit or a redacted message is not one of the inbox's
    let mention = match &id {
        Some(id) if mentions && unread => Some(super::inbox::Mention {
            event_id: id.to_string(),
            sender: v.get("sender").and_then(Value::as_str).unwrap_or_default().to_owned(),
            name: String::new(),
            ts: v.get("origin_server_ts").and_then(Value::as_u64).unwrap_or(0),
            preview: super::inbox::short_preview(&crate::serialize::raw_message_preview(ev.raw())),
        }),
        _ => None,
    };
    Seen { id, own: is_own, unread, notifies, mentions, mention }
}

/// The inbox's mentions among the walked events (newest first): those
/// before the receipt or an own message, each with its sender's name.
async fn walked_mentions(room: &Room, walked: &[Seen], receipt: Option<&OwnedEventId>) -> Vec<super::inbox::Mention> {
    let own = room.own_user_id().to_owned();
    let kept = super::inbox::kept(&own, room.room_id());
    let mut out = Vec::new();
    for s in walked {
        if s.own || (s.id.is_some() && s.id.as_ref() == receipt) {
            break;
        }
        let Some(m) = &s.mention else { continue };
        let mut m = m.clone();
        match kept.iter().find(|k| k.event_id == m.event_id && !k.name.is_empty()) {
            Some(k) => m.name = k.name.clone(),
            None => {
                if let Ok(user) = UserId::parse(&m.sender) {
                    m.name = match room.get_member_no_sync(&user).await {
                        Ok(Some(member)) => crate::serialize::shown_name(member.name(), &user, member.name_ambiguous()),
                        _ => user.localpart().to_owned(),
                    };
                }
            }
        }
        out.push(m);
    }
    out
}

/// The last counts by account and room, for the life of the process.
static ANCHORS: LazyLock<Mutex<HashMap<(OwnedUserId, OwnedRoomId), Anchor>>> = LazyLock::new(Default::default);

/// Whether counts settled with this anchor are a floor (`Anchor::floor`).
/// No anchor (nothing in memory, nothing kept): the SDK's stored count,
/// taken as it is.
pub(crate) fn is_floor(anchor: Option<&Anchor>) -> bool {
    anchor.is_some_and(|a| a.floor)
}

/// The room's counts (see the module): the SDK's when its cache is not
/// there (then taken as exact: nothing tells otherwise).
pub(crate) async fn counts(room: &Room) -> Unread {
    let sdk = Counts {
        unread: room.num_unread_messages(),
        notifications: room.num_unread_notifications(),
        mentions: room.num_unread_mentions(),
    };
    let own = room.own_user_id().to_owned();
    let key = (own.clone(), room.room_id().to_owned());
    let prev = ANCHORS.lock().ok().and_then(|a| a.get(&key).cloned());
    // nothing unread and nothing kept: no walk (most rooms), no mention
    // either (one kept from before a restart, read elsewhere meanwhile)
    if prev.is_none() && sdk == Counts::default() {
        super::inbox::update(&own, room.room_id(), &[], true, 0);
        return Unread { counts: sdk, floor: false };
    }
    let receipt = room.read_receipts().latest_active.map(|r| r.event_id);
    let client = room.client();
    // no cache to walk: the kept mentions, as many as the SDK counts
    let not_walked = || {
        super::inbox::update(&own, room.room_id(), &[], false, sdk.mentions);
        Unread { counts: sdk, floor: false }
    };
    let Some(cache) = client.event_cache() else { return not_walked() };
    let Ok((room_cache, _)) = cache.room(room.room_id()).await else { return not_walked() };
    let stop_newest = stop_short(prev.as_ref(), receipt.as_ref());
    let call_room = room.is_call();
    let mut walked = Vec::new();
    let _ = room_cache
        .rfind_map_event_in_memory_by(|ev| {
            let s = seen(ev, &own, call_room);
            let stop = s.own || (s.id.is_some() && (s.id == receipt || (stop_newest.is_some() && s.id == stop_newest)));
            walked.push(s);
            stop.then_some(())
        })
        .await;
    let (counts, anchor, found) = settle(prev.as_ref(), receipt.as_ref(), &walked, sdk);
    let mentions = walked_mentions(room, &walked, receipt.as_ref()).await;
    super::inbox::update(&own, room.room_id(), &mentions, found == Found::Receipt, counts.mentions);
    let floor = is_floor(anchor.as_ref());
    if let Ok(mut all) = ANCHORS.lock() {
        match anchor {
            Some(a) => {
                all.insert(key, a);
            }
            None => {
                all.remove(&key);
            }
        }
    }
    if counts != sdk {
        tracing::debug!(room = %room.room_id(), ?found, ours = counts.unread, sdk = sdk.unread,
                        walked = walked.len(), floor, "unread: the SDK's count differs");
    }
    Unread { counts, floor }
}

#[cfg(test)]
mod tests {
    use super::*;
    use matrix_sdk::ruma::user_id;
    use serde_json::json;

    fn id(n: u32) -> OwnedEventId {
        OwnedEventId::try_from(format!("$e{n}:x.org")).unwrap()
    }
    fn msg(n: u32) -> Seen {
        Seen { id: Some(id(n)), unread: true, ..Default::default() }
    }
    fn state(n: u32) -> Seen {
        Seen { id: Some(id(n)), ..Default::default() }
    }
    /// events n..=m in memory, newest first, every one a message
    fn memory(n: u32, m: u32) -> Vec<Seen> {
        (n..=m).rev().map(msg).collect()
    }
    /// what the SDK counts over the same memory (read_receipts.rs): after
    /// the receipt when it holds it, else every message it holds
    fn sdk(mem: &[Seen], receipt: &OwnedEventId) -> Counts {
        let mut c = Counts::default();
        for e in mem {
            if e.id.as_ref() == Some(receipt) || e.own {
                break;
            }
            c.unread += e.unread as u64;
            c.notifications += e.notifies as u64;
            c.mentions += e.mentions as u64;
        }
        c
    }
    fn step(prev: Option<&Anchor>, receipt: &OwnedEventId, mem: &[Seen]) -> (Counts, Option<Anchor>, Found) {
        settle(prev, Some(receipt), mem, sdk(mem, receipt))
    }

    #[test]
    fn counts_after_the_receipt_only() {
        // receipt at 10, messages 11..=30 after it, older ones before
        let (c, a, f) = step(None, &id(10), &memory(1, 30));
        assert_eq!((c.unread, f), (20, Found::Receipt));
        assert_eq!(a.unwrap().newest, id(30));
    }

    #[test]
    fn paging_and_closing_leave_the_count() {
        // the receipt at 100 (100 unread) lies beyond the last chunk
        let r = id(100);
        let (c1, a1, f1) = step(None, &r, &memory(181, 200));
        assert_eq!((c1.unread, f1), (20, Found::Neither));
        // opened: history paged in, still short of the receipt (the SDK: 90)
        let (c2, a2, _) = step(a1.as_ref(), &r, &memory(111, 200));
        assert_eq!(c2.unread, 20, "history paged in was counted");
        // closed: the SDK shrinks to its last chunk and counts 20 again
        let (c3, a3, _) = step(a2.as_ref(), &r, &memory(181, 200));
        assert_eq!(c3.unread, 20);
        // the receipt paged in at last: the real count
        let (c4, _, f4) = step(a3.as_ref(), &r, &memory(31, 200));
        assert_eq!((c4.unread, f4), (100, Found::Receipt));
    }

    #[test]
    fn an_exact_count_survives_the_shrink() {
        let r = id(150);
        let (_, a, _) = step(None, &r, &memory(181, 200));
        // the SDK's backfill reaches the receipt: 50 after it
        let (c, a, f) = step(a.as_ref(), &r, &memory(120, 200));
        assert_eq!((c.unread, f), (50, Found::Receipt));
        // shrunk again: the SDK says 20, the count stays
        let (c, _, f) = step(a.as_ref(), &r, &memory(181, 200));
        assert_eq!((c.unread, f), (50, Found::Anchor));
    }

    #[test]
    fn a_restart_keeps_the_stored_count() {
        // a new process: only 2 messages in memory, the SDK's count from
        // its store (16, exact when it was made)
        let sdk_stored = Counts { unread: 16, ..Default::default() };
        let (c, _, f) = settle(None, Some(&id(100)), &memory(199, 200), sdk_stored);
        assert_eq!((c.unread, f), (16, Found::Neither));
    }

    #[test]
    fn new_messages_add_once() {
        let r = id(100);
        let (_, a, _) = step(None, &r, &memory(90, 120));
        // three new messages and a state event; history paged in too
        let mut mem = vec![msg(124), msg(123), state(122), msg(121)];
        mem.extend(memory(50, 120));
        let (c, a, _) = step(a.as_ref(), &r, &mem);
        assert_eq!(c.unread, 23);
        // the same events again (another pass of the list): no change
        let (c, _, _) = step(a.as_ref(), &r, &mem);
        assert_eq!(c.unread, 23);
    }

    #[test]
    fn new_messages_past_the_window_add_to_the_last_count() {
        let r = id(10);
        let (c, a, _) = step(None, &r, &memory(1, 30));
        assert_eq!(c.unread, 20);
        // a limited sync: only the newest 5 in memory, the anchor not among them
        let (c, _, f) = step(a.as_ref(), &r, &memory(96, 100));
        assert_eq!((c.unread, f), (25, Found::Neither));
    }

    #[test]
    fn a_moved_receipt_starts_over() {
        let (_, a, _) = step(None, &id(10), &memory(1, 30));
        let (c, _, f) = step(a.as_ref(), &id(28), &memory(1, 30));
        assert_eq!((c.unread, f), (2, Found::Receipt));
        // moved beyond memory: the old count is not carried over
        let (c, _, f) = step(a.as_ref(), &id(200), &memory(21, 30));
        assert_eq!((c.unread, f), (10, Found::Neither));
    }

    #[test]
    fn only_an_exact_count_stops_the_walk_short() {
        let r = id(10);
        let (_, exact, _) = step(None, &r, &memory(1, 30));
        assert_eq!(stop_short(exact.as_ref(), Some(&r)), Some(id(30)));
        assert_eq!(stop_short(exact.as_ref(), Some(&id(11))), None, "another receipt");
        let (_, at_least, _) = step(None, &id(0), &memory(1, 30));
        assert_eq!(stop_short(at_least.as_ref(), Some(&id(0))), None, "a count short of the receipt");
    }

    #[test]
    fn an_own_message_is_a_receipt() {
        let mut mem = memory(1, 30);
        mem[3] = Seen { id: Some(id(27)), own: true, ..Default::default() };
        let (c, _, f) = step(None, &id(5), &mem);
        assert_eq!((c.unread, f), (3, Found::Receipt));
    }

    #[test]
    fn notifications_and_mentions_alike() {
        let mut mem = memory(1, 30);
        for s in mem.iter_mut().take(4) {
            s.notifies = true;
        }
        mem[0].mentions = true;
        let (c, a, _) = step(None, &id(20), &mem);
        assert_eq!(c, Counts { unread: 10, notifications: 4, mentions: 1 });
        // shrunk to the newest 2: the SDK would say 2, 2, 1
        let (c, _, _) = step(a.as_ref(), &id(20), &mem[..2]);
        assert_eq!(c, Counts { unread: 10, notifications: 4, mentions: 1 });
    }

    #[test]
    fn an_empty_memory_keeps_the_count() {
        let (_, a, _) = step(None, &id(1), &memory(1, 5));
        let (c, a2, _) = step(a.as_ref(), &id(1), &[]);
        assert_eq!(c.unread, 4);
        assert_eq!(a2, a);
        assert_eq!(settle(None, None, &[], Counts::default()).1, None);
    }

    /// Matrix HQ on 12-02, replayed: a receipt out of reach, the room
    /// opened and left four times, each opening's first page sized by the
    /// count and the seek paging on. The SDK's count rose with every
    /// opening and fell back to the last chunk's at every close; ours
    /// stays.
    #[test]
    fn reopening_keeps_the_count() {
        let r = id(1000);
        let newest = 2000u32;
        let real = (newest - 1000) as u64;
        let mut kept = None;
        let mut shown = Vec::new();
        let mut sdk_closed = Vec::new();
        let mut unread = 20u64;
        for _ in 0..4 {
            let closed = memory(newest - 19, newest);
            sdk_closed.push(sdk(&closed, &r).unread);
            let (c, a, _) = step(kept.as_ref(), &r, &closed);
            kept = a;
            let loaded = (20 + (unread * 3 / 2 + 20).min(200) + 10 * 30) as u32;
            let (o, a, _) = step(kept.as_ref(), &r, &memory(newest - loaded + 1, newest));
            kept = a;
            shown.push((c.unread, o.unread));
            unread = o.unread;
        }
        assert!(sdk_closed.iter().all(|&n| n == 20));
        assert!(shown.iter().all(|&(c, o)| c == 20 && o == 20), "{shown:?}");
        assert!(real > 20);
    }

    /// "20+" (0.8.9): the SDK's count without the receipt is a floor, carried
    /// on as one, and exact once the receipt is in memory; an exact count
    /// stays exact when the SDK unloads the receipt.
    #[test]
    fn floors_are_marked() {
        let floor = |a: &Option<Anchor>| is_floor(a.as_ref());
        let r = id(100);
        let (_, a1, _) = step(None, &r, &memory(181, 200));
        assert!(floor(&a1), "first seen out of reach");
        let (_, a2, _) = step(a1.as_ref(), &r, &memory(111, 200));
        assert!(floor(&a2), "paged in, still short of the receipt");
        let (_, a3, _) = step(a2.as_ref(), &r, &memory(31, 200));
        assert!(!floor(&a3), "the receipt in memory");
        let (_, a4, _) = step(a3.as_ref(), &r, &memory(181, 200));
        assert!(!floor(&a4), "an exact count, the receipt unloaded");
        let (_, a5, _) = step(a4.as_ref(), &r, &memory(196, 205));
        assert!(!floor(&a5), "new messages on an exact count");
        // a restart: the SDK's stored count, higher than the 2 messages
        // in memory: shown as it is, and so is what comes after it
        let stored = Counts { unread: 16, ..Default::default() };
        let (_, a6, _) = settle(None, Some(&r), &memory(199, 200), stored);
        assert!(!floor(&a6), "a stored count");
        let (_, a6, _) = step(a6.as_ref(), &r, &memory(199, 203));
        assert!(!floor(&a6));
        // the SDK counting the 2 in memory: its "no better receipt"
        let (c, a7, _) = settle(None, Some(&r), &memory(199, 200), Counts { unread: 2, ..Default::default() });
        assert!(Unread { counts: c, floor: floor(&a7) }.unread_floor());
        // nothing in memory and nothing kept: the SDK's stored count
        let (c, a8, _) = settle(None, Some(&r), &[], stored);
        assert!(!Unread { counts: c, floor: floor(&a8) }.unread_floor());
        // "+" only where there is a number
        let (c, a9, _) = settle(None, Some(&r), &[state(5)], Counts::default());
        assert!(floor(&a9) && !Unread { counts: c, floor: true }.unread_floor());
    }

    /// A call room's call notification neither notifies nor counts, even
    /// with the server's notify action (an encrypted one has it); the same
    /// event elsewhere keeps it. Planted-bug: seen() without the call_room
    /// check (the room's line came up on each join, 12-09).
    #[test]
    fn a_call_rooms_notification_counts_for_nothing() {
        use matrix_sdk::ruma::push::Action;
        let own = user_id!("@me:x");
        let raw: matrix_sdk::ruma::serde::Raw<matrix_sdk::ruma::events::AnySyncTimelineEvent> =
            serde_json::from_value(json!({
                "type": "org.matrix.msc4075.rtc.notification", "event_id": "$n", "sender": "@a:x",
                "origin_server_ts": 1, "content": { "notification_type": "notification" },
            })).unwrap();
        let mut ev = TimelineEvent::from_plaintext(raw);
        ev.set_push_actions(vec![Action::Notify]);
        let s = seen(&ev, own, true);
        assert!(!s.notifies && !s.mentions && !s.unread);
        assert!(seen(&ev, own, false).notifies);
    }

    #[test]
    fn what_marks_unread() {
        let own = user_id!("@me:x.org");
        let m = |v: Value| marks_unread(&v, own);
        assert!(m(json!({"type": "m.room.message", "sender": "@a:x.org", "content": {"body": "hi"}})));
        assert!(m(json!({"type": "m.room.encrypted", "sender": "@a:x.org", "content": {}})));
        assert!(m(json!({"type": "m.sticker", "sender": "@a:x.org"})));
        assert!(m(json!({"type": "org.matrix.msc3381.poll.start", "sender": "@a:x.org"})));
        assert!(!m(json!({"type": "m.room.message", "sender": "@me:x.org"})), "own");
        assert!(!m(json!({"type": "m.reaction", "sender": "@a:x.org"})), "reaction");
        assert!(!m(json!({"type": "m.room.member", "sender": "@a:x.org", "state_key": "@a:x.org"})), "state");
        assert!(!m(json!({"type": "m.room.message", "sender": "@a:x.org",
                          "content": {"m.relates_to": {"rel_type": "m.replace", "event_id": "$x"}}})), "edit");
        assert!(!m(json!({"type": "m.room.message", "sender": "@a:x.org",
                          "unsigned": {"redacted_because": {"type": "m.room.redaction"}}})), "redacted");
        // a reply still counts
        assert!(m(json!({"type": "m.room.message", "sender": "@a:x.org",
                         "content": {"m.relates_to": {"m.in_reply_to": {"event_id": "$x"}}}})));
    }
}
