// SPDX-License-Identifier: GPL-3.0-or-later
//! JSON shapes handed to the UI: the room list and timeline items.

use std::collections::HashMap;
use std::sync::Arc;

use matrix_sdk::latest_events::LatestEventValue;
use matrix_sdk::notification_settings::{NotificationSettings, RoomNotificationMode};
use matrix_sdk::ruma::events::poll::start::PollKind;
use matrix_sdk::ruma::events::receipt::ReceiptThread;
use matrix_sdk::ruma::events::room::message::{GalleryItemType, GalleryMessageEventContent, MessageFormat, MessageType};
use matrix_sdk::ruma::events::{AnyMessageLikeEventContent, AnySyncTimelineEvent, StateEventType};
use matrix_sdk::ruma::{OwnedMxcUri, OwnedUserId, UserId};
use matrix_sdk::{Room, RoomState};
use matrix_sdk_ui::timeline::{
    EventSendState, MembershipChange, TimelineEventShieldState, MsgLikeKind, Profile, TimelineDetails, TimelineItem,
    ReactionsByKeyBySender, ThreadSummary, TimelineItemContent, TimelineItemKind, VirtualTimelineItem,
};
use serde_json::{json, Map, Value};

/// Text made safe inside HTML and its attributes (&, <, >, "); line
/// breaks stay, the caller turns them into <br> where it wants them.
pub(crate) fn escape_html(text: &str) -> String {
    text.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;")
}

fn ms(t: matrix_sdk::ruma::MilliSecondsSinceUnixEpoch) -> u64 {
    u64::from(t.0)
}

/// Someone whose read receipt the open room shows: the display name in
/// the room (else the localpart) and the picture's mxc address, looked
/// up once per open room (timeline.rs, receipt_names).
#[derive(Clone, Debug, Default, PartialEq)]
pub(crate) struct Reader {
    pub(crate) name: String,
    pub(crate) avatar: Option<String>,
}

pub(crate) async fn member_reader(room: &Room, user: &UserId) -> Reader {
    match room.get_member_no_sync(user).await {
        Ok(Some(m)) => Reader { name: m.name().to_owned(), avatar: m.avatar_url().map(|u| u.to_string()) },
        _ => Reader { name: user.localpart().to_owned(), avatar: None },
    }
}

/// A room member's display name, else the localpart of their id.
pub(crate) async fn member_name(room: &Room, user: &UserId) -> String {
    match room.get_member_no_sync(user).await {
        Ok(Some(m)) => m.name().to_owned(),
        _ => user.localpart().to_owned(),
    }
}

/// A room member's name in a one-line text (shown_name: with the id when
/// another member has the same name), else the localpart of their id; one
/// store read
pub(crate) async fn member_shown_name(room: &Room, user: &UserId) -> String {
    match room.get_member_no_sync(user).await {
        Ok(Some(m)) => shown_name(m.name(), user, m.name_ambiguous()),
        _ => user.localpart().to_owned(),
    }
}

/// A sender given as a string: its member_name, or the string itself
/// when it is no user id.
pub(crate) async fn sender_name(room: &Room, sender: &str) -> String {
    match UserId::parse(sender) {
        Ok(u) => member_name(room, &u).await,
        Err(_) => sender.to_owned(),
    }
}

/// A sender's name in a one-line text (room list, notification): with
/// the user id after it when another member has the same name, as
/// "Anna (@anna:server)" (audit UC7: a copied name looked the same).
pub(crate) fn shown_name(name: &str, user: &UserId, ambiguous: bool) -> String {
    if ambiguous { format!("{name} ({user})") } else { name.to_owned() }
}

/// A timeline sender's display name, else the localpart of their id.
pub(crate) fn profile_name(profile: &TimelineDetails<Profile>, user: &UserId) -> String {
    match profile {
        TimelineDetails::Ready(p) => p.display_name.clone().unwrap_or_else(|| user.localpart().to_owned()),
        _ => user.localpart().to_owned(),
    }
}

/// Who shared the key of a message decrypted from an MSC4268 key bundle
/// (the room's history, handed over at the invitation): their user id
/// and name, for the UI's "shared by" in place of "not verifiable".
pub(crate) fn shared_by(forwarder: Option<&UserId>, profile: Option<&TimelineDetails<Profile>>) -> Option<(String, String)> {
    let user = forwarder?;
    let name = profile.map_or_else(|| user.localpart().to_owned(), |p| profile_name(p, user));
    Some((user.to_string(), name))
}

/// A room's cached name, else its id.
pub(crate) fn room_name(room: &Room) -> String {
    room.cached_display_name().map(|n| n.to_string()).unwrap_or_else(|| room.room_id().to_string())
}

/// An event's raw JSON as a value (null if it cannot be read).
pub(crate) fn raw_value<T>(raw: &matrix_sdk::ruma::serde::Raw<T>) -> Value {
    serde_json::from_str(raw.json().get()).unwrap_or(Value::Null)
}

/// The name of a cache file for remote ids: the SHA-256 of the parts, each
/// after its length, in hex. No two keys share a file whatever the ids
/// hold, and the name stays 64 characters.
pub(crate) fn cache_name(parts: &[&str]) -> String {
    use sha2::{Digest, Sha256};
    let mut hash = Sha256::new();
    for part in parts {
        hash.update((part.len() as u64).to_le_bytes());
        hash.update(part.as_bytes());
    }
    hash.finalize().iter().map(|b| format!("{b:02x}")).collect()
}

/// File name of a room's cached avatar; the UI detects the image format.
pub(crate) fn avatar_file(dir: &std::path::Path, room: &Room) -> std::path::PathBuf {
    avatar_file_for(dir, room.room_id().as_str())
}

fn avatar_file_for(dir: &std::path::Path, room_id: &str) -> std::path::PathBuf {
    dir.join(format!("room-{}.img", cache_name(&[room_id])))
}

/// A room's avatar of 0.8.3 and before (named by the room id's letters and
/// digits, which two rooms can share) moved to `file` with its marker, when
/// the marker names `url`, the room's picture now: no picture of another
/// room is taken over. True when it was moved.
pub(crate) fn take_old_avatar(dir: &std::path::Path, room_id: &str, url: &str, file: &std::path::Path) -> bool {
    let safe: String = room_id.chars().filter(|c| c.is_ascii_alphanumeric()).collect();
    let old = dir.join(format!("{safe}.img"));
    let marker = old.with_extension("url");
    if std::fs::read_to_string(&marker).ok().as_deref().map(str::trim) != Some(url) {
        return false;
    }
    if std::fs::rename(&old, file).is_err() {
        return false;
    }
    std::fs::rename(&marker, file.with_extension("url")).ok();
    true
}

/// File name of a message sender's cached picture, by its mxc address (hex,
/// so two addresses never share a file; "sender-" keeps it apart from the
/// rooms' and the own one). Shared by every room that sender wrote in last.
pub(crate) fn sender_avatar_file(dir: &std::path::Path, mxc: &str) -> std::path::PathBuf {
    let hex: String = mxc.bytes().map(|b| format!("{b:02x}")).collect();
    dir.join(format!("sender-{hex}.img"))
}

/// The id of the room's latest remote event, for a read receipt on a room
/// without an open timeline.
pub(crate) fn latest_event_id(room: &Room) -> Option<matrix_sdk::ruma::OwnedEventId> {
    remote_id(&room.latest_event())
}

fn remote_id(value: &LatestEventValue) -> Option<matrix_sdk::ruma::OwnedEventId> {
    match value {
        LatestEventValue::Remote(ev) => ev.event_id().map(ToOwned::to_owned),
        _ => None,
    }
}

/// A direct chat for calls: marked direct and at most two joined, so a call
/// there is one-to-one and rings the other member. The one definition, for
/// the native call (rtc.rs) and the UI ("direct_call", app.nativeIn; review
/// 13).
pub(crate) async fn direct_call_room(room: &Room) -> bool {
    room.is_direct().await.unwrap_or(false) && room.joined_members_count() <= 2
}

/// Whether the room's latest event is one's own, sent here or from another
/// device: a notification must not show it as the news (Service.qml's
/// notify; 2026-12-17: one's own reaction, sent from another device, came in
/// with the message it answered and read as the other side's in a DM, where
/// the preview has no sender).
fn latest_is_own(value: &LatestEventValue, own: &UserId) -> bool {
    match value {
        LatestEventValue::Remote(ev) => own_sender(ev.sender().as_ref().map(|s| s.as_str()), own.as_str()),
        LatestEventValue::LocalIsSending(_) | LatestEventValue::LocalHasBeenSent { .. } | LatestEventValue::LocalCannotBeSent(_) => true,
        _ => false,
    }
}

fn own_sender(sender: Option<&str>, own: &str) -> bool {
    sender == Some(own)
}

/// A room list line before the names are looked up: nothing, a membership
/// change (its words need the room's members), or a text and its sender.
enum PreviewBase {
    Nothing,
    Membership(Box<matrix_sdk::ruma::events::room::member::SyncRoomMemberEvent>),
    Text(Option<Preview>, Option<OwnedUserId>),
}

fn preview_base(value: &LatestEventValue, own: &UserId) -> PreviewBase {
    match value {
        LatestEventValue::None => PreviewBase::Nothing,
        LatestEventValue::RemoteInvite { .. } => PreviewBase::Text(Some(Preview::kind("Invitation", "invitation")), None),
        LatestEventValue::Remote(ev) => match ev.raw().deserialize() {
            // a membership change says whose: "Anna joined", no sender in front
            Ok(AnySyncTimelineEvent::State(matrix_sdk::ruma::events::AnySyncStateEvent::RoomMember(m))) => {
                PreviewBase::Membership(Box::new(m))
            }
            Ok(event) => PreviewBase::Text(event_preview(&event), ev.sender()),
            Err(_) => PreviewBase::Text(None, None),
        },
        LatestEventValue::LocalIsSending(local)
        | LatestEventValue::LocalHasBeenSent { value: local, .. }
        | LatestEventValue::LocalCannotBeSent(local) => {
            let text = match local.content.deserialize() {
                Ok(AnyMessageLikeEventContent::RoomMessage(m)) => Some(message_preview(&m.msgtype)),
                Ok(_) => None,
                Err(_) => None,
            };
            PreviewBase::Text(text, Some(own.to_owned()))
        }
    }
}

/// What a room row takes from its latest event, all from ONE value: the
/// event's id (what a notification's reaction answers), whether it is
/// one's own, and its line. The SDK replaces the latest event while a row
/// is built (room_json awaits in between), so reading it once per field
/// tore rows (2026-12-19: the preview still one's own message while
/// `latest_own` and `latest_event_id` already told of the reply, so the
/// notification showed one's own text and no correction followed).
fn latest_fields(value: &LatestEventValue, own: &UserId) -> (Option<matrix_sdk::ruma::OwnedEventId>, bool, PreviewBase) {
    (remote_id(value), latest_is_own(value, own), preview_base(value, own))
}

/// One line for the room list: what the last message was, who sent it in
/// a group (`None` sender for direct chats and own messages say "You"),
/// and that sender's picture (its mxc address; none for one's own).
pub(crate) async fn preview(room: &Room, is_dm: bool) -> (Option<Preview>, Option<String>, Option<OwnedMxcUri>) {
    preview_named(room, preview_base(&room.latest_event(), room.own_user_id()), is_dm).await
}

async fn preview_named(room: &Room, base: PreviewBase, is_dm: bool) -> (Option<Preview>, Option<String>, Option<OwnedMxcUri>) {
    let (text, sender) = match base {
        PreviewBase::Nothing => return (None, None, None),
        PreviewBase::Membership(m) => return (Some(membership_preview(room, &m).await), None, None),
        PreviewBase::Text(text, sender) => (text, sender),
    };
    let Some(mut text) = text else { return (None, None, None) };
    // the sender only matters in a group
    if is_dm {
        return (Some(text), None, None);
    }
    let (who, picture) = match sender {
        // one's own: the app says "You" in the phone's language (`preview_sender_own`)
        Some(user) if user == room.own_user_id() => {
            text.own = true;
            (Some(OWN_SENDER.to_owned()), None)
        }
        Some(user) => match room.get_member_no_sync(&user).await {
            Ok(Some(m)) => (Some(shown_name(m.name(), &user, m.name_ambiguous())), m.avatar_url().map(ToOwned::to_owned)),
            _ => (Some(user.localpart().to_owned()), None),
        },
        None => (None, None),
    };
    (Some(text), who, picture)
}

/// The room list's English "You" before one's own last message; the app
/// shows its own word for it where `preview_sender_own` is set.
pub(crate) const OWN_SENDER: &str = "You";

/// A membership event in the room list: who, and what happened to them.
async fn membership_preview(room: &Room, event: &matrix_sdk::ruma::events::room::member::SyncRoomMemberEvent) -> Preview {
    let Some(original) = event.as_original() else { return Preview::kind("Membership changed", "membership") };
    let target = &original.state_key;
    let name = match original.content.displayname.clone() {
        Some(n) => n,
        None => member_name(room, target).await,
    };
    let prev = original.unsigned.prev_content.as_ref();
    // a request to join that was let in: the member's join, as the SDK's
    // latest event skips plain joins and kept "asked to join" (0.9.4, the
    // author's yes after the 9414 test)
    use matrix_sdk::ruma::events::room::member::MembershipState;
    if original.content.membership == MembershipState::Knock
        && matches!(room.get_member_no_sync(target).await, Ok(Some(m)) if *m.membership() == MembershipState::Join)
    {
        return membership_line(&MembershipState::Join, Some(&MembershipState::Knock), true, &name, None, false);
    }
    membership_line(
        &original.content.membership,
        prev.map(|p| &p.membership),
        original.sender == *target,
        &name,
        prev.and_then(|p| p.displayname.as_deref()),
        prev.is_some_and(|p| p.avatar_url != original.content.avatar_url),
    )
}

/// A membership line as a kind with the names as its arguments, the
/// English sentence as the fallback (0.9.4, the author's V1 round 2):
/// `name` the member's name now, `old_name` the name before, `self_done`
/// the member did it themselves, `picture` their picture changed.
fn membership_line(now: &matrix_sdk::ruma::events::room::member::MembershipState,
                   before: Option<&matrix_sdk::ruma::events::room::member::MembershipState>,
                   self_done: bool, name: &str, old_name: Option<&str>, picture: bool) -> Preview {
    use matrix_sdk::ruma::events::room::member::MembershipState as M;
    let one = |what: &str, kind: &'static str| Preview::with(format!("{name} {what}"), kind, vec![name.to_owned()]);
    match now {
        M::Join => match before {
            Some(M::Join) => match old_name {
                Some(old) if old != name => {
                    Preview::with(format!("{old} changed their name to {name}"), "member_renamed", vec![old.to_owned(), name.to_owned()])
                }
                _ if picture => one("changed their picture", "member_picture"),
                _ => one("changed their profile", "member_profile"),
            },
            _ => one("joined", "member_joined"),
        },
        M::Leave if self_done => one("left", "member_left"),
        M::Leave => one("was removed", "member_removed"),
        M::Invite => one("was invited", "member_invited"),
        M::Ban => one("was banned", "member_banned"),
        M::Knock => one("asked to join", "member_knocked"),
        _ => one("changed their membership", "member_changed"),
    }
}

fn event_preview(event: &AnySyncTimelineEvent) -> Option<Preview> {
    use matrix_sdk::ruma::events::{AnySyncMessageLikeEvent as M, AnySyncStateEvent as S, SyncMessageLikeEvent};
    Some(match event {
        AnySyncTimelineEvent::MessageLike(M::RoomMessage(SyncMessageLikeEvent::Original(e))) => {
            message_preview(&e.content.msgtype)
        }
        AnySyncTimelineEvent::MessageLike(M::RoomEncrypted(_)) => Preview::kind("Encrypted message", "encrypted"),
        AnySyncTimelineEvent::MessageLike(M::Sticker(_)) => Preview::kind("Sticker", "sticker"),
        AnySyncTimelineEvent::MessageLike(M::CallInvite(_)) => Preview::kind("Call", "call"),
        AnySyncTimelineEvent::MessageLike(M::PollStart(_)) => Preview::kind("Poll", "poll"),
        // a live location share: its start, stop and positions, never the place
        AnySyncTimelineEvent::MessageLike(M::Beacon(_)) | AnySyncTimelineEvent::State(S::BeaconInfo(_)) => {
            Preview::kind("Live location", "live_location")
        }
        AnySyncTimelineEvent::State(S::RoomMember(_)) => Preview::kind("Membership changed", "membership"),
        AnySyncTimelineEvent::State(S::RoomTopic(_)) => Preview::kind("Topic changed", "topic"),
        AnySyncTimelineEvent::State(S::RoomName(_)) => Preview::kind("Room renamed", "room_name"),
        AnySyncTimelineEvent::State(S::RoomAvatar(_)) => Preview::kind("Picture changed", "room_avatar"),
        _ => return None,
    })
}

/// A message's text as the room list previews it (decrypted already), ""
/// for anything that is not a message.
pub(crate) fn raw_message_preview(raw: &matrix_sdk::ruma::serde::Raw<AnySyncTimelineEvent>) -> Preview {
    use matrix_sdk::ruma::events::{AnySyncMessageLikeEvent as M, SyncMessageLikeEvent};
    match raw.deserialize() {
        Ok(AnySyncTimelineEvent::MessageLike(M::RoomMessage(SyncMessageLikeEvent::Original(e)))) => message_preview(&e.content.msgtype),
        _ => Preview::text(String::new()),
    }
}

/// What the room list, the inbox and a notification say for a voice
/// message, the English fallback of the kind "voice".
pub(crate) const VOICE_MESSAGE: &str = "Voice message";

/// A preview line: its text, and for what is not text (a photo, a call, a
/// topic changed) its kind, which the app shows in the phone's language
/// in place of the text (src/PreviewKinds.h; 0.9.4, the author's V1). The
/// text is then the English word, or for a file its name ("File: %1").
#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) struct Preview {
    pub(crate) text: String,
    pub(crate) kind: Option<&'static str>,
    /// what goes into the app's words (%1, %2): a file's name, a member's
    /// names
    pub(crate) args: Vec<String>,
    /// one's own in a group: the sender before it is "You"
    pub(crate) own: bool,
}

impl Preview {
    pub(crate) fn text(text: String) -> Self {
        Preview { text, kind: None, args: Vec::new(), own: false }
    }
    pub(crate) fn kind(text: &str, kind: &'static str) -> Self {
        Preview { text: text.to_owned(), kind: Some(kind), args: Vec::new(), own: false }
    }
    pub(crate) fn with(text: String, kind: &'static str, args: Vec<String>) -> Self {
        Preview { text, kind: Some(kind), args, own: false }
    }
}

fn message_preview(msg: &MessageType) -> Preview {
    // the text, line breaks kept, up to PREVIEW_CHARS characters: the list shows as
    // many lines as the user set (1 to 3) and fades the last
    let lines = |s: &str| {
        let t = s.trim();
        match t.char_indices().nth(crate::consts::PREVIEW_CHARS) {
            Some((i, _)) => t[..i].to_owned(),
            None => t.to_owned(),
        }
    };
    match msg {
        MessageType::Text(t) => Preview::text(lines(&t.body)),
        MessageType::Notice(t) => Preview::text(lines(&t.body)),
        MessageType::Emote(t) => Preview::text(format!("* {}", lines(&t.body))),
        MessageType::Image(_) => Preview::kind("Photo", "photo"),
        MessageType::Video(_) => Preview::kind("Video", "video"),
        MessageType::Gallery(g) if gallery_drawn(g) => Preview::kind("Photos", "photos"),
        // a voice message by its kind, not its file name (0.9.4, F44)
        MessageType::Audio(a) if a.voice.is_some() => Preview::kind(VOICE_MESSAGE, "voice"),
        MessageType::Audio(_) => Preview::kind("Audio", "audio"),
        // the app puts the file's name into "File: %1"
        MessageType::File(f) => {
            let name = f.filename.as_deref().unwrap_or(&f.body);
            Preview::with(format!("File: {name}"), "file", vec![name.to_owned()])
        }
        MessageType::Location(_) => Preview::kind("Location", "location"),
        other => Preview::text(lines(other.body())),
    }
}

/// `settings`: the account's notification settings, made once for a whole
/// room list (building them reads and parses the push rules). `prev`: the
/// room's last row, if any: an invitation keeps its `inviter_known` (a scan
/// of every joined room).
pub(crate) async fn room_json(room: &Room, avatar_dir: &std::path::Path, settings: &NotificationSettings, prev: Option<&Value>) -> Value {
    let name = match room.cached_display_name() {
        Some(n) => n.to_string(),
        None => match room.display_name().await {
            Ok(n) => n.to_string(),
            Err(_) => room.room_id().to_string(),
        },
    };
    let counts = room.unread_notification_counts();
    // the SDK's counts, kept when it unloads the receipt's message (core/unread.rs)
    let unread = crate::core::unread::counts(room).await;
    let ours = unread.counts;
    let avatar = avatar_file(avatar_dir, room);
    let mut avatar_meta = std::fs::metadata(&avatar).ok();
    // a picture cached by 0.8.3 is shown at once (a direct chat's, from
    // the peer, is taken over by the avatars task)
    if avatar_meta.is_none() {
        if let Some(url) = room.avatar_url() {
            if take_old_avatar(avatar_dir, room.room_id().as_str(), url.as_str(), &avatar) {
                avatar_meta = std::fs::metadata(&avatar).ok();
            }
        }
    }
    let is_dm = room.is_direct().await.unwrap_or(false);
    // the latest event read once: every field below that tells of it comes
    // from this one value (latest_fields)
    let latest = room.latest_event();
    let (latest_id, latest_own, base) = latest_fields(&latest, room.own_user_id());
    let (preview, preview_sender, sender_mxc) = preview_named(room, base, is_dm).await;
    // the sender's picture once the avatars task has it (it marks the room
    // changed then)
    let sender_avatar = sender_mxc.map(|u| sender_avatar_file(avatar_dir, u.as_str())).filter(|f| f.exists());
    // muted: the room's notification mode, as Room::notification_mode has it
    // (only a joined room has one; the default mode is never Mute)
    let muted = room.state() == RoomState::Joined
        && settings.get_user_defined_room_notification_mode(room.room_id()).await == Some(RoomNotificationMode::Mute);
    // the own last message was read by someone else
    let own_read = match &latest {
        LatestEventValue::Remote(ev) if ev.sender().as_deref() == Some(room.own_user_id()) => match ev.event_id() {
            Some(id) => room
                .load_event_receipts(
                    matrix_sdk::ruma::events::receipt::ReceiptType::Read,
                    &ReceiptThread::Unthreaded,
                    &id,
                )
                .await
                .map(|r| r.iter().any(|(user, _)| user != room.own_user_id()))
                .unwrap_or(false),
            None => false,
        },
        _ => false,
    };
    // an upgraded room points to its successor
    let replaced_by = room.successor_room().map(|s| s.room_id.to_string());
    // what the user may change about who joins, and a space's rooms
    let (can_join_rules, can_children) = match room.power_levels().await {
        Ok(l) => (
            l.user_can_send_state(room.own_user_id(), StateEventType::RoomJoinRules),
            l.user_can_send_state(room.own_user_id(), StateEventType::SpaceChild),
        ),
        Err(_) => (false, false),
    };
    let state_keys = |events: Vec<matrix_sdk::deserialized_responses::RawAnySyncOrStrippedState>| -> Vec<String> {
        events
            .into_iter()
            .filter_map(|ev| match ev {
                matrix_sdk::deserialized_responses::RawAnySyncOrStrippedState::Sync(raw) => {
                    let v = raw_value(&raw);
                    let live = v.get("content").and_then(Value::as_object).is_some_and(|c| !c.is_empty());
                    if live { v.get("state_key").and_then(Value::as_str).map(str::to_owned) } else { None }
                }
                _ => None,
            })
            .collect()
    };
    // a space's rooms by id: the room list's filter by space follows them
    // down through the subspaces (RoomLists::spaceKeys)
    let child_ids = if room.is_space() {
        state_keys(room.get_state_events(StateEventType::SpaceChild).await.unwrap_or_default())
    } else {
        Vec::new()
    };
    let children = child_ids.len();
    let parents = state_keys(room.get_state_events(StateEventType::SpaceParent).await.unwrap_or_default());
    // who sent an invitation: their name, else their id; and whether we
    // share a room with them (a stranger's invitation can stay quiet)
    let (inviter, inviter_known, invite_reason) = if room.state() == RoomState::Invited {
        match room.invite_details().await.ok() {
            Some(i) => {
                // once per invitation (until a full pass): a stranger's was a
                // store read for every joined room on every pass naming it
                let kept = prev.filter(|p| p["state"] == "invited").and_then(|p| p["inviter_known"].as_bool());
                let mut known = kept.unwrap_or(false);
                if kept.is_none() {
                    for r in room.client().joined_rooms() {
                        if matches!(r.get_member_no_sync(&i.inviter_id).await, Ok(Some(m)) if *m.membership() == matrix_sdk::ruma::events::room::member::MembershipState::Join) {
                            known = true;
                            break;
                        }
                    }
                }
                let reason = i.invitee.event().reason().and_then(invite_reason);
                let name = match i.inviter {
                    Some(m) => m.name().to_owned(),
                    None => i.inviter_id.to_string(),
                };
                (Some(name), known, reason)
            }
            None => (None, false, None),
        }
    } else {
        (None, false, None)
    };
    json!({
        "inviter": inviter,
        "inviter_known": inviter_known,
        // the invitation's reason, the sender's text: one line, capped
        "invite_reason": invite_reason,
        "muted": muted,
        "own_read": own_read,
        "replaced_by": replaced_by,
        "has_avatar": avatar_meta.is_some(),
        "avatar_path": avatar_meta.as_ref().map(|_| avatar.to_string_lossy().into_owned()),
        // the file's age: the picture's URL changes with it, past Qt's image cache
        "avatar_v": avatar_meta.and_then(|m| m.modified().ok())
            .and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok()).map(|d| d.as_secs()),
        "room_id": room.room_id().as_str(),
        "name": name,
        "preview": preview.as_ref().map(|p| p.text.as_str()),
        // what the app says in place of the text, in the phone's language
        "preview_kind": preview.as_ref().and_then(|p| p.kind),
        "preview_args": preview.as_ref().map(|p| p.args.as_slice()).filter(|a| !a.is_empty()),
        "preview_sender": preview_sender,
        "preview_sender_own": preview.as_ref().is_some_and(|p| p.own),
        "latest_own": latest_own,
        "preview_sender_avatar": sender_avatar.map(|f| f.to_string_lossy().into_owned()),
        "topic": room.topic(),
        "alias": room.canonical_alias().map(|a| a.to_string()),
        "is_dm": is_dm,
        // a call room (MSC3417, Element's video rooms): its call is joined
        // from the room page, never started there
        "call_room": room.is_call(),
        "direct_call": direct_call_room(room).await,
        // the person of a direct chat: the invite dialog's contacts
        "dm_user": if is_dm {
            room.direct_targets().iter().find_map(|t| t.as_user_id().map(|u| u.to_string()))
        } else {
            None
        },
        // a call is running here (someone is in it, from the room's state)
        "in_call": room.has_active_room_call(),
        "is_fav": room.is_favourite(),
        "is_low": room.is_low_priority(),
        // the tags of one's own (m.tag u.*), without "u.", sorted
        "tags": room.tags().await.ok().flatten().map(|t| crate::core::rooms::user_tag_names(&t)).unwrap_or_default(),
        "unread": ours.unread,
        // `unread` is at least this many: counted short of our receipt
        // (the room list shows "20+"; core/unread.rs)
        "unread_floor": unread.unread_floor(),
        // the same for `notifications` where the number is ours (higher
        // than the server's): a room set to all messages shows that one
        "notifications_floor": unread.floor && ours.notifications > counts.notification_count,
        // "Mark as unread" (m.marked_unread): unread with no count
        "marked_unread": room.is_marked_unread(),
        // how big the room is, for the room page (its member list loads later)
        "joined_members": room.joined_members_count(),
        // the server's counts, or the ones computed here from the push rules
        // and read receipts when those are higher (the server's stayed at 0
        // for a room set to "all messages")
        // (less the verification requests among them, which the server
        // counts and Rustrx does not: core/unread.rs, 0.9.4 F29)
        "notifications": counts.notification_count.saturating_sub(ours.quiet).max(ours.notifications),
        // the server's own count: a rise is a message the homeserver pushed
        // (the push channel's liveness check, src/UnifiedPush.cpp)
        "server_notifications": counts.notification_count,
        "highlights": counts.highlight_count.max(ours.mentions),
        // the unread mentions the inbox lists (core/inbox.rs), newest first
        "inbox": crate::core::inbox::row_items(room.own_user_id(), room.room_id()),
        "ts": latest.timestamp().map(ms),
        // what a notification's reaction answers
        "latest_event_id": latest_id.map(|e| e.to_string()),
        "state": match room.state() { RoomState::Invited => "invited", RoomState::Joined => "joined", _ => "other" },
        "encrypted": room.encryption_state().is_encrypted(),
        "is_space": room.is_space(),
        "join_rule": crate::core::join_rule_name(room.join_rule().as_ref()),
        "can_join_rules": can_join_rules,
        "can_manage_children": can_children,
        // a space's rooms (its children), and the spaces a room says it is in
        "children": children,
        "child_ids": child_ids,
        "parents": parents,
    })
}

/// An invitation's reason as the room list shows it: its sender's text on
/// one line (runs of white space one space), at most INVITE_REASON_MAX
/// characters; blank is none.
pub(crate) fn invite_reason(text: &str) -> Option<String> {
    let line = text.split_whitespace().collect::<Vec<_>>().join(" ");
    if line.is_empty() {
        return None;
    }
    Some(match line.char_indices().nth(crate::consts::INVITE_REASON_MAX) {
        Some((cut, _)) => format!("{}…", &line[..cut]),
        None => line,
    })
}

/// Rooms that belong in the list: joined or invited, spaces too (marked
/// is_space; the UI keeps them apart). Left rooms are left out.
pub(crate) fn listed(room: &Room) -> bool {
    matches!(room.state(), RoomState::Joined | RoomState::Invited)
}

/// The core's order of the list: invitations first, then by the last
/// activity, the id breaking ties.
fn room_order(r: &Value) -> (bool, std::cmp::Reverse<u64>, &str) {
    (r["state"] != "invited", std::cmp::Reverse(r["ts"].as_u64().unwrap_or(0)), r["room_id"].as_str().unwrap_or(""))
}

/// Invitations first, then by the last activity; the id breaks ties, so
/// rooms without a timestamp come in the same order in every list.
/// Favourites and the tabs' own orders are the UI's (RoomLists). Borrowed
/// keys: a String per comparison was most of the sort.
pub(crate) fn sorted_rooms<'a>(rooms: impl IntoIterator<Item = &'a Value>) -> Vec<&'a Value> {
    let mut rooms: Vec<&Value> = rooms.into_iter().collect();
    rooms.sort_by(|a, b| room_order(a).cmp(&room_order(b)));
    rooms
}

/// The room list's stream as sent (protocol: `rooms`): each event has the
/// ids of all rooms in the list's order, and only the rows new or changed
/// since the stream's last event, all of them when `full`.
pub(crate) struct RoomsDiff {
    stream: u64,
    seq: u64,
    full: bool,
    order: Vec<String>,
}

impl RoomsDiff {
    pub(crate) fn new(stream: u64) -> Self {
        RoomsDiff { stream, seq: 0, full: true, order: Vec::new() }
    }

    /// The next pass sends every row (the UI asked, or a full rebuild).
    pub(crate) fn resync(&mut self) {
        self.full = true;
    }

    /// The event's fields for these rows (in the list's order,
    /// sorted_rooms), or None when no row changed and the order is the
    /// same; `changed` tells the rows made anew since the last pass that
    /// differ from what was sent.
    pub(crate) fn pass(&mut self, sorted: &[&Value], changed: impl Fn(&str) -> bool) -> Option<Map<String, Value>> {
        let full = std::mem::take(&mut self.full);
        let mut items = Map::new();
        let mut order = Vec::with_capacity(sorted.len());
        for r in sorted {
            let id = r["room_id"].as_str().unwrap_or("");
            order.push(id.to_owned());
            if full || changed(id) {
                items.insert(id.to_owned(), (*r).clone());
            }
        }
        if !full && items.is_empty() && order == self.order {
            return None;
        }
        self.order = order;
        self.seq += 1;
        let mut out = Map::new();
        out.insert("stream".into(), json!(self.stream));
        out.insert("seq".into(), json!(self.seq));
        out.insert("full".into(), json!(full));
        out.insert("order".into(), json!(self.order));
        out.insert("items".into(), Value::Object(items));
        Some(out)
    }
}

/// The names members had by the membership and profile rows among the
/// items, the newest last: a member who left or was banned keeps no name in
/// the room's state (the SDK's profile and a ban's own event have none), so
/// their messages and the ban's row fell back to the raw ID (0.9.4 F32).
pub(crate) fn names_from_history<'a>(items: impl IntoIterator<Item = &'a std::sync::Arc<TimelineItem>>) -> HashMap<String, String> {
    let mut known = HashMap::new();
    for item in items {
        let Some(e) = item.as_event() else { continue };
        match e.content() {
            TimelineItemContent::MembershipChange(ch) => {
                if let Some(n) = ch.display_name() {
                    known.insert(ch.user_id().to_string(), n);
                }
            }
            TimelineItemContent::ProfileChange(change) => {
                if let Some(n) = change.displayname_change().and_then(|c| c.new.clone()) {
                    known.insert(change.user_id().to_string(), n);
                }
            }
            _ => {}
        }
        if let TimelineDetails::Ready(p) = e.sender_profile() {
            if let Some(n) = &p.display_name {
                known.insert(e.sender().to_string(), n.clone());
            }
        }
    }
    known
}

/// An item's JSON with the name a member had (names_from_history) where
/// it has none now: the sender's, and a membership row's subject's.
pub(crate) fn item_json_named(item: &TimelineItem, own: &UserId, names: &HashMap<OwnedUserId, Reader>, known: &HashMap<String, String>) -> Value {
    let mut v = item_json(item, own, names);
    if let Some(e) = item.as_event() {
        let member = match e.content() {
            TimelineItemContent::MembershipChange(ch) if ch.display_name().is_none() => {
                Some((ch.user_id().to_string(), membership_text(ch.change())))
            }
            _ => None,
        };
        name_from_history(&mut v, member.as_ref().map(|(u, t)| (u.as_str(), *t)), known);
    }
    v
}

/// The pure part of item_json_named: `member` the membership row's subject
/// without a name and the row's words.
fn name_from_history(v: &mut Value, member: Option<(&str, &str)>, known: &HashMap<String, String>) {
    let unnamed = v.get("sender_name").is_none_or(Value::is_null);
    if unnamed {
        if let Some(n) = v.get("sender").and_then(Value::as_str).and_then(|s| known.get(s)) {
            v["sender_name"] = json!(n);
        }
    }
    if let Some((user, text)) = member {
        if let Some(n) = known.get(user) {
            v["body"] = json!(text.replace("%1", n));
            // the app's words take the name too
            if v.get("body_kind").is_some() {
                v["body_args"] = json!([n]);
            }
        }
    }
}

/// A membership row's English sentence, %1 the member (the fallback of
/// the app's words; `membership_kind`).
fn membership_text(change: Option<MembershipChange>) -> &'static str {
    use MembershipChange::*;
    match change {
        Some(Joined) => "%1 joined",
        Some(Left) => "%1 left",
        Some(Banned) => "%1 was banned",
        Some(Unbanned) => "%1 was unbanned",
        Some(Kicked) => "%1 was removed",
        Some(Invited) => "%1 was invited",
        Some(KickedAndBanned) => "%1 was removed and banned",
        Some(InvitationAccepted) => "%1 accepted the invitation",
        Some(InvitationRejected) => "%1 declined the invitation",
        Some(InvitationRevoked) => "The invitation to %1 was withdrawn",
        Some(Knocked) => "%1 asked to join",
        Some(KnockAccepted) => "%1 was let in",
        Some(KnockRetracted) => "%1 withdrew the request to join",
        Some(KnockDenied) => "%1 was turned down",
        _ => "%1 changed their membership",
    }
}

/// A membership row's kind, which the app words with the member's name
/// (round 3 of the author's V1; the room list's are `membership_line`'s).
fn membership_kind(change: Option<MembershipChange>) -> &'static str {
    use MembershipChange::*;
    match change {
        Some(Joined) => "member_joined",
        Some(Left) => "member_left",
        Some(Banned) => "member_banned",
        Some(Unbanned) => "member_unbanned",
        Some(Kicked) => "member_removed",
        Some(Invited) => "member_invited",
        Some(KickedAndBanned) => "member_removed_banned",
        Some(InvitationAccepted) => "member_accepted",
        Some(InvitationRejected) => "member_declined",
        Some(InvitationRevoked) => "member_invite_withdrawn",
        Some(Knocked) => "member_knocked",
        Some(KnockAccepted) => "member_let_in",
        Some(KnockRetracted) => "member_knock_withdrawn",
        Some(KnockDenied) => "member_turned_down",
        _ => "member_changed",
    }
}

/// A timeline row's line: its English `body` (the fallback), and the kind
/// and arguments the app words it with (`body_kind`, `body_args`)
fn put_line(o: &mut Map<String, Value>, line: Preview) {
    put(o, "body", line.text);
    if let Some(kind) = line.kind {
        put(o, "body_kind", kind);
    }
    if !line.args.is_empty() {
        put(o, "body_args", line.args);
    }
}

/// A member's profile change as a line: who, by the name they had before
/// a rename (else the one they have now; their id where there is none; with the id after a name
/// another member has too, audit UC7), and what changed when it is one
/// thing. `name`: the display name before and after, when it changed.
/// Only the tests read the English line on its own.
#[cfg(test)]
fn profile_change_text(user: &UserId, name: Option<(Option<&str>, Option<&str>)>, picture: bool,
                       current: Option<&str>, ambiguous: bool) -> String {
    profile_change_line(user, name, picture, current, ambiguous).text
}

/// profile_change_text as a kind with its names (`member_renamed`: the
/// name before and the new one; `member_picture`, `member_profile`: who)
fn profile_change_line(user: &UserId, name: Option<(Option<&str>, Option<&str>)>, picture: bool,
                       current: Option<&str>, ambiguous: bool) -> Preview {
    // on a rename the name before, none if there was none (the new one
    // would read "Bo changed their name to Bo")
    let shown = match name {
        Some((old, _)) => old,
        None => current,
    };
    let who = match shown {
        Some(n) => shown_name(n, user, ambiguous),
        None => user.to_string(),
    };
    match (name, picture) {
        (Some((_, Some(new))), false) => {
            Preview::with(format!("{who} changed their name to {new}"), "member_renamed", vec![who.clone(), new.to_owned()])
        }
        (None, true) => Preview::with(format!("{who} changed their picture"), "member_picture", vec![who]),
        _ => Preview::with(format!("{who} changed their profile"), "member_profile", vec![who]),
    }
}

/// A room state change as a line, in the words of the room's settings;
/// a type the app has no words for is named as it is.
fn state_text(kind: &str) -> String {
    match kind {
        "m.room.name" => "Room renamed",
        "m.room.topic" => "Topic changed",
        "m.room.avatar" => "Picture changed",
        "m.room.power_levels" => "Roles and permissions changed",
        "m.room.join_rules" => "Who can join changed",
        "m.room.history_visibility" => "Who can read the history changed",
        "m.room.guest_access" => "Guest access changed",
        "m.room.canonical_alias" | "m.room.aliases" => "Addresses changed",
        "m.room.server_acl" => "Server access changed",
        "m.room.encryption" => "Encryption turned on",
        "m.room.tombstone" => "Room upgraded",
        "m.room.pinned_events" => "Pinned messages changed",
        "m.room.create" => "Room created",
        "m.space.child" => "The space's rooms changed",
        _ => return format!("{kind} changed"),
    }
    .to_owned()
}

/// state_text as a kind; another state event's type is the argument
fn state_line(kind: &str) -> Preview {
    let k = match kind {
        "m.room.name" => "room_name",
        "m.room.topic" => "topic",
        "m.room.avatar" => "room_avatar",
        "m.room.power_levels" => "state_roles",
        "m.room.join_rules" => "state_join_rule",
        "m.room.history_visibility" => "state_history",
        "m.room.guest_access" => "state_guests",
        "m.room.canonical_alias" | "m.room.aliases" => "state_addresses",
        "m.room.server_acl" => "state_servers",
        "m.room.encryption" => "state_encryption",
        "m.room.tombstone" => "state_upgraded",
        "m.room.pinned_events" => "state_pins",
        "m.room.create" => "state_created",
        "m.space.child" => "state_space_rooms",
        _ => return Preview::with(state_text(kind), "state_other", vec![kind.to_owned()]),
    };
    Preview::kind(&state_text(kind), k)
}

/// A row's send_state ("sending", "failed", "sent") and whether it is
/// still our local echo. The SDK keeps a sent message as a local echo in
/// Sent { event_id } until its copy comes back through the sync, which
/// replaces it with a remote item (no send state): sent, but not yet in
/// the room (the time line's single check, the double once it is)
fn send_state(state: Option<&EventSendState>) -> (&'static str, bool) {
    match state {
        Some(EventSendState::NotSentYet { .. }) => ("sending", true),
        Some(EventSendState::SendingFailed { .. }) => ("failed", true),
        Some(EventSendState::Sent { .. }) => ("sent", true),
        None => ("sent", false),
    }
}

fn put(o: &mut Map<String, Value>, k: &str, v: impl Into<Value>) {
    o.insert(k.to_string(), v.into());
}

/// Base 83, as blurha.sh writes it.
const BLURHASH_DIGITS: &str = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz#$%*+,-.:;=?@[]^_{|}~";

/// Whether a blurhash from an event (or for one) is one: 6 to 166 base 83
/// characters, as many as its first one announces (4 + 2 per component,
/// 1 to 9 components each way). The UI checks the colours too
/// (src/Blurhash.h); this keeps anything longer from reaching it.
pub(crate) fn blurhash_ok(b: &str) -> bool {
    if !(6..=166).contains(&b.len()) || !b.bytes().all(|c| BLURHASH_DIGITS.as_bytes().contains(&c)) {
        return false;
    }
    let flag = BLURHASH_DIGITS.find(b.as_bytes()[0] as char).unwrap_or(0);
    // 9 x 9 at most ('|'); the last two characters would say 10 down
    let (nx, ny) = (flag % 9 + 1, flag / 9 + 1);
    flag <= 80 && b.len() == 4 + 2 * nx * ny
}

/// The newer blurhash of MSC2448, `blurhash` without a prefix, which the
/// SDK does not read: from the event as it came (its latest edit's new
/// content first). Only the one field is read; everything else is skipped.
pub(crate) fn raw_blurhash(raw: &matrix_sdk::ruma::serde::Raw<AnySyncTimelineEvent>) -> Option<String> {
    #[derive(serde::Deserialize)]
    struct Info {
        blurhash: Option<String>,
    }
    #[derive(serde::Deserialize)]
    struct Content {
        info: Option<Info>,
        #[serde(rename = "m.new_content")]
        new_content: Option<Box<Content>>,
    }
    let c = raw.get_field::<Content>("content").ok().flatten()?;
    let from = |c: &Content| c.info.as_ref().and_then(|i| i.blurhash.clone());
    c.new_content.as_deref().and_then(from).or_else(|| from(&c)).filter(|b| blurhash_ok(b))
}

/// Whether a thread message's reply is only the fallback for clients
/// without threads (MSC3440: `is_falling_back` true): the room's timeline
/// then shows it as a thread reply without a quote (0.9.4, the author's
/// yes to F17). The SDK drops it itself in a thread's own timeline only.
/// A real reply inside a thread (the flag false or absent) keeps its quote.
pub(crate) fn raw_thread_fallback(raw: &matrix_sdk::ruma::serde::Raw<AnySyncTimelineEvent>) -> bool {
    let Ok(Some(c)) = raw.get_field::<Value>("content") else { return false };
    let r = &c["m.relates_to"];
    r["rel_type"].as_str() == Some("m.thread") && r["is_falling_back"] == Value::Bool(true)
}

/// MSC4193's mark on a picture or video, under the name Cinny sends.
pub(crate) const SPOILER_KEY: &str = "page.codeberg.everypizza.msc4193.spoiler";

/// Whether a picture or video is marked as a spoiler: MSC4193 under
/// Cinny's name (true) or the stable `m.spoiler` (an object, or true),
/// in the content or an edit's new content.
pub(crate) fn raw_spoiler(raw: &matrix_sdk::ruma::serde::Raw<AnySyncTimelineEvent>) -> bool {
    let Ok(Some(c)) = raw.get_field::<Value>("content") else { return false };
    let marked = |c: &Value| {
        c.get(SPOILER_KEY) == Some(&Value::Bool(true))
            || matches!(c.get("m.spoiler"), Some(Value::Bool(true) | Value::Object(_)))
    };
    marked(&c) || c.get("m.new_content").is_some_and(marked)
}

fn message_json(o: &mut Map<String, Value>, msg: &matrix_sdk_ui::timeline::Message) {
    put(o, "body", msg.body());
    put(o, "edited", msg.is_edited());
    msgtype_json(o, msg.msgtype());
}

/// A message's kind and what goes with it (a file's name, a picture's size).
fn msgtype_json(o: &mut Map<String, Value>, msgtype: &MessageType) {
    match msgtype {
        MessageType::Text(t) => {
            put(o, "type", "text");
            if let Some(f) = t.formatted.as_ref().filter(|f| f.format == MessageFormat::Html) {
                put(o, "html", f.body.as_str());
            }
        }
        MessageType::Notice(n) => {
            put(o, "type", "notice");
            if let Some(f) = n.formatted.as_ref().filter(|f| f.format == MessageFormat::Html) {
                put(o, "html", f.body.as_str());
            }
        }
        MessageType::Emote(_) => put(o, "type", "emote"),
        MessageType::Image(c) => {
            put(o, "type", "image");
            // the text sent with it, when the body is not just the file name
            put(o, "caption", c.caption());
            // for the file row a picture Rustrx does not draw becomes (audit UC2)
            put(o, "filename", c.filename());
            if let Some(i) = &c.info {
                put(o, "mime", i.mimetype.clone());
                put(o, "size", i.size.map(u64::from));
                put(o, "w", i.width.map(u64::from));
                put(o, "h", i.height.map(u64::from));
                put(o, "has_thumb", i.thumbnail_source.is_some());
                if let Some(b) = i.blurhash.as_deref().filter(|b| blurhash_ok(b)) {
                    put(o, "blurhash", b);
                }
            }
        }
        MessageType::File(c) => {
            put(o, "type", "file");
            // the text sent with it, when the body is not just the file name
            put(o, "caption", c.caption());
            put(o, "filename", c.filename.clone().unwrap_or_else(|| c.body.clone()));
            if let Some(i) = &c.info {
                put(o, "mime", i.mimetype.clone());
                put(o, "size", i.size.map(u64::from));
            }
        }
        MessageType::Audio(c) => {
            put(o, "type", "audio");
            // the text sent with it, when the body is not just the file name
            put(o, "caption", c.caption());
            // recorded as a voice message (its player has a speed toggle)
            if c.voice.is_some() {
                put(o, "voice", true);
            }
            if let Some(i) = &c.info {
                put(o, "mime", i.mimetype.clone());
                put(o, "size", i.size.map(u64::from));
                put(o, "duration", i.duration.map(|d| d.as_millis() as u64));
            }
        }
        MessageType::Video(c) => {
            put(o, "type", "video");
            // the text sent with it, when the body is not just the file name
            put(o, "caption", c.caption());
            if let Some(i) = &c.info {
                put(o, "mime", i.mimetype.clone());
                put(o, "size", i.size.map(u64::from));
                put(o, "duration", i.duration.map(|d| d.as_millis() as u64));
                put(o, "has_thumb", i.thumbnail_source.is_some());
                if let Some(b) = i.blurhash.as_deref().filter(|b| blurhash_ok(b)) {
                    put(o, "blurhash", b);
                }
            }
        }
        MessageType::Location(l) => {
            put(o, "type", "location");
            put(o, "geo_uri", l.geo_uri.as_str());
        }
        // several pictures or videos in one message (MSC4274): one row with
        // its items, the gallery's text as the caption; a gallery with
        // anything else in it (a file, an audio file, an unknown item) is
        // its text, as before the flag (the UI's grid draws pictures only)
        MessageType::Gallery(g) if gallery_drawn(g) => {
            put(o, "type", "gallery");
            if !g.body.trim().is_empty() {
                put(o, "caption", g.body.as_str());
            }
            if let Some(f) = g.formatted.as_ref().filter(|f| f.format == MessageFormat::Html) {
                put(o, "html", f.body.as_str());
            }
            let items: Vec<Value> = g.itemtypes.iter().map(gallery_item_json).collect();
            put(o, "items", items);
        }
        MessageType::VerificationRequest(_) => put(o, "type", "verification"),
        // from the homeserver itself (m.server_notice): a text the UI
        // marks, so no message can pass for one
        MessageType::ServerNotice(_) => {
            put(o, "type", "text");
            put(o, "server_notice", true);
        }
        other => {
            put(o, "type", "text");
            if let Some(t) = custom_msgtype(other) {
                put(o, "msgtype", t);
            }
        }
    }
}

/// Whether a gallery is drawn as a grid: one to GALLERY_MESSAGE_MAX_ITEMS items,
/// each a picture or a video.
pub(crate) fn gallery_drawn(g: &GalleryMessageEventContent) -> bool {
    !g.itemtypes.is_empty()
        && g.itemtypes.len() <= crate::consts::GALLERY_MESSAGE_MAX_ITEMS
        && g.itemtypes.iter().all(|i| matches!(i, GalleryItemType::Image(_) | GalleryItemType::Video(_)))
}

/// One item of a drawn gallery, as a picture's or video's row carries it.
fn gallery_item_json(item: &GalleryItemType) -> Value {
    let mut o = Map::new();
    match item {
        GalleryItemType::Image(c) => msgtype_json(&mut o, &MessageType::Image(c.clone())),
        GalleryItemType::Video(c) => msgtype_json(&mut o, &MessageType::Video(c.clone())),
        _ => {}
    }
    Value::Object(o)
}

/// A gallery's item as the message type it would be alone (its file is
/// fetched, named and typed as that one's); None for an index outside it.
pub(crate) fn gallery_item(msgtype: &MessageType, index: usize) -> Option<MessageType> {
    let MessageType::Gallery(g) = msgtype else { return None };
    match g.itemtypes.get(index)? {
        GalleryItemType::Image(c) => Some(MessageType::Image(c.clone())),
        GalleryItemType::Video(c) => Some(MessageType::Video(c.clone())),
        GalleryItemType::File(c) => Some(MessageType::File(c.clone())),
        GalleryItemType::Audio(c) => Some(MessageType::Audio(c.clone())),
        _ => None,
    }
}

/// Whether any item of a gallery is marked as a spoiler (raw_spoiler's
/// names, on the item): the whole gallery is covered then.
pub(crate) fn raw_gallery_spoiler(raw: &matrix_sdk::ruma::serde::Raw<AnySyncTimelineEvent>) -> bool {
    let Ok(Some(c)) = raw.get_field::<Value>("content") else { return false };
    let marked = |c: &Value| {
        c.get("itemtypes").and_then(Value::as_array).is_some_and(|items| {
            items.iter().any(|i| {
                i.get(SPOILER_KEY) == Some(&Value::Bool(true))
                    || matches!(i.get("m.spoiler"), Some(Value::Bool(true) | Value::Object(_)))
            })
        })
    };
    marked(&c) || c.get("m.new_content").is_some_and(marked)
}

/// A message type the core shows as text: its msgtype when it is none of
/// the spec's, as Element's chat effects (nic.custom.confetti and the
/// like), for the UI to play (qml/effects.js); None for the spec's own.
pub(crate) fn custom_msgtype(t: &MessageType) -> Option<&str> {
    match t {
        MessageType::_Custom(_) => Some(t.msgtype()),
        _ => None,
    }
}

/// One reaction key as the rows carry it: how many, whether we are among
/// them, and who (their ids, each once, in the order they reacted; the
/// list of who reacted asks for their names, member_names).
pub(crate) fn reaction_json<'a>(key: &str, senders: impl Iterator<Item = &'a str>, own: &str) -> Value {
    let mut ids: Vec<&str> = Vec::new();
    for s in senders {
        if !ids.contains(&s) {
            ids.push(s);
        }
    }
    json!({"key": key, "count": ids.len(), "me": ids.contains(&own), "senders": ids})
}

/// A thread root's summary as its row shows it. Since the SDK 0.20 a root
/// whose replies are all redacted keeps a summary with none: no thread
/// mark then, as with 0.19, which dropped the summary.
fn shown_thread_summary(summary: Option<&ThreadSummary>) -> Option<&ThreadSummary> {
    summary.filter(|s| s.num_replies > 0)
}

/// `sender`: the sender's display name and whether another member has it too.
/// `reactions`: the item's; since the SDK 0.20 every item carries them, but
/// only a message's go into its row, as before (state rows get theirs from
/// state_reactions.rs).
fn content_json(o: &mut Map<String, Value>, content: &TimelineItemContent, reactions: &ReactionsByKeyBySender, own: &UserId, sender: (Option<&str>, bool)) {
    match content {
        TimelineItemContent::MsgLike(m) => {
            let reactions: Vec<Value> = reactions
                .iter()
                .map(|(key, senders)| reaction_json(key, senders.keys().map(|u| u.as_str()), own.as_str()))
                .collect();
            if !reactions.is_empty() {
                put(o, "reactions", reactions);
            }
            if let Some(reply) = &m.in_reply_to {
                let mut r = Map::new();
                put(&mut r, "event_id", reply.event_id.as_str());
                match &reply.event {
                    TimelineDetails::Ready(ev) => {
                        put(&mut r, "sender", ev.sender.as_str());
                        if let TimelineDetails::Ready(p) = &ev.sender_profile {
                            put(&mut r, "sender_name", p.display_name.clone());
                            // another member has this name: the UI adds the id (audit UC7)
                            if p.display_name_ambiguous {
                                put(&mut r, "sender_ambiguous", true);
                            }
                        }
                        if let Some(msg) = ev.content.as_message() {
                            put(&mut r, "body", msg.body());
                            // a voice message: the quote says so, not its file name (F44)
                            if matches!(msg.msgtype(), MessageType::Audio(a) if a.voice.is_some()) {
                                put(&mut r, "voice", true);
                            }
                            // the formatting too: custom emoji show in the quote
                            let formatted = match msg.msgtype() {
                                MessageType::Text(t) => t.formatted.as_ref(),
                                MessageType::Notice(n) => n.formatted.as_ref(),
                                _ => None,
                            };
                            if let Some(f) = formatted.filter(|f| f.format == MessageFormat::Html) {
                                put(&mut r, "html", f.body.as_str());
                            }
                        } else if let Some(st) = ev.content.as_sticker() {
                            put(&mut r, "body", st.content().body.as_str());
                        } else {
                            tracing::debug!(event = %reply.event_id, "reply: the original is not a message");
                        }
                    }
                    // fetched by the timeline task; the quote says so meanwhile
                    TimelineDetails::Unavailable | TimelineDetails::Pending => put(&mut r, "pending", true),
                    TimelineDetails::Error(e) => {
                        tracing::debug!(event = %reply.event_id, "reply: original not available: {e}");
                        put(&mut r, "missing", true);
                    }
                }
                put(o, "reply_to", Value::Object(r));
            }
            if let Some(root) = &m.thread_root {
                put(o, "thread_root", root.as_str());
            }
            // a thread's root: how many replies, and the latest
            if let Some(summary) = shown_thread_summary(m.thread_summary.as_ref()) {
                let mut t = Map::new();
                put(&mut t, "count", summary.num_replies);
                if let TimelineDetails::Ready(latest) = &summary.latest_event {
                    let who = profile_name(&latest.sender_profile, &latest.sender);
                    put(&mut t, "latest_sender_name", who);
                    // the name in its person's colour
                    put(&mut t, "latest_sender", latest.sender.as_str());
                    // for the read check (timeline.rs, thread_unread)
                    if let matrix_sdk_ui::timeline::TimelineEventItemId::EventId(id) = &latest.identifier {
                        put(&mut t, "latest_id", id.as_str());
                    }
                    put(&mut t, "latest_ts", ms(latest.timestamp));
                    put(&mut t, "latest_own", latest.sender == own);
                    if let Some(msg) = latest.content.as_message() {
                        put(&mut t, "latest_body", msg.body());
                    }
                }
                put(o, "thread", Value::Object(t));
            }
            match &m.kind {
                MsgLikeKind::Message(msg) => message_json(o, msg),
                MsgLikeKind::Sticker(s) => {
                    put(o, "type", "sticker");
                    put(o, "body", s.content().body.as_str());
                }
                MsgLikeKind::Poll(poll) => {
                    // question, answers with their votes, whether we voted, whether it ended
                    let r = poll.results();
                    put(o, "type", "poll");
                    put(o, "body", r.question.as_str());
                    let answers: Vec<Value> = r
                        .answers
                        .iter()
                        .map(|a| {
                            let voters = r.votes.get(&a.id).cloned().unwrap_or_default();
                            json!({
                                "id": a.id,
                                "text": a.text,
                                "count": voters.len(),
                                "mine": voters.iter().any(|v| v == own.as_str()),
                            })
                        })
                        .collect();
                    put(o, "answers", answers);
                    put(o, "max_selections", r.max_selections);
                    put(o, "disclosed", poll_disclosed(&r.kind));
                    put(o, "ended", r.end_time.is_some());
                }
                MsgLikeKind::Redacted => put(o, "type", "redacted"),
                MsgLikeKind::UnableToDecrypt(m) => {
                    put(o, "type", "utd");
                    // refused by restricted mode's trust requirement: why
                    if let Some(cause) = utd_cause(m) {
                        put(o, "utd_cause", cause);
                    }
                }
                MsgLikeKind::LiveLocation(share) => {
                    // a place as the rows know it, plus the share's end and
                    // whether it still runs (stopped, or its time up when
                    // this row was made: the UI checks the end itself), and
                    // the newest position and its time once one came
                    put(o, "type", "location");
                    put_line(o, Preview::kind("Live location", "live_location"));
                    put(o, "live_until", ms(share.ts()).saturating_add(share.timeout().as_millis().min(u64::MAX as u128) as u64));
                    put(o, "live", share.is_live());
                    if let Some(last) = share.latest_location() {
                        put(o, "geo_uri", last.geo_uri());
                        put(o, "located_at", ms(last.ts()));
                    }
                }
                _ => put(o, "type", "unknown"),
            }
        }
        TimelineItemContent::MembershipChange(ch) => {
            put(o, "type", "membership");
            let who = ch.display_name().unwrap_or_else(|| ch.user_id().to_string());
            put_line(o, Preview::with(membership_text(ch.change()).replace("%1", &who), membership_kind(ch.change()), vec![who]));
        }
        TimelineItemContent::ProfileChange(p) => {
            put(o, "type", "state");
            let name = p.displayname_change().map(|c| (c.old.as_deref(), c.new.as_deref()));
            put_line(o, profile_change_line(p.user_id(), name, p.avatar_url_change().is_some(), sender.0, sender.1));
        }
        TimelineItemContent::OtherState(s) => {
            put(o, "type", "state");
            put_line(o, state_line(&s.content().event_type().to_string()));
        }
        TimelineItemContent::FailedToParseMessageLike { event_type, error } => {
            put(o, "type", "unknown");
            log_unparsed(&event_type.to_string(), &error.to_string());
        }
        TimelineItemContent::FailedToParseState { event_type, error, .. } => {
            put(o, "type", "unknown");
            log_unparsed(&event_type.to_string(), &error.to_string());
        }
        TimelineItemContent::CallInvite | TimelineItemContent::RtcNotification { .. } => {
            put(o, "type", "call");
            put_line(o, Preview::kind("Call", "call"));
        }
    }
}

pub(crate) fn item_json(item: &TimelineItem, own: &UserId, names: &HashMap<OwnedUserId, Reader>) -> Value {
    let mut o = Map::new();
    put(&mut o, "id", item.unique_id().0.as_str());
    match item.kind() {
        TimelineItemKind::Virtual(v) => match v {
            VirtualTimelineItem::DateDivider(ts) => {
                put(&mut o, "kind", "date");
                put(&mut o, "ts", ms(*ts));
            }
            VirtualTimelineItem::ReadMarker => put(&mut o, "kind", "readmarker"),
            VirtualTimelineItem::TimelineStart => put(&mut o, "kind", "start"),
        },
        TimelineItemKind::Event(e) => {
            put(&mut o, "kind", "event");
            put(&mut o, "event_id", e.event_id().map(|id| id.to_string()));
            put(&mut o, "txn_id", e.transaction_id().map(|id| id.to_string()));
            put(&mut o, "sender", e.sender().as_str());
            if let TimelineDetails::Ready(p) = e.sender_profile() {
                put(&mut o, "sender_name", p.display_name.clone());
                // another member has this name: the UI adds the id (audit UC7)
                if p.display_name_ambiguous {
                    put(&mut o, "sender_ambiguous", true);
                }
                // the picture beside a group's run of messages, fetched by
                // the UI through the emote cache as the read markers' are
                if let Some(a) = &p.avatar_url {
                    put(&mut o, "sender_avatar", a.as_str());
                }
            }
            put(&mut o, "is_own", e.is_own());
            put(&mut o, "ts", ms(e.timestamp()));
            // who has read up to here (a receipt sits on the last event read)
            let reader_ids: Vec<&UserId> =
                e.read_receipts().keys().map(|u| &**u).filter(|u| is_other_reader(u, own, e.sender())).collect();
            if !reader_ids.is_empty() {
                let readers: Vec<&str> =
                    reader_ids.iter().map(|u| names.get(*u).map_or_else(|| u.localpart(), |r| r.name.as_str())).collect();
                put(&mut o, "read_by", readers);
                // their ids in the same order: each name in its person's colour
                put(&mut o, "read_by_ids", reader_ids.iter().map(|u| u.as_str()).collect::<Vec<_>>());
            }
            let receipts: Vec<(&UserId, u64)> =
                e.read_receipts().iter().map(|(u, r)| (&**u, r.ts.map(ms).unwrap_or(0))).collect();
            let markers = read_markers(&receipts, own, names);
            if !markers.is_empty() {
                put(&mut o, "read_markers", markers);
            }
            put(&mut o, "editable", e.is_editable());
            // a warning on messages from unverified or unknown devices
            match e.get_shield(false) {
                TimelineEventShieldState::Red { code } => put(&mut o, "shield", format!("red:{code:?}")),
                TimelineEventShieldState::Grey { code } => put(&mut o, "shield", format!("grey:{code:?}")),
                TimelineEventShieldState::None => {}
            }
            if let Some((user, name)) = shared_by(e.forwarder(), e.forwarder_profile()) {
                put(&mut o, "shared_by", user);
                put(&mut o, "shared_by_name", name);
            }
            put(&mut o, "highlight", e.is_highlighted());
            if let Some(EventSendState::NotSentYet { progress: Some(p) }) = e.send_state() {
                put(&mut o, "upload_done", p.progress.current as u64);
                put(&mut o, "upload_total", p.progress.total as u64);
            }
            // why a send failed, where it is no use trying again: the file
            // is larger than the server takes (tchncs.de's proxy answered
            // 413 to a video, and "send again" could never work)
            // or the encryption step got no answer (keys/claim hung for
            // 30 s in matrix.org's outage of 2026-11-29)
            if let Some(EventSendState::SendingFailed { error, .. }) = e.send_state() {
                if send_error_too_large(&error.to_string()) {
                    put(&mut o, "send_error", "too_large");
                } else if send_error_encryption(error) {
                    put(&mut o, "send_error", "encryption");
                } else if let Some((kind, users, devices)) = send_problem(error) {
                    // refused by the room-key strategy (session.rs): who it is
                    // about, and for unsigned devices which (the message's Block)
                    put(&mut o, "send_error", kind);
                    put(&mut o, "send_error_users", users);
                    if !devices.is_empty() {
                        put(&mut o, "send_error_devices", devices);
                    }
                }
            }
            let (state, local) = send_state(e.send_state());
            put(&mut o, "send_state", state);
            if local {
                put(&mut o, "local_echo", true);
            }
            let sender = match e.sender_profile() {
                TimelineDetails::Ready(p) => (p.display_name.as_deref(), p.display_name_ambiguous),
                _ => (None, false),
            };
            content_json(&mut o, e.content(), e.reactions(), own, sender);
            // a message the SDK could not read: a bridge's encrypted file
            // without its checksum is read here leniently and shows as its
            // kind ("integrity_unchecked"); anything else is a line saying
            // it cannot be read ("unreadable"), never nothing
            if matches!(e.content(), TimelineItemContent::FailedToParseMessageLike { .. }) {
                match e.original_json().and_then(|raw| serde_json::from_str::<Value>(raw.json().get()).ok()).as_ref().and_then(lenient_message) {
                    Some(msgtype) => {
                        msgtype_json(&mut o, &msgtype);
                        put(&mut o, "integrity_unchecked", true);
                    }
                    None => put(&mut o, "unreadable", true),
                }
            }
            // a thread reply's fallback quote: the event's own relation (an
            // edit's JSON carries m.replace); a local echo has none and keeps it
            if o.contains_key("thread_root") && e.original_json().is_some_and(raw_thread_fallback) {
                o.remove("reply_to");
            }
            // a picture's or video's blurhash under the newer name
            if !o.contains_key("blurhash") && matches!(o.get("type").and_then(Value::as_str), Some("image" | "video")) {
                if let Some(b) = e.latest_json().and_then(raw_blurhash) {
                    put(&mut o, "blurhash", b);
                }
            }
            // a picture or video to cover until tapped (MSC4193); a caption
            // edit by another client may leave the mark out: once marked,
            // the original keeps it covered
            if matches!(o.get("type").and_then(Value::as_str), Some("image" | "video"))
                && (e.original_json().is_some_and(raw_spoiler) || e.latest_json().is_some_and(raw_spoiler))
            {
                put(&mut o, "spoiler", true);
            }
            if o.get("type").and_then(Value::as_str) == Some("gallery")
                && (e.original_json().is_some_and(raw_gallery_spoiler) || e.latest_json().is_some_and(raw_gallery_spoiler))
            {
                put(&mut o, "spoiler", true);
            }
            // a call membership (Element Call's): who joined or left the call,
            // from the event itself (the timeline knows it only as some state)
            if let TimelineItemContent::OtherState(st) = e.content() {
                let kind = st.content().event_type().to_string();
                if kind.ends_with("call.member") {
                    let left = e
                        .original_json()
                        .and_then(|raw| raw.get_field::<Value>("content").ok().flatten())
                        .map_or(false, |c| c.as_object().map_or(true, |m| m.is_empty()));
                    let who = profile_name(e.sender_profile(), e.sender());
                    let line = if left {
                        Preview::with(format!("{who} left the call"), "call_left", vec![who.to_string()])
                    } else {
                        Preview::with(format!("{who} joined the call"), "call_joined", vec![who.to_string()])
                    };
                    put_line(&mut o, line);
                }
            }
        }
    }
    Value::Object(o)
}

/// Whether an item shows readers' names (read_by, read_markers): a receipt
/// on it other than ours.
pub(crate) fn has_readers(item: &TimelineItem, own: &UserId) -> bool {
    item.as_event().map_or(false, |e| e.read_receipts().keys().any(|u| u != own))
}

/// The people whose read receipt sits on an item, for the pictures beside
/// its bubble (Element's read markers): everyone but us (ours is
/// `own_read`), the sender too (whose message is their receipt, and who
/// would else show nowhere), the newest receipt first, the id breaking
/// ties; each `{user_id, name, avatar}`, `avatar` the picture's mxc
/// address where the member has one.
fn read_markers(receipts: &[(&UserId, u64)], own: &UserId, names: &HashMap<OwnedUserId, Reader>) -> Vec<Value> {
    let mut list: Vec<&(&UserId, u64)> = receipts.iter().filter(|(u, _)| *u != own).collect();
    list.sort_by(|a, b| b.1.cmp(&a.1).then_with(|| a.0.cmp(b.0)));
    list.into_iter()
        .map(|(u, ts)| {
            let known = names.get(*u);
            let mut m = Map::new();
            put(&mut m, "user_id", u.as_str());
            put(&mut m, "name", known.map_or_else(|| u.localpart(), |r| r.name.as_str()));
            if let Some(a) = known.and_then(|r| r.avatar.as_deref()) {
                put(&mut m, "avatar", a);
            }
            // when they read it (the message's details list it), where the receipt says
            if *ts > 0 {
                put(&mut m, "ts", *ts);
            }
            Value::Object(m)
        })
        .collect()
}

fn is_other_reader(reader: &UserId, own: &UserId, sender: &UserId) -> bool {
    reader != own && reader != sender
}

/// A thread root's latest reply, for the unread check: (root, latest, its
/// time, whether it is our own), as `content_json` puts it into `thread`.
pub(crate) fn thread_latest(item: &TimelineItem, own: &UserId) -> Option<(String, String, u64, bool)> {
    let e = item.as_event()?;
    let root = e.event_id()?.to_string();
    let summary = e.content().as_msglike()?.thread_summary.as_ref()?;
    let TimelineDetails::Ready(latest) = &summary.latest_event else { return None };
    let matrix_sdk_ui::timeline::TimelineEventItemId::EventId(id) = &latest.identifier else { return None };
    Some((root, id.to_string(), ms(latest.timestamp), latest.sender == own))
}

/// What the core puts on an item besides its own JSON: our read receipt,
/// a thread's unread mark, a state row's reactions (state_reactions.rs),
/// a reply's original fetched in an earlier open (timeline.rs).
#[derive(Clone, Debug, Default, PartialEq)]
pub(crate) struct Extras {
    pub(crate) own_read: bool,
    pub(crate) thread_unread: Option<bool>,
    pub(crate) reactions: Option<Value>,
    pub(crate) reply: Option<Value>,
}

impl Extras {
    fn put_on(&self, base: &Value) -> Value {
        let mut v = base.clone();
        if self.own_read {
            v["own_read"] = Value::Bool(true);
        }
        if let (Some(u), Some(t)) = (self.thread_unread, v.get_mut("thread")) {
            t["unread"] = Value::Bool(u);
        }
        if let Some(r) = &self.reactions {
            v["reactions"] = r.clone();
        }
        if let Some(r) = &self.reply {
            v["reply_to"] = r.clone();
        }
        v
    }
}

struct Sent<T> {
    /// the item it was made from: the SDK's items never change, a change
    /// is a new one (kept, not its address, so a freed one cannot match)
    item: Arc<T>,
    /// made with these reader names (`names_ver`) when it shows readers
    names_ver: Option<u64>,
    base: Value,
    extras: Extras,
}

/// One timeline stream's last snapshot as sent, per item id: each pass
/// sends the order of all ids and only the items that are new or changed
/// (protocol: `timeline`). An item is made into JSON again only when the
/// SDK replaced it or the reader names it shows were learned since; the
/// extras are compared on their own. `T` is the SDK's TimelineItem (any
/// type in the tests: the SDK makes its items only itself).
pub(crate) struct TimelineDiff<T> {
    stream: u64,
    seq: u64,
    full: bool,
    names_ver: u64,
    sent: HashMap<String, Sent<T>>,
    order: Vec<String>,
    /// items made into JSON by the last pass (perf: timeline_pass `made`)
    made: usize,
}

impl<T> TimelineDiff<T> {
    pub(crate) fn new(stream: u64) -> Self {
        TimelineDiff { stream, seq: 0, full: true, names_ver: 0, sent: HashMap::new(), order: Vec::new(), made: 0 }
    }

    /// The next pass sends every item (the UI asked, or the SDK reset the
    /// timeline).
    pub(crate) fn resync(&mut self) {
        self.full = true;
    }

    /// Reader names were learned: items showing readers are made again.
    pub(crate) fn names_changed(&mut self) {
        self.names_ver += 1;
    }

    /// How many items the last pass made into JSON (the others were kept).
    pub(crate) fn made(&self) -> usize {
        self.made
    }

    /// The event's fields for these items, oldest first, or None when
    /// nothing changed. `make` gives an item's JSON and whether it shows
    /// reader names; `extras` what goes on top.
    pub(crate) fn pass(
        &mut self,
        items: &[(String, Arc<T>)],
        mut make: impl FnMut(&T) -> (Value, bool),
        mut extras: impl FnMut(&T, &Value) -> Extras,
    ) -> Option<Value> {
        let full = std::mem::take(&mut self.full);
        self.made = 0;
        let mut changed = Map::new();
        let mut order = Vec::with_capacity(items.len());
        for (id, item) in items {
            order.push(id.clone());
            let fresh = self.sent.get(id).map_or(false, |s| {
                Arc::ptr_eq(&s.item, item) && s.names_ver.map_or(true, |v| v == self.names_ver)
            });
            if fresh {
                let s = self.sent.get_mut(id).expect("looked up");
                let x = extras(item, &s.base);
                if x != s.extras {
                    s.extras = x;
                    changed.insert(id.clone(), s.extras.put_on(&s.base));
                } else if full {
                    changed.insert(id.clone(), s.extras.put_on(&s.base));
                }
                continue;
            }
            let (base, uses_names) = make(item);
            self.made += 1;
            let x = extras(item, &base);
            let names_ver = uses_names.then_some(self.names_ver);
            let same = self.sent.get(id).map_or(false, |s| s.base == base && s.extras == x);
            if !same || full {
                changed.insert(id.clone(), x.put_on(&base));
            }
            self.sent.insert(id.clone(), Sent { item: item.clone(), names_ver, base, extras: x });
        }
        if self.sent.len() != order.len() {
            let keep: std::collections::HashSet<&String> = order.iter().collect();
            self.sent.retain(|id, _| keep.contains(id));
        }
        if !full && changed.is_empty() && order == self.order {
            return None;
        }
        self.order = order;
        self.seq += 1;
        Some(json!({"stream": self.stream, "seq": self.seq, "full": full, "order": self.order, "items": changed}))
    }
}

/// Whether a poll shows its votes while it is open: only a disclosed one
/// does; undisclosed and any kind unknown to ruma keep them until it ends.
fn poll_disclosed(kind: &PollKind) -> bool {
    matches!(kind, PollKind::Disclosed)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The latest event is one's own only when its sender is this account.
    /// Planted-bug: compare with `!=` (every other person's message would
    /// lose its text in the notification, one's own would show).
    #[test]
    fn the_latest_event_is_ones_own_by_its_sender() {
        assert!(own_sender(Some("@me:example.org"), "@me:example.org"));
        assert!(!own_sender(Some("@them:example.org"), "@me:example.org"));
        assert!(!own_sender(None, "@me:example.org"));
    }

    /// A row's latest id, "own" and line all come from one value: one's
    /// own message gives its own id, own and its text; the reply that
    /// replaced it gives the reply's id, not own and the reply's text.
    /// Planted-bug: take the line from another value than the id and
    /// "own" (the torn row of 2026-12-19: one's own text with the reply's
    /// id and own=false).
    #[test]
    fn a_rows_latest_fields_come_from_one_value() {
        use matrix_sdk::ruma::serde::Raw;
        let me = user_id!("@me:example.org");
        let remote = |id: &str, sender: &str, body: &str| {
            let v = json!({"type": "m.room.message", "event_id": id, "sender": sender, "origin_server_ts": 1,
                "content": {"msgtype": "m.text", "body": body}});
            let raw: Raw<AnySyncTimelineEvent> = Raw::from_json(serde_json::value::to_raw_value(&v).unwrap());
            LatestEventValue::Remote(matrix_sdk_base::deserialized_responses::TimelineEvent::from_plaintext(raw))
        };
        let shown = |value: &LatestEventValue| {
            let (id, own, base) = latest_fields(value, me);
            let (text, sender) = match base {
                PreviewBase::Text(text, sender) => (text.map(|p| p.text), sender.map(|s| s.to_string())),
                _ => (None, None),
            };
            (id.map(|i| i.to_string()), own, text, sender)
        };
        let mine = remote("$mine", "@me:example.org", "see you at eight");
        assert_eq!(shown(&mine), (Some("$mine".to_owned()), true, Some("see you at eight".to_owned()), Some("@me:example.org".to_owned())));
        let reply = remote("$reply", "@them:example.org", "sounds good");
        assert_eq!(shown(&reply), (Some("$reply".to_owned()), false, Some("sounds good".to_owned()), Some("@them:example.org".to_owned())));
        // nothing yet: no id, not own, no line
        assert!(matches!(latest_fields(&LatestEventValue::None, me), (None, false, PreviewBase::Nothing)));
    }
    use crate::consts::PREVIEW_CHARS;

    /// An invitation's reason: one line, capped, blank is none.
    /// Planted-bug: keep the newlines, cut by bytes (a panic inside a
    /// multi-byte letter), or return Some("") for white space.
    #[test]
    fn an_invitation_reason_is_one_capped_line() {
        use crate::consts::INVITE_REASON_MAX;
        assert_eq!(invite_reason("  come\n\n in\t please "), Some("come in please".to_owned()));
        assert_eq!(invite_reason(" \n\t "), None);
        assert_eq!(invite_reason(""), None);
        let long = "ä".repeat(INVITE_REASON_MAX + 5);
        let cut = invite_reason(&long).unwrap();
        assert_eq!(cut.chars().count(), INVITE_REASON_MAX + 1);
        assert!(cut.ends_with('…'));
        let exact = "x".repeat(INVITE_REASON_MAX);
        assert_eq!(invite_reason(&exact), Some(exact.clone()));
    }
    use matrix_sdk::ruma::user_id;

    /// A root whose replies are all redacted shows no thread mark: the SDK
    /// 0.20 keeps its summary with no replies, 0.19 dropped it.
    /// Planted-bug: return `summary` unfiltered (a "0 replies" mark).
    #[test]
    fn a_thread_without_replies_shows_no_mark() {
        let summary = |n| ThreadSummary { latest_event: TimelineDetails::Unavailable, num_replies: n };
        assert!(shown_thread_summary(None).is_none());
        assert!(shown_thread_summary(Some(&summary(0))).is_none());
        assert_eq!(shown_thread_summary(Some(&summary(3))).map(|s| s.num_replies), Some(3));
    }

    /// A live location row: a place, with its end (start plus duration)
    /// and whether it still runs; no position before one came. A stopped
    /// share keeps its end and is not live.
    /// Planted-bug: put the duration as the end, or `live` from the
    /// content's flag alone (a share whose time is up would read as live).
    #[test]
    fn live_location_row() {
        use matrix_sdk::ruma::events::beacon_info::BeaconInfoEventContent;
        use matrix_sdk::ruma::MilliSecondsSinceUnixEpoch;
        use matrix_sdk_ui::timeline::{LiveLocationState, MsgLikeContent, MsgLikeKind};
        let row = |info: BeaconInfoEventContent| {
            let content = TimelineItemContent::MsgLike(MsgLikeContent {
                kind: MsgLikeKind::LiveLocation(LiveLocationState::new(info)),
                in_reply_to: None,
                thread_root: None,
                thread_summary: None,
            });
            let mut o = Map::new();
            content_json(&mut o, &content, &ReactionsByKeyBySender::default(), user_id!("@me:example.org"), (None, false));
            o
        };
        let now = MilliSecondsSinceUnixEpoch::now();
        let running = row(BeaconInfoEventContent::new(None, std::time::Duration::from_secs(900), true, Some(now)));
        assert_eq!(running["type"], "location");
        assert_eq!(running["live"], true);
        assert_eq!(running["live_until"], u64::from(now.get()) + 900_000);
        assert!(running.get("geo_uri").is_none());
        let past = MilliSecondsSinceUnixEpoch(matrix_sdk::ruma::UInt::new(1_000_000).unwrap());
        let over = row(BeaconInfoEventContent::new(None, std::time::Duration::from_secs(60), true, Some(past)));
        assert_eq!(over["live"], false);
        assert_eq!(over["live_until"], 1_060_000u64);
        let stopped = row(BeaconInfoEventContent::new(None, std::time::Duration::from_secs(900), false, Some(now)));
        assert_eq!(stopped["live"], false);
    }

    /// The time line's checks: a sent message stays our local echo until
    /// its copy comes back through the sync (one check), the remote item
    /// is in the room (two). Planted-bugs: fold Sent into the remote case
    /// (no single check ever); call the remote item a local echo (no
    /// double check ever).
    #[test]
    fn a_sent_message_is_in_the_room_once_it_came_back() {
        let id = matrix_sdk::ruma::owned_event_id!("$e:example.org");
        assert_eq!(send_state(Some(&EventSendState::NotSentYet { progress: None })), ("sending", true));
        assert_eq!(send_state(Some(&EventSendState::Sent { event_id: id })), ("sent", true));
        assert_eq!(send_state(None), ("sent", false));
    }

    #[test]
    fn a_message_sender_is_not_shown_as_its_reader() {
        let own = user_id!("@y:example.org");
        let sender = user_id!("@x:example.org");
        let reader = user_id!("@z:example.org");

        assert!(!is_other_reader(sender, own, sender));
        assert!(!is_other_reader(own, own, sender));
        assert!(is_other_reader(reader, own, sender));
    }

    /// The pictures' list: everyone but us, the sender included, the
    /// newest receipt first (the id breaking ties), with the name and the
    /// picture where the member is known, the localpart where not.
    /// Planted-bugs: filter with is_other_reader (the sender gone, who then
    /// shows nowhere); leave our own in (twice beside `own_read`); sort
    /// oldest first; drop the localpart fallback; drop the `ts` (the
    /// details listed no times).
    #[test]
    fn read_markers_are_everyone_but_us_newest_first() {
        let own = user_id!("@y:example.org");
        let sender = user_id!("@x:example.org");
        let anna = user_id!("@anna:example.org");
        let bob = user_id!("@bob:example.org");
        let mut names = HashMap::new();
        names.insert(anna.to_owned(), Reader { name: "Anna".into(), avatar: Some("mxc://example.org/a".into()) });
        names.insert(sender.to_owned(), Reader { name: "Xaver".into(), avatar: None });
        let receipts = [(own, 50), (anna, 10), (sender, 30), (bob, 30)];
        assert_eq!(
            read_markers(&receipts, own, &names),
            vec![
                json!({"user_id": "@bob:example.org", "name": "bob", "ts": 30}),
                json!({"user_id": "@x:example.org", "name": "Xaver", "ts": 30}),
                json!({"user_id": "@anna:example.org", "name": "Anna", "avatar": "mxc://example.org/a", "ts": 10}),
            ]
        );
        assert!(read_markers(&[(own, 1)], own, &names).is_empty());
    }

    fn raw_event(content: Value) -> matrix_sdk::ruma::serde::Raw<AnySyncTimelineEvent> {
        let ev = json!({"type": "m.room.message", "event_id": "$e", "sender": "@a:b", "origin_server_ts": 1,
                        "content": content});
        matrix_sdk::ruma::serde::Raw::from_json_string(ev.to_string()).unwrap()
    }

    /// A blurhash comes from the sender: only a well-formed one, as long
    /// as its first character says, of base 83 characters, passes; one of
    /// 10 KB or with a character outside the alphabet does not.
    /// Planted-bugs: drop the length check against the components (a hash
    /// cut short, and the 10 KB one, pass); drop `flag <= 80` (10 down passes).
    #[test]
    fn blurhash_is_bounded() {
        assert!(blurhash_ok("LEHV6nWB2yk8pyo0adR*.7kCMdnj"));
        assert!(blurhash_ok("000000"));
        assert!(!blurhash_ok("LEHV6nWB2yk8pyo0adR*.7kCMdn"));
        assert!(!blurhash_ok("LEHV6nWB2yk8pyo0adR*.7kCMdnjj"));
        assert!(!blurhash_ok("LEHV6nWB2yk8pyo0adR*.7kCMdn/"));
        assert!(!blurhash_ok("LEHV6nWB2yk8pyo0adR*.7kCMdn\u{e9}"));
        assert!(!blurhash_ok(""));
        assert!(!blurhash_ok("0000"));
        let nine = format!("|{}", "0".repeat(165));
        assert!(blurhash_ok(&nine));
        assert!(!blurhash_ok(&format!("{nine}00")));
        // '}' and '~' say 10 down: 1 x 10 is 24 long, 2 x 10 is 44
        assert!(!blurhash_ok(&format!("}}{}", "0".repeat(22))));
        assert!(!blurhash_ok(&format!("~{}", "0".repeat(43))));
        let huge = format!("~{}", "0".repeat(10 * 1024));
        assert!(!blurhash_ok(&huge));
        // whatever the lengths and characters, it never panics
        let mut seed = 7u32;
        for len in 0..400 {
            let t: String = (0..len)
                .map(|_| {
                    seed = seed.wrapping_mul(1_103_515_245).wrapping_add(12_345);
                    char::from_u32((seed >> 16) % 0x250).unwrap_or('x')
                })
                .collect();
            let _ = blurhash_ok(&t);
        }
    }

    /// A thread message's reply drawn only when it is a real one: the
    /// fallback (is_falling_back true) is not, a reply inside a thread
    /// without the flag or with it false is, a plain reply is no thread's.
    /// Planted-bugs: read the flag as "present" (false counted); drop every
    /// reply of a thread message; ignore the rel_type.
    #[test]
    fn thread_fallback_reply_only() {
        let m = |rel: Value| raw_thread_fallback(&raw_event(json!({"msgtype": "m.text", "body": "x", "m.relates_to": rel})));
        assert!(m(json!({"rel_type": "m.thread", "event_id": "$root", "is_falling_back": true, "m.in_reply_to": {"event_id": "$last"}})));
        assert!(!m(json!({"rel_type": "m.thread", "event_id": "$root", "is_falling_back": false, "m.in_reply_to": {"event_id": "$other"}})));
        assert!(!m(json!({"rel_type": "m.thread", "event_id": "$root", "m.in_reply_to": {"event_id": "$other"}})));
        assert!(!m(json!({"is_falling_back": true, "m.in_reply_to": {"event_id": "$other"}})));
        assert!(!m(json!({"rel_type": "m.thread", "event_id": "$root", "is_falling_back": "true"})));
        assert!(!raw_thread_fallback(&raw_event(json!({"msgtype": "m.text", "body": "x"}))));
    }

    /// MSC4193's mark, as Cinny sends it and as the spec names it, also in
    /// an edit's new content; anything else is no spoiler.
    /// Planted-bugs: compare the key with any truthy value ("false" and
    /// false covered too); miss m.spoiler as an object (the spec's form).
    #[test]
    fn spoiler_under_both_names() {
        let m = |c: Value| raw_spoiler(&raw_event(c));
        let base = || json!({"msgtype": "m.image", "body": "a.jpg", "url": "mxc://a/b"});
        let mut c = base();
        c[SPOILER_KEY] = json!(true);
        assert!(m(c));
        let mut c = base();
        c["m.spoiler"] = json!({"reason": "food"});
        assert!(m(c));
        let mut c = base();
        c["m.spoiler"] = json!(true);
        assert!(m(c));
        let mut c = base();
        c[SPOILER_KEY] = json!(false);
        assert!(!m(c));
        let mut c = base();
        c[SPOILER_KEY] = json!("false");
        assert!(!m(c));
        assert!(!m(base()));
        let mut c = base();
        c["m.new_content"] = json!({"msgtype": "m.image", "body": "a.jpg", "url": "mxc://a/b", SPOILER_KEY: true});
        assert!(m(c));
    }

    /// The newer name of MSC2448 is read from the event itself, an edit's
    /// new content first; the SDK reads the unstable one.
    /// Planted-bug: read only the original content (the edit's hash is lost).
    #[test]
    fn blurhash_under_both_names() {
        let hash = "LEHV6nWB2yk8pyo0adR*.7kCMdnj";
        let plain = raw_event(json!({"msgtype": "m.image", "body": "a.jpg", "url": "mxc://a/b",
                                     "info": {"blurhash": hash, "w": 4, "h": 3}}));
        assert_eq!(raw_blurhash(&plain).as_deref(), Some(hash));
        let edited = raw_event(json!({"msgtype": "m.image", "body": "* a.jpg", "url": "mxc://a/b",
                                      "info": {"blurhash": "000000"},
                                      "m.new_content": {"msgtype": "m.image", "body": "a.jpg", "url": "mxc://a/c",
                                                        "info": {"blurhash": hash}}}));
        assert_eq!(raw_blurhash(&edited).as_deref(), Some(hash));
        let long = raw_event(json!({"msgtype": "m.image", "body": "a", "url": "mxc://a/b",
                                    "info": {"blurhash": "~".repeat(10 * 1024)}}));
        assert_eq!(raw_blurhash(&long), None);
        let none = raw_event(json!({"msgtype": "m.image", "body": "a", "url": "mxc://a/b", "info": {"w": 1}}));
        assert_eq!(raw_blurhash(&none), None);
        let odd = raw_event(json!({"msgtype": "m.image", "body": "a", "url": "mxc://a/b", "info": {"blurhash": 5}}));
        assert_eq!(raw_blurhash(&odd), None);
        // the unstable name, as the SDK reads it (its unstable-msc2448)
        let typed: matrix_sdk::ruma::events::room::message::RoomMessageEventContent = serde_json::from_value(
            json!({"msgtype": "m.image", "body": "a", "url": "mxc://a/b", "info": {"xyz.amorgan.blurhash": hash}}),
        )
        .unwrap();
        match typed.msgtype {
            MessageType::Image(c) => assert_eq!(c.info.unwrap().blurhash.as_deref(), Some(hash)),
            _ => panic!("not a picture"),
        }
    }

    fn ids(sorted: Value) -> Vec<String> {
        sorted.as_array().unwrap().iter().map(|r| r["room_id"].as_str().unwrap_or("?").to_owned()).collect()
    }

    fn room(id: &str, state: &str, ts: Value) -> Value {
        json!({"room_id": id, "state": state, "ts": ts})
    }

    fn in_order(rooms: Vec<Value>) -> Value {
        Value::Array(sorted_rooms(&rooms).into_iter().cloned().collect())
    }

    /// Two room ids with the same letters and digits get two files; a
    /// file under the old name is taken over once, with its marker, and
    /// only by the room whose picture the marker names.
    /// Planted-bugs: name the file by the room id's letters and digits
    /// again (the two rooms share it); drop the marker check in
    /// take_old_avatar (the other picture is taken over).
    #[test]
    fn room_avatar_files_are_one_per_room() {
        let dir = crate::testutil::test_dir("avatar-names");
        let (a, b) = ("!AbCdE:fmatrix.org", "!AbCdEf:matrix.org");
        assert_ne!(avatar_file_for(&dir, a), avatar_file_for(&dir, b));
        assert_ne!(cache_name(&["ab", "c"]), cache_name(&["a", "bc"]));
        let name = avatar_file_for(&dir, a).file_name().unwrap().to_string_lossy().into_owned();
        assert!(name.len() < 80 && name.starts_with("room-") && name.ends_with(".img"), "{name}");
        // the old file goes to a room whose picture it is not: it stays
        let (room, url) = ("!old:example.org", "mxc://example.org/pic");
        std::fs::write(dir.join("oldexampleorg.img"), b"picture").unwrap();
        std::fs::write(dir.join("oldexampleorg.url"), format!("{url}\n")).unwrap();
        let file = avatar_file_for(&dir, room);
        assert!(!take_old_avatar(&dir, "!o:ldexample.org", "mxc://example.org/other", &avatar_file_for(&dir, "!o:ldexample.org")));
        assert!(!take_old_avatar(&dir, room, "mxc://example.org/other", &file));
        assert!(dir.join("oldexampleorg.img").exists() && !file.exists());
        // its own room takes it, with the marker, once
        assert!(take_old_avatar(&dir, room, url, &file));
        assert_eq!(std::fs::read(&file).unwrap(), b"picture");
        assert_eq!(std::fs::read_to_string(file.with_extension("url")).unwrap().trim(), url);
        assert!(!dir.join("oldexampleorg.img").exists() && !dir.join("oldexampleorg.url").exists());
        assert!(!take_old_avatar(&dir, room, url, &file));
        std::fs::remove_dir_all(&dir).ok();
    }

    /// A sender's picture has a file of its own per mxc: two addresses that
    /// differ only in characters a filter would drop stay apart, and none
    /// can name a room's file, the own one or a path outside the folder.
    /// Planted-bug: keep only the alphanumeric characters of the mxc.
    #[test]
    fn sender_avatar_files_are_one_per_mxc() {
        let dir = std::path::Path::new("/a/avatars");
        let a = sender_avatar_file(dir, "mxc://example.org/ab-c");
        let b = sender_avatar_file(dir, "mxc://example.org/abc");
        assert_ne!(a, b);
        assert_eq!(a, sender_avatar_file(dir, "mxc://example.org/ab-c"));
        for f in [&a, &b, &sender_avatar_file(dir, "mxc://../../etc/x")] {
            assert_eq!(f.parent(), Some(dir));
            let name = f.file_name().unwrap().to_str().unwrap();
            assert!(name.starts_with("sender-") && name.ends_with(".img"), "{name}");
            assert!(name["sender-".len()..name.len() - 4].chars().all(|c| c.is_ascii_hexdigit()), "{name}");
        }
    }

    /// Invitations first, then the latest activity; favourites are not
    /// pinned (the UI has a tab for them).
    /// Planted-bug: drop the `Reverse` (oldest first), or compare
    /// `r["state"] == "invited"` (invitations last).
    #[test]
    fn rooms_sort_invitations_then_activity() {
        let rooms = vec![
            room("!old", "joined", json!(100)),
            room("!fav", "joined", json!(50)),
            room("!inv-old", "invited", json!(10)),
            room("!new", "joined", json!(300)),
            room("!inv-new", "invited", json!(200)),
        ];
        let mut rooms = rooms;
        rooms[1]["is_fav"] = json!(true);
        assert_eq!(ids(in_order(rooms)), ["!inv-new", "!inv-old", "!new", "!old", "!fav"]);
    }

    /// Equal times sort by id, so the list does not shuffle between two
    /// updates. The input is in reverse id order: a stable sort without the
    /// id would keep it.
    /// Planted-bug: drop the room id from the sort key.
    #[test]
    fn rooms_with_equal_times_sort_by_id() {
        let rooms = vec![room("!c", "joined", json!(5)), room("!b", "joined", json!(5)), room("!a", "joined", json!(5))];
        assert_eq!(ids(in_order(rooms)), ["!a", "!b", "!c"]);
        let rooms = vec![room("!c", "joined", Value::Null), room("!b", "joined", Value::Null), room("!a", "joined", Value::Null)];
        assert_eq!(ids(in_order(rooms)), ["!a", "!b", "!c"]);
    }

    /// A room without a usable time counts as never active (last among its
    /// kind); one without a state is not an invitation; nothing panics on
    /// odd shapes, and an empty list stays empty.
    /// Planted-bug: `r["ts"].as_u64().unwrap_or(u64::MAX)`.
    #[test]
    fn rooms_with_missing_fields_sort_last() {
        let rooms = vec![
            json!({"room_id": "!no-ts", "state": "joined"}),
            room("!str-ts", "joined", json!("12")),
            room("!neg-ts", "joined", json!(-1)),
            room("!ts", "joined", json!(1)),
            json!({"room_id": "!no-state", "ts": 2}),
            json!({"state": "invited"}),
            json!(null),
            json!("not a room"),
        ];
        let sorted = ids(in_order(rooms));
        // the invitation without an id; then by time; then all the "never"s by id
        // (the id-less non-objects sort as "" first among those)
        assert_eq!(sorted, ["?", "!no-state", "!ts", "?", "?", "!neg-ts", "!no-ts", "!str-ts"]);
        assert_eq!(in_order(vec![]), json!([]));
    }

    fn item_ids(ev: &Map<String, Value>) -> Vec<String> {
        let mut ids: Vec<String> = ev["items"].as_object().unwrap().keys().cloned().collect();
        ids.sort();
        ids
    }

    /// The first pass sends every row, marked full, in the list's order; a
    /// pass with nothing changed sends nothing; a changed row goes out
    /// alone, with the whole order.
    /// Planted-bug: put every row into `items` on a pass that is not full.
    #[test]
    fn rooms_diff_sends_only_changed_rows() {
        let mut d = RoomsDiff::new(4);
        let mut rows = vec![room("!a", "joined", json!(1)), room("!b", "joined", json!(2))];
        let first = d.pass(&sorted_rooms(&rows), |_| false).unwrap();
        assert_eq!(first["full"], json!(true));
        assert_eq!(first["stream"], json!(4));
        assert_eq!(first["seq"], json!(1));
        assert_eq!(first["order"], json!(["!b", "!a"]));
        assert_eq!(item_ids(&first), ["!a", "!b"]);
        assert_eq!(d.pass(&sorted_rooms(&rows), |_| false), None);
        rows[0]["ts"] = json!(3);
        let next = d.pass(&sorted_rooms(&rows), |id| id == "!a").unwrap();
        assert_eq!(next["full"], json!(false));
        assert_eq!(next["seq"], json!(2));
        assert_eq!(next["order"], json!(["!a", "!b"]));
        assert_eq!(item_ids(&next), ["!a"]);
        assert_eq!(next["items"]["!a"]["ts"], json!(3));
    }

    /// A room that went is told by the order alone; a resync sends every
    /// row again, even when nothing changed.
    /// Planted-bug: return None when no row changed (a left room stays in
    /// the UI's list).
    #[test]
    fn rooms_diff_removal_and_resync() {
        let mut d = RoomsDiff::new(1);
        let rows = vec![room("!a", "joined", json!(1)), room("!b", "joined", json!(2))];
        d.pass(&sorted_rooms(&rows), |_| false);
        let gone = d.pass(&sorted_rooms(&rows[..1]), |_| false).unwrap();
        assert_eq!(gone["order"], json!(["!a"]));
        assert!(item_ids(&gone).is_empty());
        d.resync();
        let again = d.pass(&sorted_rooms(&rows[..1]), |_| false).unwrap();
        assert_eq!(again["full"], json!(true));
        assert_eq!(again["seq"], json!(3));
        assert_eq!(item_ids(&again), ["!a"]);
        assert_eq!(d.pass(&sorted_rooms(&rows[..1]), |_| false), None);
    }

    fn msg(v: Value) -> MessageType {
        serde_json::from_value(v).unwrap()
    }

    /// The room list's line for a message: the text trimmed, emotes marked,
    /// media by kind, a file by name.
    /// Planted-bug: drop the `trim()` in `message_preview`, or the "* " of
    /// emotes.
    #[test]
    fn message_previews() {
        let p = |v: Value| { let m = message_preview(&msg(v)); (m.text, m.kind) };
        let text = |t: &str| (t.to_owned(), None);
        let kind = |t: &str, k: &'static str| (t.to_owned(), Some(k));
        assert_eq!(p(json!({"msgtype": "m.text", "body": "  hi\nthere \n"})), text("hi\nthere"));
        assert_eq!(p(json!({"msgtype": "m.notice", "body": "bot says"})), text("bot says"));
        assert_eq!(p(json!({"msgtype": "m.emote", "body": " waves "})), text("* waves"));
        assert_eq!(p(json!({"msgtype": "m.image", "body": "a.png", "url": "mxc://s/i"})), kind("Photo", "photo"));
        assert_eq!(p(json!({"msgtype": "m.video", "body": "v", "url": "mxc://s/v"})), kind("Video", "video"));
        assert_eq!(p(json!({"msgtype": "m.audio", "body": "a", "url": "mxc://s/a"})), kind("Audio", "audio"));
        // a voice message (MSC3245) by its kind, not its file name
        assert_eq!(p(json!({"msgtype": "m.audio", "body": "voice-1.ogg", "url": "mxc://s/a", "org.matrix.msc3245.voice": {}})),
                   kind("Voice message", "voice"));
        assert_eq!(p(json!({"msgtype": "m.location", "body": "here", "geo_uri": "geo:1,2"})), kind("Location", "location"));
        // a file: its name the argument the app puts into "File: %1"
        assert_eq!(p(json!({"msgtype": "m.file", "body": "see this", "filename": "r.pdf", "url": "mxc://s/f"})), kind("File: r.pdf", "file"));
        let file = message_preview(&msg(json!({"msgtype": "m.file", "body": "r.pdf", "url": "mxc://s/f"})));
        assert_eq!((file.text.as_str(), file.kind, file.args), ("File: r.pdf", Some("file"), vec!["r.pdf".to_owned()]));
        assert_eq!(p(json!({"msgtype": "org.example.custom", "body": " own kind "})), text("own kind"));
        assert_eq!(p(json!({"msgtype": "m.text", "body": ""})), text(""));
    }


    /// Long texts are cut at PREVIEW_CHARS characters, on a character
    /// boundary (multi-byte text must not panic or lose a character).
    /// Planted-bug: `nth(PREVIEW_CHARS - 1)`, or cut by bytes (`t[..PREVIEW_CHARS]`).
    #[test]
    fn long_previews_are_cut_at_characters() {
        let long: String = "ä😀".repeat(PREVIEW_CHARS);
        let got = message_preview(&msg(json!({"msgtype": "m.text", "body": long}))).text;
        assert_eq!(got.chars().count(), PREVIEW_CHARS);
        assert!(long.starts_with(&got));
        let exact = "x".repeat(PREVIEW_CHARS);
        assert_eq!(message_preview(&msg(json!({"msgtype": "m.text", "body": exact.clone()}))).text, exact);
        // the cut comes after the trim: leading blanks do not eat the budget
        let padded = format!("{}{}", " ".repeat(50), exact);
        assert_eq!(message_preview(&msg(json!({"msgtype": "m.text", "body": padded}))).text, exact);
    }

    fn event(v: Value) -> AnySyncTimelineEvent {
        serde_json::from_value(v).unwrap()
    }

    /// A server notice (m.server_notice) is a text row marked as one; a
    /// notice or text never carries the mark.
    /// Planted-bug: drop the ServerNotice arm (it came as a plain text).
    #[test]
    fn a_server_notice_is_marked_and_a_notice_is_not() {
        let empty = serde_json::Map::new;
        let mut data = empty();
        data.insert("server_notice_type".into(), json!("m.server_notice.usage_limit_reached"));
        let server = MessageType::new("m.server_notice", "limit".into(), data).expect("a server notice");
        let mut o = Map::new();
        msgtype_json(&mut o, &server);
        assert_eq!(o.get("type"), Some(&json!("text")));
        assert_eq!(o.get("server_notice"), Some(&json!(true)));
        for t in ["m.notice", "m.text"] {
            let mut o = Map::new();
            msgtype_json(&mut o, &MessageType::new(t, "hi".into(), empty()).unwrap());
            assert!(!o.contains_key("server_notice"), "{t}");
        }
    }

    fn gallery(items: Value) -> MessageType {
        serde_json::from_value(json!({"msgtype": "dm.filament.gallery", "body": "holiday", "itemtypes": items})).unwrap()
    }

    /// A gallery of pictures and videos is one row with its items, each
    /// as that picture or video alone would be; its text the caption.
    /// Planted-bug: drop the Gallery arm (it came as its text).
    #[test]
    fn a_gallery_is_one_row_with_its_items() {
        let g = gallery(json!([
            {"itemtype": "m.image", "body": "a.jpg", "url": "mxc://s/a", "info": {"w": 40, "h": 30, "mimetype": "image/jpeg", "size": 5}},
            {"itemtype": "m.video", "body": "b.mp4", "url": "mxc://s/b", "info": {"duration": 2000}},
        ]));
        let mut o = Map::new();
        msgtype_json(&mut o, &g);
        assert_eq!(o.get("type"), Some(&json!("gallery")));
        assert_eq!(o.get("caption"), Some(&json!("holiday")));
        let items = o["items"].as_array().unwrap();
        assert_eq!(items.len(), 2);
        assert_eq!(items[0]["type"], json!("image"));
        assert_eq!(items[0]["w"], json!(40));
        assert_eq!(items[0]["filename"], json!("a.jpg"));
        assert_eq!(items[1]["type"], json!("video"));
        assert_eq!(items[1]["duration"], json!(2000));
        assert_eq!(message_preview(&g), Preview::kind("Photos", "photos"));
        // each item fetched as itself; none past the end
        assert!(matches!(gallery_item(&g, 1), Some(MessageType::Video(_))));
        assert!(gallery_item(&g, 2).is_none());
    }

    /// A gallery with a file in it, an empty one or one past the limit is
    /// its text, as before the flag: the grid draws pictures and videos.
    /// Planted-bug: make gallery_drawn true for every gallery.
    #[test]
    fn other_galleries_stay_text() {
        let pic = json!({"itemtype": "m.image", "body": "a.jpg", "url": "mxc://s/a"});
        let file = json!({"itemtype": "m.file", "body": "a.pdf", "url": "mxc://s/f"});
        let many = Value::Array(vec![pic.clone(); crate::consts::GALLERY_MESSAGE_MAX_ITEMS + 1]);
        for items in [json!([pic, file]), json!([]), many] {
            let mut o = Map::new();
            msgtype_json(&mut o, &gallery(items));
            assert_eq!(o.get("type"), Some(&json!("text")));
            assert!(!o.contains_key("items"));
        }
    }

    /// A gallery is covered when any of its items is marked (both names).
    /// Planted-bug: look for the mark on the gallery's content only.
    #[test]
    fn a_marked_item_covers_the_gallery() {
        let item = |mark: Value| {
            let mut i = json!({"itemtype": "m.image", "body": "a.jpg", "url": "mxc://s/a"});
            if let Value::Object(m) = mark {
                i.as_object_mut().unwrap().extend(m);
            }
            i
        };
        let ev = |items: Value| raw_event(json!({"msgtype": "dm.filament.gallery", "body": "g", "itemtypes": items}));
        assert!(!raw_gallery_spoiler(&ev(json!([item(Value::Null), item(Value::Null)]))));
        assert!(raw_gallery_spoiler(&ev(json!([item(Value::Null), item(json!({SPOILER_KEY: true}))]))));
        assert!(raw_gallery_spoiler(&ev(json!([item(json!({"m.spoiler": {}}))]))));
    }

    /// A custom msgtype reaches the UI (a chat effect from Element), the
    /// spec's own do not.
    /// Planted-bug: return None for _Custom (no effect from others' /confetti).
    #[test]
    fn custom_msgtypes_named() {
        let empty = serde_json::Map::new;
        let fx = MessageType::new("io.element.effect.snowfall", "snow".into(), empty()).unwrap();
        assert_eq!(custom_msgtype(&fx), Some("io.element.effect.snowfall"));
        let text = MessageType::new("m.text", "hi".into(), empty()).unwrap();
        assert_eq!(custom_msgtype(&text), None);
        let notice = MessageType::new("m.server_notice", "n".into(), {
            let mut m = empty();
            m.insert("server_notice_type".into(), json!("m.server_notice.usage_limit_reached"));
            m
        });
        if let Ok(n) = notice {
            assert_eq!(custom_msgtype(&n), None);
        }
    }

    /// A membership line as a kind with its names (round 2 of the
    /// author's V1): each change its kind, a rename both names, a new
    /// picture only when the name stayed. Planted-bugs: a rename to the
    /// same name read as a rename; removed and left swapped; the old and
    /// new name in the wrong order.
    #[test]
    fn membership_lines() {
        use matrix_sdk::ruma::events::room::member::MembershipState as M;
        let l = |now: M, before: Option<M>, own: bool, old: Option<&str>, pic: bool| {
            let p = membership_line(&now, before.as_ref(), own, "Anna", old, pic);
            (p.text, p.kind.unwrap_or(""), p.args)
        };
        let anna = || vec!["Anna".to_owned()];
        assert_eq!(l(M::Join, None, true, None, false), ("Anna joined".into(), "member_joined", anna()));
        assert_eq!(l(M::Join, Some(M::Invite), true, None, false), ("Anna joined".into(), "member_joined", anna()));
        assert_eq!(l(M::Join, Some(M::Join), true, Some("Ann"), false),
                   ("Ann changed their name to Anna".into(), "member_renamed", vec!["Ann".to_owned(), "Anna".to_owned()]));
        assert_eq!(l(M::Join, Some(M::Join), true, Some("Anna"), true), ("Anna changed their picture".into(), "member_picture", anna()));
        assert_eq!(l(M::Join, Some(M::Join), true, Some("Anna"), false), ("Anna changed their profile".into(), "member_profile", anna()));
        assert_eq!(l(M::Leave, Some(M::Join), true, None, false), ("Anna left".into(), "member_left", anna()));
        assert_eq!(l(M::Leave, Some(M::Join), false, None, false), ("Anna was removed".into(), "member_removed", anna()));
        assert_eq!(l(M::Invite, None, false, None, false), ("Anna was invited".into(), "member_invited", anna()));
        assert_eq!(l(M::Ban, None, false, None, false), ("Anna was banned".into(), "member_banned", anna()));
        assert_eq!(l(M::Knock, None, true, None, false), ("Anna asked to join".into(), "member_knocked", anna()));
    }

    /// The other events the room list names.
    /// Planted-bug: map `RoomEncrypted` to None.
    #[test]
    fn event_previews() {
        let base = |kind: &str, content: Value, state: bool| {
            let mut e = json!({"type": kind, "content": content, "event_id": "$e", "sender": "@a:s", "origin_server_ts": 1});
            if state {
                e["state_key"] = json!("");
            }
            event(e)
        };
        let text = base("m.room.message", json!({"msgtype": "m.text", "body": "hello"}), false);
        let shown = |e: &AnySyncTimelineEvent| event_preview(e).map(|p| (p.text, p.kind));
        assert_eq!(shown(&text), Some(("hello".to_owned(), None)));
        let encrypted = base(
            "m.room.encrypted",
            json!({"algorithm": "m.megolm.v1.aes-sha2", "ciphertext": "x", "session_id": "s", "device_id": "D", "sender_key": "k"}),
            false,
        );
        assert_eq!(event_preview(&encrypted).map(|p| (p.text, p.kind)), Some(("Encrypted message".to_owned(), Some("encrypted"))));
        let topic = base("m.room.topic", json!({"topic": "t"}), true);
        assert_eq!(event_preview(&topic).map(|p| (p.text, p.kind)), Some(("Topic changed".to_owned(), Some("topic"))));
        let name = base("m.room.name", json!({"name": "n"}), true);
        assert_eq!(event_preview(&name).map(|p| (p.text, p.kind)), Some(("Room renamed".to_owned(), Some("room_name"))));
        // a live location share's start and its positions: words, never the place
        // (planted-bug: leave Beacon out, the list's line went blank)
        let mut start = json!({"type": "org.matrix.msc3672.beacon_info", "event_id": "$e", "sender": "@a:s", "origin_server_ts": 1,
            "state_key": "@a:s", "content": {"live": true, "timeout": 900000, "org.matrix.msc3488.ts": 1}});
        assert_eq!(event_preview(&event(start.take())).map(|p| (p.text, p.kind)), Some(("Live location".to_owned(), Some("live_location"))));
        let beacon = base("org.matrix.msc3672.beacon", json!({"m.relates_to": {"rel_type": "m.reference", "event_id": "$s"},
            "org.matrix.msc3488.location": {"uri": "geo:1.000000,2.000000"}, "org.matrix.msc3488.ts": 2}), false);
        assert_eq!(event_preview(&beacon).map(|p| (p.text, p.kind)), Some(("Live location".to_owned(), Some("live_location"))));
        let reaction = base("m.reaction", json!({"m.relates_to": {"rel_type": "m.annotation", "event_id": "$x", "key": "👍"}}), false);
        assert_eq!(event_preview(&reaction), None);
        // a redacted message has no text to show
        let redacted = event(json!({"type": "m.room.message", "content": {}, "event_id": "$e", "sender": "@a:s",
            "origin_server_ts": 1, "unsigned": {"redacted_because": {"type": "m.room.redaction", "content": {},
            "redacts": "$e", "event_id": "$r", "sender": "@a:s", "origin_server_ts": 2}}}));
        assert_eq!(event_preview(&redacted), None);
    }

    /// The timeline's membership lines, each change its own words.
    /// A member who left or was banned keeps the name they had in the
    /// history: their messages and the ban's row (0.9.4 F32). Planted-bug:
    /// name_from_history without the sender's name, or overwriting a name
    /// the item has.
    #[test]
    fn a_banned_member_keeps_their_name() {
        let known: HashMap<String, String> = [("@dave:x".to_owned(), "dave".to_owned())].into();
        let mut msg = json!({"sender": "@dave:x", "body": "hi"});
        name_from_history(&mut msg, None, &known);
        assert_eq!(msg["sender_name"], "dave");
        let mut named = json!({"sender": "@dave:x", "sender_name": "Dave now", "body": "hi"});
        name_from_history(&mut named, None, &known);
        assert_eq!(named["sender_name"], "Dave now");
        let mut ban = json!({"sender": "@mod:x", "sender_name": "Mod", "type": "membership", "body": "@dave:x was banned"});
        name_from_history(&mut ban, Some(("@dave:x", "%1 was banned")), &known);
        assert_eq!((ban["body"].as_str(), ban["sender_name"].as_str()), (Some("dave was banned"), Some("Mod")));
        // the app's words take the name from history too (round 3)
        let mut kinded = json!({"type": "membership", "body": "@dave:x left", "body_kind": "member_left", "body_args": ["@dave:x"]});
        name_from_history(&mut kinded, Some(("@dave:x", "%1 left")), &known);
        assert_eq!(kinded["body_args"], json!(["dave"]));
        let mut stranger = json!({"sender": "@eve:x", "body": "hi"});
        name_from_history(&mut stranger, Some(("@eve:x", "%1 left")), &known);
        assert!(stranger.get("sender_name").is_none() && stranger["body"] == "hi");
    }

    /// Planted-bug: swap "was removed" and "was banned".
    #[test]
    fn membership_texts() {
        use MembershipChange::*;
        let cases = [
            (Joined, "%1 joined"), (Left, "%1 left"), (Banned, "%1 was banned"), (Unbanned, "%1 was unbanned"),
            (Kicked, "%1 was removed"), (Invited, "%1 was invited"), (KickedAndBanned, "%1 was removed and banned"),
            (InvitationAccepted, "%1 accepted the invitation"), (InvitationRejected, "%1 declined the invitation"),
            (InvitationRevoked, "The invitation to %1 was withdrawn"), (Knocked, "%1 asked to join"),
            (KnockAccepted, "%1 was let in"), (KnockRetracted, "%1 withdrew the request to join"),
            (KnockDenied, "%1 was turned down"),
        ];
        for (change, text) in cases {
            assert_eq!(membership_text(Some(change)), text, "{change:?}");
        }
        // (the glob import shadows Option's None with the change "None")
        assert_eq!(membership_text(Option::None), "%1 changed their membership");
        assert_eq!(membership_text(Some(NotImplemented)), "%1 changed their membership");
    }

    /// Each membership change its own kind for the app's words (round 3
    /// of the author's V1), the room list's where the sentence is the same.
    /// Planted-bugs: two changes on one kind; removed and banned swapped.
    #[test]
    fn membership_kinds() {
        use MembershipChange::*;
        let all = [Joined, Left, Banned, Unbanned, Kicked, Invited, KickedAndBanned, InvitationAccepted,
                   InvitationRejected, InvitationRevoked, Knocked, KnockAccepted, KnockRetracted, KnockDenied];
        let kinds: std::collections::HashSet<&str> = all.iter().map(|c| membership_kind(Some(c.clone()))).collect();
        assert_eq!(kinds.len(), all.len());
        assert_eq!(membership_kind(Some(Kicked)), "member_removed");
        assert_eq!(membership_kind(Some(Banned)), "member_banned");
        assert_eq!(membership_kind(Some(Joined)), "member_joined");
        assert_eq!(membership_kind(Option::None), "member_changed");
        assert!(kinds.iter().all(|k| k.starts_with("member_")));
    }

    /// A state row's kind; another state event keeps its type as the
    /// argument. Planted-bug: the unknown type dropped.
    #[test]
    fn state_line_kinds() {
        assert_eq!(state_line("m.room.encryption").kind, Some("state_encryption"));
        assert_eq!(state_line("m.room.topic"), Preview::kind("Topic changed", "topic"));
        assert_eq!(state_line("m.room.pinned_events").kind, Some("state_pins"));
        let other = state_line("im.vector.modular.widgets");
        assert_eq!((other.text.as_str(), other.kind, other.args), ("im.vector.modular.widgets changed", Some("state_other"),
                   vec!["im.vector.modular.widgets".to_owned()]));
        // a profile change with its names
        let u = user_id!("@anna:x");
        let renamed = profile_change_line(u, Some((Some("Anna"), Some("Bo"))), false, Some("Bo"), false);
        assert_eq!((renamed.kind, renamed.args), (Some("member_renamed"), vec!["Anna".to_owned(), "Bo".to_owned()]));
        assert_eq!(profile_change_line(u, None, true, Some("Anna"), false).kind, Some("member_picture"));
    }

    /// A profile change says who by name (the one before a rename), with
    /// the id only when another member has the name, and what changed when
    /// it is one thing (the C2 check of 0.8.6-4 saw "@id changed their
    /// profile"). Planted-bug: name them by the user id, or by the new name
    /// on a rename ("Bo changed their name to Bo"), or drop the UC7 id.
    #[test]
    fn profile_change_lines() {
        let u = matrix_sdk::ruma::user_id!("@anna:x");
        assert_eq!(profile_change_text(u, Some((Some("Anna"), Some("Bo"))), false, Some("Bo"), false),
                   "Anna changed their name to Bo");
        assert_eq!(profile_change_text(u, Some((None, Some("Bo"))), false, Some("Bo"), false),
                   "@anna:x changed their name to Bo");
        assert_eq!(profile_change_text(u, None, true, Some("Anna"), false), "Anna changed their picture");
        assert_eq!(profile_change_text(u, None, true, Some("Anna"), true), "Anna (@anna:x) changed their picture");
        assert_eq!(profile_change_text(u, None, true, None, false), "@anna:x changed their picture");
        assert_eq!(profile_change_text(u, Some((Some("Anna"), Some("Bo"))), true, Some("Bo"), false),
                   "Anna changed their profile");
        assert_eq!(profile_change_text(u, Some((Some("Anna"), None)), false, None, false), "Anna changed their profile");
        assert_eq!(profile_change_text(u, None, false, Some("Anna"), false), "Anna changed their profile");
    }

    /// State rows in the room settings' words, never the event type for a
    /// type the app knows (Export chat wrote "* m.room.power_levels
    /// changed"). Planted-bug: drop a known type to the fallback.
    #[test]
    fn state_lines() {
        for (kind, text) in [
            ("m.room.power_levels", "Roles and permissions changed"), ("m.room.name", "Room renamed"),
            ("m.room.topic", "Topic changed"), ("m.room.avatar", "Picture changed"),
            ("m.room.join_rules", "Who can join changed"), ("m.room.history_visibility", "Who can read the history changed"),
            ("m.room.guest_access", "Guest access changed"), ("m.room.canonical_alias", "Addresses changed"),
            ("m.room.aliases", "Addresses changed"), ("m.room.server_acl", "Server access changed"),
            ("m.room.encryption", "Encryption turned on"), ("m.room.tombstone", "Room upgraded"),
            ("m.room.pinned_events", "Pinned messages changed"), ("m.room.create", "Room created"),
            ("m.space.child", "The space's rooms changed"),
        ] {
            assert_eq!(state_text(kind), text, "{kind}");
        }
        assert_eq!(state_text("im.vector.modular.widgets"), "im.vector.modular.widgets changed");
    }

    /// A reaction key carries who reacted, each once and in order, the
    /// count is theirs, "me" from the same list.
    /// Planted-bug: count the senders before the duplicates go.
    /// Planted-bug: "me" from the first sender only.
    #[test]
    fn reactions_carry_their_senders() {
        let v = reaction_json("👍", ["@a:x", "@me:x", "@a:x"].into_iter(), "@me:x");
        assert_eq!(v, json!({"key": "👍", "count": 2, "me": true, "senders": ["@a:x", "@me:x"]}));
        assert_eq!(reaction_json("🎉", ["@b:x"].into_iter(), "@me:x")["me"], json!(false));
    }

    /// A sender's name: the display name when the profile is there, else
    /// the localpart (never the whole id, never empty).
    /// Planted-bug: fall back to `user.to_string()`.
    /// Planted-bug: shown_name ignores `ambiguous` (a copied display name
    /// reads as the original in the room list and the notification).
    #[test]
    fn shared_names_get_the_id() {
        let user = matrix_sdk::ruma::user_id!("@anna:example.org");
        assert_eq!(shown_name("Anna", user, true), "Anna (@anna:example.org)");
        assert_eq!(shown_name("Anna", user, false), "Anna");
    }

    #[test]
    fn profile_names() {
        let user = user_id!("@anna:example.org");
        let named = Profile { display_name: Some("Anna K.".to_owned()), ..Default::default() };
        assert_eq!(profile_name(&TimelineDetails::Ready(named), user), "Anna K.");
        assert_eq!(profile_name(&TimelineDetails::Ready(Profile::default()), user), "anna");
        assert_eq!(profile_name(&TimelineDetails::Pending, user), "anna");
        assert_eq!(profile_name(&TimelineDetails::Unavailable, user), "anna");
    }

    /// Planted-bug: the sharer's name taken from the sender's profile, or
    /// a "shared by" on a message whose key came the usual way.
    #[test]
    fn shared_by_the_forwarder() {
        let bob = user_id!("@bob:example.org");
        let named = TimelineDetails::Ready(Profile { display_name: Some("Bob B.".to_owned()), ..Default::default() });
        assert_eq!(shared_by(Some(bob), Some(&named)), Some(("@bob:example.org".to_owned(), "Bob B.".to_owned())));
        assert_eq!(shared_by(Some(bob), Some(&TimelineDetails::Pending)), Some(("@bob:example.org".to_owned(), "bob".to_owned())));
        assert_eq!(shared_by(Some(bob), None), Some(("@bob:example.org".to_owned(), "bob".to_owned())));
        assert_eq!(shared_by(None, Some(&named)), None);
    }
}

/// A server's (or its proxy's) "too large" for an upload or an event.
pub(crate) fn send_error_too_large(error: &str) -> bool {
    error.contains("[413")
        || error.contains("M_TOO_LARGE")
        || error.contains("Request Entity Too Large")
        || error.contains("Payload Too Large")
}

/// A send the server itself answered with an error (any status, after
/// the SDK's own retries), not one that got no answer: a network error
/// keeps its retries, an answer is not taken back by trying again soon.
pub(crate) fn send_error_answered(error: &matrix_sdk::Error) -> bool {
    matches!(error, matrix_sdk::Error::Http(http) if matches!(http.as_ref(), matrix_sdk::HttpError::Api(_)))
}

/// A send that failed at the encryption step: the request that got no
/// answer (a timeout, a dropped connection) was one of the key requests
/// before the event goes out, never the event or an upload itself. The SDK
/// keeps the URL only on such network errors; a server's own answer (a 502
/// to keys/claim) carries none and is not counted.
pub(crate) fn send_error_encryption(error: &matrix_sdk::Error) -> bool {
    match error {
        matrix_sdk::Error::Http(http) => match http.as_ref() {
            matrix_sdk::HttpError::Reqwest(e) => e.url().is_some_and(|u| encryption_path(u.path())),
            _ => false,
        },
        _ => false,
    }
}

/// The log line for an event the SDK could not parse: its type and serde's
/// error, whose quoted values are left out (they can be message text; the
/// field names serde gives in backticks stay). No IDs, no sender.
pub(crate) fn unparsed_line(event_type: &str, error: &str) -> String {
    let mut out = String::new();
    let mut quoted = false;
    for c in error.chars() {
        if c == '"' {
            if !quoted {
                out.push_str("\"…\"");
            }
            quoted = !quoted;
        } else if !quoted {
            out.push(c);
        }
    }
    format!("message not parsed: {event_type}: {out}")
}

/// Logs each distinct unparsed line once per run (a room full of the same
/// broken events, serialized again with every timeline pass, is one line);
/// at most UNPARSED_LINES_KEPT distinct ones, then no more.
fn log_unparsed(event_type: &str, error: &str) {
    static SEEN: std::sync::OnceLock<std::sync::Mutex<std::collections::HashSet<String>>> = std::sync::OnceLock::new();
    let line = unparsed_line(event_type, error);
    let Ok(mut seen) = SEEN.get_or_init(Default::default).lock() else { return };
    if seen.len() < crate::consts::UNPARSED_LINES_KEPT && seen.insert(line.clone()) {
        tracing::info!("{line}");
    }
}

/// A message whose encrypted file (or its thumbnail's) came without the
/// `hashes` its spec requires (Beeper's bridges, 12-29): ruma refuses the
/// whole event then, and the timeline has only "failed to parse". Read
/// again with empty hashes; its media then cannot be checked, so the SDK
/// will not decrypt it either (timeline.rs `fetch_unhashed`). None for an
/// event that is no m.room.message, that had its hashes (it failed for
/// another reason), or that does not read even so.
pub(crate) fn lenient_message(event: &Value) -> Option<MessageType> {
    if event.get("type").and_then(Value::as_str) != Some("m.room.message") {
        return None;
    }
    let mut content = event.get("content")?.clone();
    let mut filled = false;
    let mut fill = |file: Option<&mut Value>| {
        if let Some(Value::Object(f)) = file {
            if !f.contains_key("hashes") {
                f.insert("hashes".to_owned(), json!({}));
                filled = true;
            }
        }
    };
    fill(content.get_mut("file"));
    fill(content.get_mut("info").and_then(|i| i.get_mut("thumbnail_file")));
    if !filled {
        return None;
    }
    serde_json::from_value::<matrix_sdk::ruma::events::room::message::RoomMessageEventContent>(content)
        .ok()
        .map(|c| c.msgtype)
}

/// Why a message was not decrypted, where the sender's device was the
/// reason (restricted mode's trust requirement, consts.rs; relaxed mode
/// never refuses one): "unsigned_device", its owner did not verify it;
/// "unknown_device", the device cannot be found securely (deleted, not
/// fetched yet); "identity_changed", the sender's verified identity
/// changed. None for any other cause (missing keys and the like), which
/// stays the plain "can't decrypt" line.
pub(crate) fn utd_cause(m: &matrix_sdk_ui::timeline::EncryptedMessage) -> Option<&'static str> {
    match m {
        matrix_sdk_ui::timeline::EncryptedMessage::MegolmV1AesSha2 { cause, .. } => utd_cause_name(*cause),
        _ => None,
    }
}

pub(crate) fn utd_cause_name(cause: matrix_sdk_base::crypto::types::events::UtdCause) -> Option<&'static str> {
    use matrix_sdk_base::crypto::types::events::UtdCause;
    match cause {
        UtdCause::UnsignedDevice => Some("unsigned_device"),
        UtdCause::UnknownDevice => Some("unknown_device"),
        UtdCause::VerificationViolation => Some("identity_changed"),
        _ => None,
    }
}

/// A send the room-key strategy refused (ErrorOnVerifiedUserProblem,
/// session.rs), with the people it is about: "identity", a person we
/// verified has a new identity (Element X's "verified user changed
/// identity"); "unsigned_device", a person we verified has a device they
/// did not verify themselves, with those devices ({user_id, device_id}
/// each: blocking them lets the message go, the strategy withholds the
/// keys from a blocked device). The error as the send queue keeps it, or
/// as the encryption step raised it.
pub(crate) fn send_problem(error: &matrix_sdk::Error) -> Option<(&'static str, Vec<String>, Vec<Value>)> {
    match matrix_sdk::QueueWedgeError::from(error) {
        matrix_sdk::QueueWedgeError::IdentityViolations { users } => {
            Some(("identity", users.iter().map(|u| u.to_string()).collect(), Vec::new()))
        }
        matrix_sdk::QueueWedgeError::InsecureDevices { user_device_map } => {
            let devices = user_device_map
                .iter()
                .flat_map(|(u, ds)| ds.iter().map(move |d| json!({"user_id": u.as_str(), "device_id": d.as_str()})))
                .collect();
            Some(("unsigned_device", user_device_map.keys().map(|u| u.to_string()).collect(), devices))
        }
        // restricted mode (IdentityBasedStrategy): this device is not
        // verified, or the account has no cross-signing; nothing encrypted
        // goes out until it is ("Verify this phone")
        matrix_sdk::QueueWedgeError::CrossVerificationRequired => Some(("unverified_phone", Vec::new(), Vec::new())),
        _ => None,
    }
}

/// keys/claim and keys/query (the other side's devices and one-time keys,
/// asked over federation) and sendToDevice (the room key share).
fn encryption_path(path: &str) -> bool {
    path.ends_with("/keys/claim") || path.ends_with("/keys/query") || path.contains("/sendToDevice/")
}

#[cfg(test)]
mod send_error_tests {
    use super::{encryption_path, send_error_encryption, send_error_too_large, send_problem};

    /// A send the strategy refused says why and names who, as the queue
    /// keeps it and as the encryption step raised it; any other error is
    /// none of it.
    /// Planted-bug: the two kinds swapped, or only the queue's form.
    #[test]
    fn a_refused_send_says_why_and_who() {
        use matrix_sdk::ruma::{OwnedDeviceId, OwnedUserId};
        use matrix_sdk_base::crypto::{OlmError, SessionRecipientCollectionError};
        use std::collections::BTreeMap;
        let bob = OwnedUserId::try_from("@bob:x").unwrap();
        let kept = matrix_sdk::Error::SendQueueWedgeError(Box::new(matrix_sdk::QueueWedgeError::IdentityViolations { users: vec![bob.clone()] }));
        assert_eq!(send_problem(&kept), Some(("identity", vec!["@bob:x".to_owned()], vec![])));
        let raised = matrix_sdk::Error::OlmError(Box::new(OlmError::SessionRecipientCollectionError(
            SessionRecipientCollectionError::VerifiedUserChangedIdentity(vec![bob.clone()]),
        )));
        assert_eq!(send_problem(&raised), Some(("identity", vec!["@bob:x".to_owned()], vec![])));
        // each unsigned device by its person and id, for the message's Block
        // (planted bug: only the people, or one device per person)
        let carol = OwnedUserId::try_from("@carol:x").unwrap();
        let devices = BTreeMap::from([
            (bob.clone(), vec![OwnedDeviceId::from("DEV"), OwnedDeviceId::from("DEV2")]),
            (carol.clone(), vec![OwnedDeviceId::from("PHONE")]),
        ]);
        let want = vec![
            serde_json::json!({"user_id": "@bob:x", "device_id": "DEV"}),
            serde_json::json!({"user_id": "@bob:x", "device_id": "DEV2"}),
            serde_json::json!({"user_id": "@carol:x", "device_id": "PHONE"}),
        ];
        let people = vec!["@bob:x".to_owned(), "@carol:x".to_owned()];
        let insecure = matrix_sdk::Error::OlmError(Box::new(OlmError::SessionRecipientCollectionError(
            SessionRecipientCollectionError::VerifiedUserHasUnsignedDevice(devices.clone()),
        )));
        assert_eq!(send_problem(&insecure), Some(("unsigned_device", people.clone(), want.clone())));
        let queued = matrix_sdk::Error::SendQueueWedgeError(Box::new(matrix_sdk::QueueWedgeError::InsecureDevices { user_device_map: devices }));
        assert_eq!(send_problem(&queued), Some(("unsigned_device", people, want)));
        assert_eq!(send_problem(&matrix_sdk::Error::NoOlmMachine), None);
    }

    /// Restricted mode's refusal while this phone is unverified, or the
    /// account has no cross-signing: "unverified_phone", as the queue keeps
    /// it and as the encryption step raised it (both SDK errors).
    /// Planted-bug: only the queue's form, or SendingFromUnverifiedDevice
    /// left out (a generic failure without "Verify this phone").
    #[test]
    fn an_unverified_phone_is_its_own_reason() {
        use matrix_sdk_base::crypto::{OlmError, SessionRecipientCollectionError};
        let none = Some(("unverified_phone", Vec::<String>::new(), Vec::<serde_json::Value>::new()));
        let kept = matrix_sdk::Error::SendQueueWedgeError(Box::new(matrix_sdk::QueueWedgeError::CrossVerificationRequired));
        assert_eq!(send_problem(&kept), none);
        for raised in [SessionRecipientCollectionError::SendingFromUnverifiedDevice, SessionRecipientCollectionError::CrossSigningNotSetup] {
            let e = matrix_sdk::Error::OlmError(Box::new(OlmError::SessionRecipientCollectionError(raised)));
            assert_eq!(send_problem(&e), none);
        }
    }

    /// The unparsed line names the type and serde's field, never a quoted
    /// value (message text). Planted-bug: the error taken as it is.
    #[test]
    fn an_unparsed_line_keeps_the_field_and_drops_values() {
        use super::unparsed_line;
        assert_eq!(unparsed_line("m.room.message", "missing field `hashes` at line 1 column 300"),
                   "message not parsed: m.room.message: missing field `hashes` at line 1 column 300");
        let l = unparsed_line("m.room.message", "invalid type: string \"secret words\", expected u64");
        assert!(!l.contains("secret"), "{l}");
        assert!(l.contains("expected u64"), "{l}");
    }

    /// A file without its checksum reads as its kind, with empty hashes;
    /// one that had them, another event type or a broken one stay None.
    /// Planted-bug: the thumbnail's file not filled (a picture with a
    /// thumbnail still lost), or a message that failed otherwise taken.
    #[test]
    fn a_file_without_its_checksum_reads_as_its_kind() {
        use super::lenient_message;
        use matrix_sdk::ruma::events::room::message::MessageType;
        let file = serde_json::json!({"url": "mxc://x/y", "v": "v2",
            "key": {"kty": "oct", "alg": "A256CTR", "ext": true, "key_ops": ["encrypt", "decrypt"], "k": "qcHVMSgYg-71CauWBezXI5qkaRb0LuIy-Wx5kIaHMIA"},
            "iv": "X85+XgHN+HEAAAAAAAAAAA"});
        let image = serde_json::json!({"type": "m.room.message", "content": {"msgtype": "m.image", "body": "photo.jpg", "file": file.clone(),
            "info": {"mimetype": "image/jpeg", "thumbnail_file": file.clone()}}});
        assert!(matches!(lenient_message(&image), Some(MessageType::Image(_))));
        let doc = serde_json::json!({"type": "m.room.message", "content": {"msgtype": "m.file", "body": "a.pdf", "file": file.clone()}});
        assert!(matches!(lenient_message(&doc), Some(MessageType::File(_))));
        let mut hashed = file.clone();
        hashed["hashes"] = serde_json::json!({"sha256": "abc"});
        let had = serde_json::json!({"type": "m.room.message", "content": {"msgtype": "m.file", "body": "a.pdf", "file": hashed}});
        assert!(lenient_message(&had).is_none());
        let other = serde_json::json!({"type": "m.sticker", "content": {"body": "s", "file": file.clone()}});
        assert!(lenient_message(&other).is_none());
        let broken = serde_json::json!({"type": "m.room.message", "content": {"msgtype": "m.image", "file": file}});
        assert!(lenient_message(&broken).is_none());
    }

    /// A message the trust requirement refused says why; every other
    /// cause is the plain line.
    /// Planted-bug: UnknownDevice left out, or SentBeforeWeJoined named.
    #[test]
    fn a_refused_senders_message_names_its_cause() {
        use super::utd_cause_name;
        use matrix_sdk_base::crypto::types::events::UtdCause;
        assert_eq!(utd_cause_name(UtdCause::UnsignedDevice), Some("unsigned_device"));
        assert_eq!(utd_cause_name(UtdCause::UnknownDevice), Some("unknown_device"));
        assert_eq!(utd_cause_name(UtdCause::VerificationViolation), Some("identity_changed"));
        for other in [UtdCause::Unknown, UtdCause::SentBeforeWeJoined, UtdCause::WithheldBySender,
                      UtdCause::WithheldForUnverifiedOrInsecureDevice, UtdCause::HistoricalMessageAndBackupIsDisabled] {
            assert_eq!(utd_cause_name(other), None, "{other:?}");
        }
    }

    #[test]
    fn a_413_is_too_large_and_a_timeout_is_not() {
        assert!(send_error_too_large("the server returned an error: [413] <non-json bytes>"));
        assert!(send_error_too_large("[400 / M_TOO_LARGE] too big"));
        assert!(!send_error_too_large("error sending request: operation timed out"));
    }

    #[test]
    fn only_the_key_requests_are_the_encryption_step() {
        assert!(encryption_path("/_matrix/client/v3/keys/claim"));
        assert!(encryption_path("/_matrix/client/r0/keys/query"));
        assert!(encryption_path("/_matrix/client/v3/sendToDevice/m.room.encrypted/abc"));
        assert!(!encryption_path("/_matrix/client/v3/keys/upload"));
        assert!(!encryption_path("/_matrix/client/v3/rooms/!r:x/send/m.room.message/t1"));
        assert!(!encryption_path("/_matrix/media/v3/upload"));
        assert!(!encryption_path("/_matrix/client/v1/media/upload"));
        assert!(!encryption_path("/_matrix/client/v3/rooms/!r:x/members"));
    }

    /// The SDK's error as the send queue reports it: a key claim to a port
    /// nothing answers on is the encryption step, a message send is not.
    #[tokio::test]
    async fn a_dead_key_claim_is_the_encryption_step() {
        async fn failed(path: &str) -> matrix_sdk::Error {
            let e = matrix_sdk::reqwest::Client::new()
                .post(format!("http://127.0.0.1:9{path}"))
                .send()
                .await
                .expect_err("nothing listens on port 9");
            matrix_sdk::Error::Http(Box::new(matrix_sdk::HttpError::Reqwest(e)))
        }
        assert!(send_error_encryption(&failed("/_matrix/client/v3/keys/claim").await));
        assert!(send_error_encryption(&failed("/_matrix/client/v3/sendToDevice/m.room.encrypted/t2").await));
        assert!(!send_error_encryption(&failed("/_matrix/client/v3/rooms/!r:x/send/m.room.message/t1").await));
        assert!(!send_error_encryption(&matrix_sdk::Error::ConcurrentRequestFailed));
    }
}

#[cfg(test)]
mod timeline_diff_tests {
    use super::*;

    /// A stand-in for the SDK's items: its JSON is the string, and "@" in
    /// it means it shows reader names (made with the current `names`).
    type Item = Arc<String>;

    fn item(s: &str) -> Item {
        Arc::new(s.to_owned())
    }

    struct Run {
        diff: TimelineDiff<String>,
        made: usize,
        names: String,
        own_read: String,
    }

    impl Run {
        fn new() -> Self {
            Run { diff: TimelineDiff::new(7), made: 0, names: "anna".into(), own_read: String::new() }
        }

        fn pass(&mut self, items: &[(&str, &Item)]) -> Option<Value> {
            let list: Vec<(String, Item)> = items.iter().map(|(id, i)| (id.to_string(), (*i).clone())).collect();
            let (made, names, own_read) = (&mut self.made, &self.names, &self.own_read);
            self.diff.pass(
                &list,
                |s| {
                    *made += 1;
                    let uses = s.contains('@');
                    let body = if uses { s.replace('@', names) } else { s.clone() };
                    (json!({ "body": body }), uses)
                },
                |s, _| Extras { own_read: *s == *own_read, ..Default::default() },
            )
        }
    }

    fn changed(v: &Value) -> Vec<String> {
        let mut ids: Vec<String> = v["items"].as_object().unwrap().keys().cloned().collect();
        ids.sort();
        ids
    }

    /// The first pass sends everything, marked full; the same items again
    /// send nothing and are not made again.
    /// Planted-bug: compare by value instead of `Arc::ptr_eq` (every pass
    /// makes all items again: `made` grows).
    #[test]
    fn the_first_pass_is_full_and_an_unchanged_one_is_none() {
        let mut r = Run::new();
        let (a, b) = (item("a"), item("b"));
        let first = r.pass(&[("1", &a), ("2", &b)]).unwrap();
        assert_eq!(first["full"], json!(true));
        assert_eq!(first["stream"], json!(7));
        assert_eq!(first["seq"], json!(1));
        assert_eq!(first["order"], json!(["1", "2"]));
        assert_eq!(first["items"]["2"], json!({"body": "b"}));
        assert_eq!(r.made, 2);
        assert_eq!(r.pass(&[("1", &a), ("2", &b)]), None);
        assert_eq!(r.made, 2);
    }

    /// Host timing of one pass at 100 to 900 items with nothing changed
    /// and with one new item (perf: timeline_pass json_us; m2.T5). Not a
    /// check: run by hand with --ignored --nocapture.
    #[test]
    #[ignore]
    fn timeline_pass_timing() {
        for n in [100usize, 500, 900] {
            let items: Vec<(String, Item)> = (0..n)
                .map(|i| (format!("$event{i:06}:example.org"), item(&format!("message {i} {}", "x".repeat(300)))))
                .collect();
            let mut diff = TimelineDiff::<String>::new(1);
            let make = |s: &String| (json!({ "body": s, "sender": "@a:example.org", "ts": 1 }), false);
            diff.pass(&items, make, |_, _| Extras::default());
            let t = std::time::Instant::now();
            for _ in 0..20 {
                assert!(diff.pass(&items, make, |_, _| Extras::default()).is_none());
            }
            let same = t.elapsed() / 20;
            let mut grown = items.clone();
            grown.push(("$new:example.org".into(), item("new")));
            let t = std::time::Instant::now();
            diff.pass(&grown, make, |_, _| Extras::default());
            println!("items={n} unchanged_us={} one_new_us={} made={}", same.as_micros(), t.elapsed().as_micros(), diff.made());
        }
    }

    /// A replaced item goes out alone, with the whole order; an item the
    /// SDK replaced with the same JSON does not go out.
    /// Planted-bug: send every item on a change (`changed` has both).
    #[test]
    fn only_changed_items_go_out() {
        let mut r = Run::new();
        let (a, b) = (item("a"), item("b"));
        r.pass(&[("1", &a), ("2", &b)]);
        let b2 = item("b edited");
        let next = r.pass(&[("1", &a), ("2", &b2)]).unwrap();
        assert_eq!(next["full"], json!(false));
        assert_eq!(next["seq"], json!(2));
        assert_eq!(next["order"], json!(["1", "2"]));
        assert_eq!(changed(&next), ["2"]);
        assert_eq!(next["items"]["2"], json!({"body": "b edited"}));
        let same = item("b edited");
        assert_eq!(r.pass(&[("1", &a), ("2", &same)]), None);
    }

    /// New items, a page of older ones, and removals: the order says it,
    /// the items carry only the new ones.
    /// Planted-bug: return None when no item changed (a removal never
    /// reaches the UI).
    #[test]
    fn order_changes_go_out_without_items() {
        let mut r = Run::new();
        let (a, b, c, old) = (item("a"), item("b"), item("c"), item("old"));
        r.pass(&[("1", &a), ("2", &b)]);
        let grown = r.pass(&[("0", &old), ("1", &a), ("2", &b), ("3", &c)]).unwrap();
        assert_eq!(grown["order"], json!(["0", "1", "2", "3"]));
        assert_eq!(changed(&grown), ["0", "3"]);
        let removed = r.pass(&[("0", &old), ("2", &b), ("3", &c)]).unwrap();
        assert_eq!(removed["order"], json!(["0", "2", "3"]));
        assert!(changed(&removed).is_empty());
        // a removed id coming back is new again
        let back = r.pass(&[("0", &old), ("1", &a), ("2", &b), ("3", &c)]).unwrap();
        assert_eq!(changed(&back), ["1"]);
    }

    /// Our read receipt moving changes the two rows it moves between, not
    /// their JSON.
    /// Planted-bug: compare only the base JSON (the move is never sent).
    #[test]
    fn extras_alone_change_a_row() {
        let mut r = Run::new();
        let (a, b) = (item("a"), item("b"));
        r.own_read = "a".into();
        assert_eq!(r.pass(&[("1", &a), ("2", &b)]).unwrap()["items"]["1"], json!({"body": "a", "own_read": true}));
        r.own_read = "b".into();
        let moved = r.pass(&[("1", &a), ("2", &b)]).unwrap();
        assert_eq!(changed(&moved), ["1", "2"]);
        assert_eq!(moved["items"]["1"], json!({"body": "a"}));
        assert_eq!(moved["items"]["2"], json!({"body": "b", "own_read": true}));
        assert_eq!(r.made, 2);
    }

    /// Names learned after the first pass: the items showing readers are
    /// made again, the others not.
    /// Planted-bug: drop the `names_ver` check (the localparts stay).
    #[test]
    fn learned_names_remake_reader_rows_only() {
        let mut r = Run::new();
        let (a, b) = (item("read by @"), item("b"));
        r.pass(&[("1", &a), ("2", &b)]);
        assert_eq!(r.made, 2);
        r.names = "Anna K.".into();
        r.diff.names_changed();
        let named = r.pass(&[("1", &a), ("2", &b)]).unwrap();
        assert_eq!(changed(&named), ["1"]);
        assert_eq!(named["items"]["1"], json!({"body": "read by Anna K."}));
        assert_eq!(r.made, 3);
        assert_eq!(r.pass(&[("1", &a), ("2", &b)]), None);
    }

    /// A resync sends every item again, full, without making them anew.
    /// Planted-bug: forget to clear `full` after a pass (every pass full).
    #[test]
    fn a_resync_sends_everything_once() {
        let mut r = Run::new();
        let (a, b) = (item("a"), item("b"));
        r.pass(&[("1", &a), ("2", &b)]);
        r.diff.resync();
        let again = r.pass(&[("1", &a), ("2", &b)]).unwrap();
        assert_eq!(again["full"], json!(true));
        assert_eq!(changed(&again), ["1", "2"]);
        assert_eq!(r.made, 2);
        assert_eq!(r.pass(&[("1", &a), ("2", &b)]), None);
    }

    /// The extras land where the UI reads them.
    #[test]
    fn extras_are_put_on() {
        let base = json!({"body": "x", "thread": {"count": 2}, "reply_to": {"event_id": "$o", "pending": true}});
        let x = Extras { own_read: true, thread_unread: Some(true), reactions: Some(json!([{"key": "👋"}])),
                         reply: Some(json!({"event_id": "$o", "body": "hi"})) };
        assert_eq!(x.put_on(&base), json!({"body": "x", "own_read": true, "thread": {"count": 2, "unread": true},
                                            "reactions": [{"key": "👋"}], "reply_to": {"event_id": "$o", "body": "hi"}}));
        // no thread: no unread mark of its own
        let plain = Extras { thread_unread: Some(false), ..Default::default() }.put_on(&json!({"body": "x"}));
        assert_eq!(plain, json!({"body": "x"}));
    }
}

#[cfg(test)]
mod poll_kind_tests {
    use super::{poll_disclosed, PollKind};

    /// The UI hides the votes of an open poll that is not disclosed (0.8.6).
    /// Planted-bug: test for "not undisclosed" instead (a kind ruma does
    /// not know would show the votes of a secret poll).
    #[test]
    fn only_a_disclosed_poll_shows_its_votes_while_open() {
        assert!(poll_disclosed(&PollKind::Disclosed));
        assert!(!poll_disclosed(&PollKind::Undisclosed));
        assert!(!poll_disclosed(&PollKind::from("org.example.secret")));
    }
}
