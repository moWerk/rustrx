// SPDX-License-Identifier: GPL-3.0-or-later
//! The commands the UI sends, one JSON object each with a "cmd" field.
//! This enum is the contract (docs/PROTOCOL.md is written from it): a
//! command that does not match fails before anything runs, with serde's
//! message ("missing field `body`") in the error event.
//!
//! Fields that may be absent or null are `Option`; the UI sends JavaScript
//! `undefined` as null. Unknown extra fields are ignored.

use serde::Deserialize;

#[derive(Debug, Deserialize)]
#[serde(tag = "cmd", rename_all = "snake_case")]
pub(crate) enum Command {
    // --- session ---
    /// What the server offers for login; answered by "server_info".
    ProbeServer { user: Option<String>, homeserver: Option<String> },
    LoginPassword { user: String, password: String, homeserver: Option<String> },
    /// In the browser through the server's single sign-on: open_url, then
    /// logged_in or login_error. `done_page`: the text the browser shows
    /// once it came back (the UI's translation; absent, the English one).
    LoginSso { user: Option<String>, homeserver: Option<String>, idp: Option<String>, done_page: Option<String> },
    /// Through the server's account service (OAuth 2.0, MAS) in the
    /// browser: open_url, then logged_in or login_error. `signup` offers to
    /// make an account first; `done_page` as for login_sso.
    LoginOauth { user: Option<String>, homeserver: Option<String>, signup: Option<bool>, done_page: Option<String> },
    /// With a QR code another, logged-in device scans: "qr_login" progress,
    /// then logged_in or login_error.
    LoginQr { user: Option<String>, homeserver: Option<String> },
    /// The two digits the other device shows during a QR login or while
    /// letting a device in.
    QrCheckCode { code: u8 },
    /// A QR code the camera read (base64 of its bytes): logged out, a
    /// logged-in device's code to log in with ("qr_login" progress); logged
    /// in, a new device's code to let in ("qr_grant").
    QrScanned { data: String },
    /// Letting a new device in by the code this one shows: "qr_grant"
    /// progress (qr, scanned, consent, syncing, done, error).
    GrantQr,
    /// A browser or QR login still waiting ends ("login_error").
    LoginCancel,
    /// A new account on a server that takes sign-ups from apps (the
    /// classic /register with its interactive auth; register.rs):
    /// "register_step" for each step the server asks for, "logged_in" once
    /// the account is made. Servers with an account service sign up in the
    /// browser instead (login_oauth with signup).
    RegisterStart { homeserver: String, username: String, password: String },
    /// The step "register_step" asked for: `token` for a registration
    /// token, `accept` for the server's terms, neither after its page in
    /// the browser (a captcha) or for a step without input.
    RegisterContinue { token: Option<String>, accept: Option<bool> },
    /// A registration under way is given up.
    RegisterCancel,
    /// A forgotten password: on a server with an account service its own
    /// page ("password_reset" with `url`), else the server's mail with a
    /// link (`email` needed; "password_reset" says each step).
    PasswordResetStart { user: Option<String>, homeserver: Option<String>, email: Option<String> },
    /// The new password, once the mail's link was opened: "password_reset"
    /// with step "done" (other devices logged out unless `logout_devices`
    /// is false).
    PasswordReset { password: String, logout_devices: Option<bool> },
    /// Opens the saved session again after a start that could not (the
    /// store's key came later, from Secrets' prompt): "ready" as at start.
    /// Ignored while logged in.
    Restore,
    /// The classic /sync instead of sliding sync for this account, or back
    /// to the server's choice; the session restarts ("logged_in", "rooms").
    SetClassicSync { classic: bool },
    /// Restricted mode (MSC4153) on or off for the whole app; a logged-in
    /// session restarts with it ("logged_in", "rooms"), then
    /// "restricted_mode". On is refused while this account's store is not
    /// encrypted.
    SetRestrictedMode { on: bool },
    /// The app is in the background and push brings the messages: the
    /// sync service stops, unless a call, a live location share or a
    /// message being sent needs it. Answered by "sync_paused" (paused, or
    /// why not). Sliding sync only.
    SyncPause,
    /// The sync service again after "sync_pause" (the app in front, a push,
    /// the safety check); answered by "sync_paused" with paused false.
    SyncResume,
    Logout,

    // --- the open room ---
    /// `hide_changes`: joins, leaves, invitations, profile changes and the
    /// room's name, picture and topic stay out of the timeline (kicks and
    /// bans stay in; `hidden_kind` in timeline.rs). Absent: all shown.
    /// `at_event`: the room's history around that event instead of its
    /// newest messages (a jump to a date): no receipts are tracked, newer
    /// messages come by paginate_forward, and a send or a new open_room
    /// without it is the live room again.
    /// `hide`: some of them only, by kind: "joins", "invites", "knocks",
    /// "profiles", "room" (`hidden_mask`); `hide_changes` true is all.
    OpenRoom { room_id: String, hide_changes: Option<bool>, hide: Option<Vec<String>>, at_event: Option<String> },
    CloseRoom,
    /// Older history; answered by "paginated".
    PaginateBack { room_id: String, count: Option<u16> },
    /// Newer history of a room opened `at_event`; answered by
    /// "paginated_forward" (`at_end`: the newest message is in).
    PaginateForward { room_id: String, count: Option<u16> },
    /// The first event at or after `ts` (ms since the epoch) in the room,
    /// as the server finds it (/timestamp_to_event, MSC3030); answered by
    /// "event_at_time".
    EventAtTime {
        room_id: String,
        #[serde(deserialize_with = "whole_number")]
        ts: u64,
    },
    /// Search in the room back to a date: the open room paged back until a
    /// message older than `until` (ms, the chosen day's local start) is
    /// loaded, or the room's start (search_back.rs); "search_back" after
    /// each page and at the end. `ask` names the run: a newer one or
    /// SearchBackStop ends it.
    SearchBack {
        room_id: String,
        #[serde(deserialize_with = "whole_number")]
        until: u64,
        #[serde(deserialize_with = "whole_number")]
        ask: u64,
    },
    /// Ends the run `ask` before its next page (the search page left).
    SearchBackStop {
        #[serde(deserialize_with = "whole_number")]
        ask: u64,
    },
    /// The UI lost track of the open room's timeline (or of the open
    /// thread's, with `thread_root`): the next `timeline` (`thread_timeline`)
    /// carries every item, `full`.
    TimelineResync { room_id: String, thread_root: Option<String> },
    /// `emotes`: the custom emoji the text uses, shortcode (without the
    /// colons) to mxc address; the formatted body gets their pictures.
    SendText {
        room_id: String,
        body: String,
        reply_to: Option<String>,
        markdown: Option<bool>,
        emotes: Option<std::collections::HashMap<String, String>>,
        /// into this thread (its root event)
        thread_root: Option<String>,
        /// an emote, as /me sends it ("* name does this")
        emote: Option<bool>,
        /// people picked while typing: their names in the body become
        /// pills, and the message mentions them (m.mentions)
        mentions: Option<Vec<MentionArg>>,
        /// rooms picked while typing (#): their names in the body become
        /// links to them; nobody is mentioned by it
        rooms: Option<Vec<RoomPillArg>>,
        /// a chat effect's msgtype (/confetti and the like, Element's
        /// custom ones, timeline::EFFECT_MSGTYPES): the body goes plain,
        /// as Element sends it; any other is refused
        effect: Option<String>,
        /// a notice (m.notice, /notice: a bot's kind of message), with
        /// the text's markdown, pills and reply as any message's
        notice: Option<bool>,
    },
    /// A reply typed into a notification: sent at once (not through the
    /// open timeline), then "reply_sent", or "reply_failed" once the server
    /// refused it or did not take it in time. A failed one is not sent
    /// later; its text is kept as the room's draft (0.8 audit).
    NotificationReply { room_id: String, body: String },
    /// A sticker from an image pack.
    SendSticker { room_id: String, mxc: String, body: String, info: Option<serde_json::Value>, thread_root: Option<String> },
    /// Where one is (m.location, m.self): the position in degrees, its
    /// accuracy in metres, and the text for clients without maps
    SendLocation { room_id: String, latitude: f64, longitude: f64, accuracy: Option<f64>, body: String, thread_root: Option<String> },
    /// Live location (MSC3489): a share of where one is for `duration_ms`
    /// (1 minute to 8 hours); answered by "live_location"
    LiveLocationStart { room_id: String, duration_ms: u64 },
    /// One position of the running share; never an "error", always
    /// "live_location" (sent, or the share is over)
    /// (`fixed_at`: when the fix was made, ms since the epoch: the beacon's time)
    LiveLocationBeacon { room_id: String, latitude: f64, longitude: f64, accuracy: Option<f64>, fixed_at: Option<u64> },
    /// Ends our share in the room; "live_location" live false
    LiveLocationStop { room_id: String },
    /// A thread's timeline beside the room's; answered by "thread_timeline".
    OpenThread { room_id: String, thread_root: String },
    CloseThread,
    /// The text being written in a room, kept encrypted; "" removes it.
    /// The room's draft comes with open_room as "draft"; a thread's
    /// (thread_root) with open_thread.
    SaveDraft { room_id: String, text: String, thread_root: Option<String> },
    /// A message the server did not take (its txn_id), sent again as it was.
    RetrySend { room_id: String, txn_id: String },
    /// The room's threads, live; answered by "thread_list".
    ThreadList { room_id: String },
    CloseThreadList,
    /// The open thread read to its end; `private`: a private receipt, as
    /// mark_read has it ("Send read receipts" off)
    MarkThreadRead { private: Option<bool> },
    /// The room's pictures, videos and files (the page "Media and files"),
    /// live; answered by "room_media", the first page of older ones asked
    /// at once.
    OpenMedia { room_id: String },
    /// The next page of older ones (bounded); a new "room_media" follows.
    MediaMore { room_id: String },
    CloseMedia,
    /// The room's polls (the page "Polls"), live; answered by "room_polls",
    /// the first page of older ones asked at once.
    OpenPolls { room_id: String },
    /// The next page of older polls (bounded); a new "room_polls" follows.
    PollsMore { room_id: String },
    ClosePolls,
    /// The homeserver pushes this endpoint through this gateway (UnifiedPush);
    /// `old`, a previous endpoint, is removed. Answered by "pusher_set".
    PushSet { endpoint: String, gateway: String, old: Option<String>, lang: Option<String> },
    PushRemove { endpoint: String },
    /// Whether the homeserver still has our pusher: "pusher_checked".
    PushCheck { endpoint: String },
    /// A pushed message (room and event id): fetched and shown. Answered by
    /// "push_notification" (or nothing, when the account's rules keep it quiet);
    /// in a push-woken process a classic call's event also by "voip".
    PushHandle { room_id: String, event_id: String },
    /// A file; pictures carry their size and a thumbnail from the UI, voice
    /// messages their duration.
    SendFile {
        room_id: String,
        path: String,
        /// what the file is, from its content (the name may have no or a
        /// wrong extension); else guessed from the name
        mime: Option<String>,
        caption: Option<String>,
        w: Option<u64>,
        h: Option<u64>,
        thumb_path: Option<String>,
        thumb_w: Option<u64>,
        thumb_h: Option<u64>,
        /// a picture's or video's blurhash (MSC2448), made from the
        /// thumbnail; one that is no valid hash is left out
        blurhash: Option<String>,
        voice: Option<bool>,
        duration_ms: Option<u64>,
        thread_root: Option<String>,
        /// a picture or video covered until tapped (MSC4193, as Cinny
        /// sends it); ignored for other files
        spoiler: Option<bool>,
        /// an answer to this message (a voice message recorded as a reply)
        reply_to: Option<String>,
        /// an item of the gallery message (MSC4274) of this id: kept until
        /// send_gallery with the same id sends them all as one message
        gallery: Option<String>,
        /// its place in that gallery (send_gallery keeps this order)
        gallery_index: Option<u64>,
    },
    /// The items send_file kept under `gallery`, in their order, as one
    /// gallery message (MSC4274) with the caption; one item alone goes as
    /// a picture or video of its own. `count`: how many send_file sent
    /// for it; commands run side by side, so it waits for them (at most
    /// GALLERY_WAIT), and an item that failed is left out.
    SendGallery { room_id: String, gallery: String, caption: Option<String>, thread_root: Option<String>, count: Option<u64> },
    React { room_id: String, event_id: String, key: String },
    /// A sent event (event_id) is redacted, a local echo (txn_id) discarded.
    Redact { room_id: String, event_id: Option<String>, txn_id: Option<String>, reason: Option<String> },
    /// `emotes`, `mentions` and `rooms` as for send_text; the message's own
    /// pills and custom emoji stay where the new text still has them.
    Edit {
        room_id: String,
        event_id: Option<String>,
        txn_id: Option<String>,
        body: String,
        emotes: Option<std::collections::HashMap<String, String>>,
        mentions: Option<Vec<MentionArg>>,
        rooms: Option<Vec<RoomPillArg>>,
    },
    /// A message of this account sent again into another of its rooms, as
    /// it reads now, without its reply or thread; a file's or picture's
    /// key travels in the content, so nothing is uploaded again. Polls and
    /// what cannot be read are refused. Answered by "forwarded".
    Forward { room_id: String, event_id: String, to_room: String },
    PollVote { room_id: String, event_id: String, answers: Vec<String> },
    /// A new poll: the question, 2 to 20 answers (empty ones left out),
    /// multiple choice or one answer, votes shown while open (disclosed)
    /// or only once ended. Shows in the timeline as any message.
    PollStart { room_id: String, question: String, answers: Vec<String>, multiple: bool, disclosed: bool },
    /// Ends one of our own open polls.
    PollEnd { room_id: String, event_id: String },
    /// One of our own polls written anew (as poll_start), while it is open
    /// and nobody voted; shows in its place as an edit.
    PollEdit { room_id: String, event_id: String, question: String, answers: Vec<String>, multiple: bool, disclosed: bool },
    Report { room_id: String, event_id: String, reason: Option<String> },
    /// The event's JSON as received (and its latest edit): "event_source".
    EventSource { room_id: String, event_id: String },
    /// A message's earlier versions, newest first: "edit_history".
    EditHistory { room_id: String, event_id: String },
    /// marker: false sends the receipt only and leaves the fully-read
    /// marker (the unread line) until the messages were shown; event_id:
    /// read up to this message only (never backwards), else the whole room
    MarkRead { room_id: String, private: Option<bool>, marker: Option<bool>, event_id: Option<String> },
    /// The room is marked unread (m.marked_unread) until a receipt or
    /// mark_read clears it; the room list's row shows `marked_unread`.
    MarkUnread { room_id: String },
    Typing { room_id: String, typing: Option<bool> },
    /// Shown to others as "online", "unavailable" or "offline" (servers
    /// with presence on); offline is set at every login, before the first
    /// sync. status_msg: absent keeps the server's, "" removes it.
    /// immediate (default true): false changes only what later sync
    /// requests carry (the status message untouched). Echoed as "presence".
    SetPresence { presence: String, status_msg: Option<String>, immediate: Option<bool> },
    /// A person's presence and status message, asked for now: "presence"
    /// (sliding sync brings none; the classic sync sends changes by itself)
    GetPresence { user_id: String },
    /// The picture (or its thumbnail) of an event, into the media cache;
    /// with dest_dir a copy for other apps. Answered by "media". `index`:
    /// that item of a gallery message (MSC4274).
    GetMedia {
        room_id: String,
        event_id: String,
        thumb: Option<bool>,
        dest_dir: Option<String>,
        index: Option<u64>,
    },
    /// A custom emoji's picture (an mxc:// address from a message or a
    /// reaction), small, into the emote cache. Answered by "emote".
    FetchEmote { mxc: String },
    /// A link's preview from the server (preview_url), if `mode` (the
    /// setting: "off", "unencrypted", "everywhere") allows it in this room;
    /// answered by "url_preview", nothing where it does not allow.
    UrlPreview { room_id: String, link: String, mode: String },
    /// The image packs offered in a room (own, enabled everywhere, the
    /// room's). Answered by "image_packs".
    ImagePacks { room_id: String },
    /// A custom emoji into a pack: the user's own, or with `room_id` (and
    /// `state_key`, `pack_type`) a room's. Answered by "emote_added" and
    /// "pack_changed".
    AddUserEmote { shortcode: String, mxc: String, room_id: Option<String>, state_key: Option<String>, pack_type: Option<String> },
    /// A picture (prepared: a square PNG or JPEG in the outgoing folder)
    /// uploaded and put into a pack (as add_user_emote) under the
    /// shortcode. Answered by "emote_added" and "pack_changed".
    AddUserEmoteFile {
        shortcode: String,
        path: String,
        w: Option<u32>,
        h: Option<u32>,
        room_id: Option<String>,
        state_key: Option<String>,
        pack_type: Option<String>,
    },
    /// The pack editor's list. Answered by "pack_list".
    PackList,
    /// A new pack, the own one (no `room_id`) or a room's. Answered by
    /// "pack_changed".
    PackCreate { name: String, room_id: Option<String> },
    /// One edit of a pack (`op`: rename_pack, remove_image, rename_image,
    /// usage); the pack as add_user_emote names it. Answered by
    /// "pack_changed".
    PackEdit {
        op: String,
        room_id: Option<String>,
        state_key: Option<String>,
        pack_type: Option<String>,
        shortcode: Option<String>,
        to: Option<String>,
        emoticon: Option<bool>,
        sticker: Option<bool>,
    },
    /// A pack removed (its content emptied; a room's also turned off).
    /// Answered by "pack_changed".
    PackRemove { room_id: Option<String>, state_key: Option<String>, pack_type: Option<String> },
    /// A room pack on or off for every room. Answered by "pack_enabled".
    PackEnable { room_id: String, state_key: String, pack_type: String, enabled: bool },

    // --- rooms ---
    GetNotificationMode { room_id: String },
    /// "all", "mentions", "mute", anything else: back to the account's rule.
    SetNotificationMode { room_id: String, mode: String },
    /// Notifications for the whole account (the server's master rule, which
    /// another client may have switched off): "account_notifications".
    SetAccountNotifications { enabled: bool },
    /// The account's default for direct chats (`kind` "dm") or groups
    /// ("group"): `mode` "all" or "mentions", encrypted and unencrypted
    /// rooms alike. Answered by "account_notifications".
    SetDefaultNotificationMode { kind: String, mode: String },
    /// One of the server's own rules on or off: `rule` "room_mention"
    /// (@room), "invites", "calls". Answered by "account_notifications".
    SetPushRule { rule: String, enabled: bool },
    /// A keyword that notifies like a mention (a content push rule on the
    /// server), and taking one out. Answered by "account_notifications".
    AddKeyword { keyword: String },
    RemoveKeyword { keyword: String },
    /// Any of the account's push rules on or off, by its kind ("override",
    /// "content", "room", "sender", "underride") and id (the push rules
    /// editor). Answered by "account_notifications".
    SetRuleEnabled { kind: String, rule_id: String, enabled: bool },
    SetFavourite { room_id: String, value: Option<bool> },
    SetLowPriority { room_id: String, value: Option<bool> },
    /// The room as a direct chat (in the account's m.direct) or not; on
    /// only with one other member. Answered by the room's row (`is_dm`).
    SetIsDirect { room_id: String, value: Option<bool> },
    /// A tag of one's own on the room (m.tag "u.<tag>"): on, or off with
    /// value false. Answered by the room's row (`tags`) once it syncs.
    SetRoomTag { room_id: String, tag: String, value: Option<bool> },
    /// "Ring me in this room": whether a call there rings (call.rs, kept
    /// on this device); both answered by "room_ring".
    GetRoomRing { room_id: String },
    SetRoomRing { room_id: String, value: bool },
    /// Whether one's own messages in a room are deleted after a while:
    /// "auto_delete" (kept on this device, auto_delete.rs).
    GetAutoDelete { room_id: String },
    /// `after`: "off", "day", "week" or "month" (30 days); a pass over the
    /// room starts at once, then every AUTO_DELETE_EVERY while Rustrx runs.
    SetAutoDelete { room_id: String, after: String },
    /// Received media saved by itself (auto_save.rs): the UI's part of the
    /// choice, per login: "Save received media" and when it went on (ms),
    /// the media autoload setting ("always", "private", "never"), the
    /// largest file saved, and the UI's private staging folder (absolute).
    /// Nothing is saved before it came. No answer.
    AutoSaveConfig {
        on: bool,
        #[serde(deserialize_with = "whole_number")]
        since: u64,
        autoload: String,
        #[serde(deserialize_with = "whole_number")]
        max_bytes: u64,
        staging_dir: String,
    },
    /// A room's own choice (kept on this device): `mode` "default", "save"
    /// or "never", from now on. Both answered by "auto_save".
    GetAutoSave { room_id: String },
    SetAutoSave { room_id: String, mode: String },
    /// The user loaded a file the media autoload setting held back: saved
    /// now where the choice says so ("auto_saved"), else no answer.
    AutoSaveLoaded { room_id: String, event_id: String },
    /// A file staged by get_media's dest_dir or by "auto_saved" (a file in
    /// a folder of its own under the staging folder) into `dest_dir` as a
    /// new file; the staged copy goes. Answered by "media_placed"; `auto`
    /// (one saved by itself): a failure is logged, not answered.
    PlaceSaved { path: String, dest_dir: String, event_id: String, auto: Option<bool> },
    JoinRoom { room_id: String },
    LeaveRoom { room_id: String },
    /// The rooms this account has left, as the store knows them; answered
    /// by "left_rooms".
    LeftRooms,
    /// A left room forgotten on the server (the Matrix forget): it goes
    /// from the store too; answered by "forgotten", then "left_rooms".
    ForgetRoom { room_id: String },
    /// Several left rooms forgotten (the archive cleared): "forgotten" for
    /// each, then "left_rooms" once. A room not left is skipped.
    ForgetRooms { room_ids: Vec<String> },
    /// An invitation declined and its sender ignored, in one step (the
    /// sender as the invitation names it, not as the UI says).
    DeclineAndBlock { room_id: String },
    /// A room id or alias (and the servers that know it, from a link);
    /// answered by "joined".
    JoinByIdOrAlias { room_or_alias: String, via: Option<Vec<String>> },
    /// The anonymised debug log (`path`) into a room by its id or alias
    /// (`target`), joined first where needed, with the user's note as the
    /// file's caption. Answered by "log_posted".
    PostLog { target: String, path: String, caption: Option<String> },
    /// What a room or space not joined is; answered by "room_preview".
    RoomPreview { room_or_alias: String, via: Option<Vec<String>> },
    /// Ask to join a room or space whose join rule is "knock"; answered by "knocked".
    Knock { room_or_alias: String, reason: Option<String>, via: Option<Vec<String>> },
    /// One's own request to join withdrawn (a leave of the knocked room);
    /// answered by "knock_withdrawn".
    KnockWithdraw { room_id: String },
    /// The room's matrix.to link with its servers; answered by "room_link".
    RoomLink { room_id: String },
    /// Who may join: "invite", "knock", "public", "restricted", "knock_restricted".
    /// `allow`: for the last two, the spaces whose members may join; absent:
    /// the list the rule has now, else the room's spaces. Answered by
    /// "join_allow".
    SetJoinRule { room_id: String, rule: String, allow: Option<Vec<String>> },
    /// A space's rooms, live; answered by "space_rooms" until space_close.
    SpaceOpen { space_id: String },
    SpaceClose { space_id: String },
    SpaceAddChild { space_id: String, room_id: String },
    SpaceRemoveChild { space_id: String, room_id: String },
    /// Leave a space; with_rooms also leaves its rooms and subspaces.
    SpaceLeave { space_id: String, with_rooms: Option<bool> },
    /// Answered by "dm_ready".
    /// `encrypted` false: a new chat without encryption (never an
    /// existing encrypted one); absent or true: the direct chat as before.
    CreateDm { user_id: String, encrypted: Option<bool> },
    /// Answered by "joined".
    CreateRoom {
        name: Option<String>,
        topic: Option<String>,
        public: Option<bool>,
        alias: Option<String>,
        encrypted: Option<bool>,
        /// a space instead of a room
        space: Option<bool>,
        /// the space the new room or space goes into
        parent: Option<String>,
        /// "invite", "knock", "public", "restricted" (members of the parent space)
        join_rule: Option<String>,
        /// false: only people of one's own server may ever join (m.federate)
        federate: Option<bool>,
        /// a call room (MSC3417, Element's video room), not with `space`
        call_room: Option<bool>,
    },
    /// Answered by "members".
    RoomMembers { room_id: String },
    SetRoomName { room_id: String, name: String },
    /// A picture file (the UI has turned it upright and scaled it down).
    SetRoomAvatar { room_id: String, path: String, w: Option<u64>, h: Option<u64> },
    /// One's own picture from a file (prepared by the UI as for a room).
    SetOwnAvatar { path: String },
    /// One's own name and picture in one room: "own_room_profile".
    OwnRoomProfile { room_id: String },
    /// A name for this room only (the own member event); blank: the
    /// profile's name again.
    SetOwnRoomName { room_id: String, name: String },
    /// A picture for this room only, from a prepared file; none: the
    /// profile's picture again.
    SetOwnRoomAvatar { room_id: String, path: Option<String> },
    SetRoomTopic { room_id: String, topic: String },
    /// `reason`: shown with the invitation; refused in a room whose
    /// invitation hands over the keys of earlier messages (the SDK's
    /// invite takes no reason). `check`: the person's profile is looked
    /// up first; none found answers "invite_unknown" and invites no one.
    Invite { room_id: String, user_id: String, reason: Option<String>, check: Option<bool> },
    /// Users and public rooms; answered by "search_results".
    Search { term: String },
    /// Public rooms and spaces in one server's directory (the own one when
    /// none is named), by part of a name or address, its biggest with a
    /// blank term: "room_search_results". A named server's that fails is
    /// an "error".
    SearchRooms { term: String, server: Option<String> },
    /// Messages in all joined rooms, by the words of `term`: the phone's
    /// (event cache) and the server's (/search); answered by
    /// "message_search" events carrying `ask`. With `next_batch`, the
    /// server's next page only.
    SearchMessages { term: String, ask: u64, next_batch: Option<String> },
    /// The search index's backfill on (`true`) or off for this account
    /// (search_index.rs); none: unchanged. Answered by "storage".
    SearchIndex { backfill: Option<bool> },
    RefreshRooms,
    /// The UI lost track of the room list's stream: "rooms" in full.
    RoomsResync,

    /// The users this account ignores: "ignored_users".
    IgnoredUsers,
    /// The account's invite rule on the server (m.invite_permission_config,
    /// MSC4380): "invite_rules" with `supported` and `block`.
    InviteRules,
    /// Every invitation turned away by the server, or none: "invite_rules".
    SetInviteRules { block: bool },
    /// The account's media preview setting (MSC4278, the account data
    /// io.element.msc4278.media_preview_config; the core sends it as
    /// "media_preview_config" at each login and on every change): writes it: `media_previews` "on", "private" or "off", `invite_avatars`
    /// "on" or "off"; an absent one stays. "media_preview_config" after.
    SetMediaPreviewConfig { media_previews: Option<String>, invite_avatars: Option<String> },
    /// One person for their page (in a room: power, what we may do): "user_info".
    UserInfo { user_id: String, room_id: Option<String> },
    /// A person's picture large (as user_info takes it): "avatar_full".
    AvatarFull { user_id: String, room_id: Option<String> },
    /// The joined rooms this person is in too, as the store knows the
    /// members: "shared_rooms".
    SharedRooms { user_id: String },
    /// The names of some of a room's members, as the room shows them
    /// (who reacted): "member_names".
    MemberNames { room_id: String, user_ids: Vec<String> },
    /// Removes someone from a room; they may come back.
    Kick { room_id: String, user_id: String, reason: Option<String> },
    /// Removes someone and keeps them out.
    Ban { room_id: String, user_id: String, reason: Option<String> },
    Unban { room_id: String, user_id: String, reason: Option<String> },

    /// What we may change in a room and how it is set: "room_settings".
    RoomSettings { room_id: String },
    /// A person's level (role): 0 member, 50 moderator, 100 admin, or any.
    SetUserLevel { room_id: String, user_id: String, level: i64 },
    /// One permission's level: a power-levels field (users_default,
    /// events_default, state_default, invite, kick, ban, redact,
    /// notify_room) or an event type (m.room.name, ...).
    SetLevel { room_id: String, permission: String, level: i64 },
    /// world_readable, shared, invited or joined.
    SetHistoryVisibility { room_id: String, value: String },
    SetGuestAccess { room_id: String, allowed: bool },
    /// One way: a room cannot be unencrypted again.
    EnableEncryption { room_id: String },
    /// Listed in the server's public room directory.
    SetDirectoryVisibility { room_id: String, listed: bool },
    /// The main address and the other addresses.
    SetAliases { room_id: String, canonical: Option<String>, alt: Vec<String> },
    /// A new address on its server, pointing to the room.
    AddAlias { room_id: String, alias: String },
    RemoveAlias { room_id: String, alias: String },
    /// The servers that may take part; refused if it shuts out our own.
    SetServerAcl { room_id: String, allow: Vec<String>, deny: Vec<String>, allow_ip_literals: bool },
    /// To a newer room version: "room_upgraded" with the new room.
    UpgradeRoom { room_id: String, version: String },
    Pin { room_id: String, event_id: String, pinned: bool },
    /// To the own server's admins: "reported".
    ReportRoom { room_id: String, reason: Option<String> },
    ReportUser { user_id: String, reason: Option<String> },
    /// A room of a space marked suggested, or given an `order`.
    SpaceChildSet { space_id: String, room_id: String, suggested: Option<bool>, order: Option<String> },
    /// A space's rooms in this order.
    SpaceReorder { space_id: String, room_ids: Vec<String> },
    /// Banned from a space and its rooms where we may: "space_banned".
    SpaceBan { space_id: String, user_id: String, reason: Option<String> },
    /// A role (`user_id`'s level) or a permission (`permission`, as
    /// set_level names it) given in each of a space's rooms where we may:
    /// "space_levels" with each room's outcome, first as a preview (nothing
    /// sent), with `apply` true done.
    SpaceLevels { space_id: String, user_id: Option<String>, permission: Option<String>, level: i64, apply: Option<bool> },
    /// A person's recent messages in a room removed: "redact_progress".
    RedactRecent { room_id: String, user_id: String, reason: Option<String> },

    // --- encryption ---
    VerificationRequestSelf,
    /// Verifying someone else (in a direct chat): "verification", then as for oneself.
    VerifyUser { user_id: String },
    VerificationAccept { flow_id: String },
    VerificationStartSas { flow_id: String },
    VerificationConfirm { flow_id: String },
    VerificationMismatch { flow_id: String },
    VerificationCancel { flow_id: String },
    /// This device's QR code for the other one to scan: "qr_verification".
    VerificationShowQr { flow_id: String },
    /// The other device's QR code as the camera read it (base64 of its bytes).
    VerificationScanQr { flow_id: String, data: String },
    /// The other device scanned this one's code and says so.
    VerificationQrConfirm { flow_id: String },
    /// A person's changed identity accepted (their identity warning gone):
    /// "user_info" again, with the room's details when `room_id` is given.
    IdentityPin { user_id: String, room_id: Option<String> },
    /// Our verification of a person withdrawn after their identity changed.
    IdentityWithdraw { user_id: String, room_id: Option<String> },
    /// How the members' devices stand in a room: "room_trust".
    RoomTrust { room_id: String },
    /// One of another person's devices verified on its own (to-device
    /// request): "verification", then as for a person.
    VerifyDevice { user_id: String, device_id: String },
    /// One of another person's devices blocked (no room keys from us) or
    /// let back: "user_info" again, with the room's details for `room_id`.
    SetDeviceBlocked { user_id: String, device_id: String, blocked: bool, room_id: Option<String> },
    /// Send anyway (#11): the devices a send was refused for (unverified
    /// devices of a verified person, one's own included) are trusted by
    /// the user's explicit choice (LocalTrust::Ignored), and every message
    /// of the room held for that goes again.
    SendAnyway { room_id: String, devices: Vec<DeviceArg> },
    /// The room's current key dropped: the next message goes with a new
    /// one ("room_key_discarded").
    DiscardRoomKey { room_id: String },
    RecoveryRecover { recovery_key: String },
    /// `passphrase`: it opens the backup too, beside the recovery key.
    RecoveryEnable { passphrase: Option<String> },
    RecoveryReset { passphrase: Option<String> },
    /// No other device and no recovery key: new cross-signing keys, a new
    /// backup and recovery key; the old backup is deleted. An account service
    /// asks for approval in the browser ("identity_reset_approval").
    IdentityReset,
    ExportKeys { path: String, passphrase: String },
    ImportKeys { path: String, passphrase: String },
    /// The whole chat, paged back from the server, into a new folder in
    /// `folder` as text, a web page and JSON, its pictures and files beside
    /// them when `media` (chat_export.rs): "chat_export_progress" after each
    /// page, then "chat_exported" (or "chat_export_stopped").
    /// `words`: the export's fixed words in the phone's language
    /// (chat_export::ExportWords; English without it).
    ExportChatFull { room_id: String, folder: String, room_name: String, day: String, media: bool, ask: u64,
                     #[serde(default)] words: crate::core::ExportWords },
    /// Stops the export `ask` between two pages; its folder goes.
    ExportChatStop { ask: u64 },
    /// The room keys and a note into `folder`, read back, then a logout that
    /// deletes the account's data here: "session_exported", "logged_out"
    /// with reason "session_exported" (account.rs).
    ExportAndWipe { folder: String, day: String, passphrase: String },

    // --- account and devices ---
    Devices,
    /// Logs a device out: "device_deleted". The password may be "" where
    /// the server confirms in the browser instead ("device_confirm_page");
    /// `session`: back from that page, the same request again, finished.
    DeleteDevice { device_id: String, password: String, session: Option<String> },
    /// A new name for one of the own devices; "devices" again when done.
    RenameDevice { device_id: String, name: String },
    Profile,
    SetDisplayName { name: String },
    IgnoreUser { user_id: String },
    UnignoreUser { user_id: String },
    StorageInfo,
    ClearMedia,
    /// What the account's server offers for the account itself:
    /// "account_options".
    AccountOptions,
    /// The password, confirmed with the current one; the server logs the
    /// other devices out (the spec's default): "password_changed".
    ChangePassword { password: String, new_password: String },
    /// Closes the account on the server for good, confirmed with the
    /// password; this phone's data goes as with a logout ("logged_out",
    /// reason "deactivated").
    DeactivateAccount { password: String },
    /// Logs every device of the account but this one out, as DeleteDevice
    /// does one ("device_deleted" with an empty `device_id`; the browser
    /// page's "device_confirm_page" likewise).
    DeleteOtherDevices { password: String, session: Option<String> },
    /// One's own Matrix ID as a matrix.to link and its QR code: "own_qr".
    OwnQr,
    /// One's own time zone in the profile (MSC4175), an IANA name, or
    /// none to take it out: "profile" again.
    SetTimeZone { tz: Option<String> },
    // --- calls (Element Call in a WebView) ---
    /// Answered by "call_url"; then "call_message" events for the page.
    /// A `skip_lobby` key (older test tooling) is ignored since 0.9.3: every
    /// call skips Element Call's lobby (call.rs call_widget_config).
    /// Where calls are closed to members and we may open them, nothing
    /// starts: "calls_closed" asks first, and `allow_calls` is the answer
    /// (true: open them to everyone; false: call as it is).
    CallStart { room_id: String, voice: Option<bool>, allow_calls: Option<bool> },
    /// A widget API postMessage from the page, passed to the driver as is.
    CallMessage { data: String },
    CallEnd,
    /// A request to join a room or space: accept (invite), or decline
    /// (kick; `ban` keeps them out).
    KnockAnswer { room_id: String, user_id: String, accept: bool, ban: Option<bool>, reason: Option<String> },
    /// Requests looked at: not notified again.
    KnockSeen { room_id: String, user_ids: Vec<String> },
    /// No to an incoming call's ring (`event_id` of the ring).
    CallDecline { room_id: String, event_id: String },
    // --- native calls (MatrixRTC without the WebView, rtc.rs) ---
    /// Joins the room's call natively, ending a native call elsewhere first.
    /// In a direct chat it rings the other member, unless `answer` (a ring
    /// being answered). Answered by "rtc" events until one says "ended".
    RtcCall { room_id: String, answer: Option<bool> },
    /// Which call "Direct call" places in this direct chat (native or
    /// classic, by what the other member speaks): "rtc_pick".
    RtcPick { room_id: String },
    /// Leaves the native call; "rtc" with state "ended" follows.
    RtcHangup,
    /// The microphone of the native call off (`on`) or on again.
    RtcMute { on: bool },
    /// Hold a native call: our microphone and the others' voices muted
    /// here (MatrixRTC has no hold of its own); false takes it back.
    RtcHold { on: bool },
    // --- 1:1 calls (legacy m.call.*; the call itself is the UI's) ---
    /// One m.call.* event (VOIP_TYPES), its content as the UI built it;
    /// answered by "voip_sent".
    VoipSend { room_id: String, r#type: String, content: serde_json::Map<String, serde_json::Value> },
    /// The homeserver's TURN credentials: "turn_server".
    TurnServer,
    // --- tests only ---
    /// TEST ONLY: a made-up m.call.invite from the room's other member, fed
    /// to the UI as the sync handler feeds a real one ("voip"), so that a
    /// ring can be tested with nobody to call. Refused unless the data
    /// folder has the dev-commands file (call.rs, dev_ring).
    DevRing { room_id: String },
}

/// The legacy 1:1 call events (m.call.*) the UI may send and is given.
/// Anything else through voip_send would be a way to post arbitrary events.
pub(crate) const VOIP_TYPES: [&str; 9] = [
    "m.call.invite",
    "m.call.answer",
    "m.call.candidates",
    "m.call.hangup",
    "m.call.select_answer",
    "m.call.reject",
    "m.call.negotiate",
    // a video call's camera off or on (0.8.9): the stable name, which
    // Rustrx and today's Element send, and older Element's
    "m.call.sdp_stream_metadata_changed",
    "org.matrix.call.sdp_stream_metadata_changed",
];

/// A whole number the UI may send as a JSON float (Qt's JSON goes through
/// a double for a qint64, and may write 1.7e12): taken when it is whole,
/// not negative and exact; anything else is refused.
fn whole_number<'de, D: serde::Deserializer<'de>>(d: D) -> Result<u64, D::Error> {
    let n = serde_json::Number::deserialize(d)?;
    if let Some(u) = n.as_u64() {
        return Ok(u);
    }
    match n.as_f64() {
        Some(f) if f >= 0.0 && f.fract() == 0.0 && f <= 9_007_199_254_740_992.0 => Ok(f as u64),
        _ => Err(serde::de::Error::custom("not a whole number")),
    }
}

pub(crate) fn voip_type_allowed(kind: &str) -> bool {
    VOIP_TYPES.contains(&kind)
}

/// One device: whose and which (send_anyway).
#[derive(Deserialize, Debug, Clone)]
pub(crate) struct DeviceArg {
    pub(crate) user_id: String,
    pub(crate) device_id: String,
}

/// A person mentioned in a message: the name as written in its body.
#[derive(Deserialize, Debug, Clone)]
pub(crate) struct MentionArg {
    pub(crate) user_id: String,
    pub(crate) name: String,
}

/// A room linked in a message (#): one of this account's rooms, the name as
/// written in the body.
#[derive(Deserialize, Debug, Clone)]
pub(crate) struct RoomPillArg {
    pub(crate) room_id: String,
    pub(crate) name: String,
}

/// A command from its JSON. Only an object is one: serde's internally
/// tagged enums would also take a sequence with the tag first, so
/// `["logout"]` would run.
pub(crate) fn parse(v: serde_json::Value) -> Result<Command, String> {
    if !v.is_object() {
        return Err("a command is a JSON object".to_owned());
    }
    serde_json::from_value::<Command>(v).map_err(|e| e.to_string())
}

/// A non-empty string, or nothing (the UI sends "" for "no reply" and the like).
pub(crate) fn given(s: &Option<String>) -> Option<&str> {
    s.as_deref().map(str::trim).filter(|s| !s.is_empty())
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{json, Value};

    /// Every command the core accepts, in the enum's order. Adding a command
    /// is a reviewed act: update this list and docs/PROTOCOL.md.
    const COMMANDS: &[&str] = &[
        "probe_server", "login_password", "login_sso", "login_oauth", "login_qr", "qr_check_code", "qr_scanned", "grant_qr", "login_cancel",
        "register_start", "register_continue", "register_cancel", "password_reset_start", "password_reset", "restore", "set_classic_sync", "set_restricted_mode", "sync_pause", "sync_resume", "logout",
        "open_room", "close_room", "paginate_back", "paginate_forward", "event_at_time", "search_back", "search_back_stop", "timeline_resync", "send_text", "notification_reply", "send_sticker", "send_location",
        "live_location_start", "live_location_beacon", "live_location_stop",
        "open_thread", "close_thread", "save_draft", "retry_send", "thread_list", "close_thread_list", "mark_thread_read",
        "open_media", "media_more", "close_media", "open_polls", "polls_more", "close_polls",
        "push_set", "push_remove", "push_check", "push_handle", "send_file", "send_gallery", "react", "redact", "edit", "forward",
        "poll_vote", "poll_start", "poll_end", "poll_edit", "report", "event_source", "edit_history", "mark_read", "mark_unread", "typing", "set_presence", "get_presence", "get_media",
        "fetch_emote", "url_preview", "image_packs", "add_user_emote", "add_user_emote_file",
        "pack_list", "pack_create", "pack_edit", "pack_remove", "pack_enable",
        "get_notification_mode", "set_notification_mode", "set_account_notifications",
        "set_default_notification_mode", "set_push_rule", "add_keyword", "remove_keyword", "set_rule_enabled", "set_favourite", "set_low_priority", "set_is_direct", "set_room_tag",
        "get_room_ring", "set_room_ring", "get_auto_delete", "set_auto_delete",
        "auto_save_config", "get_auto_save", "set_auto_save", "auto_save_loaded", "place_saved",
        "join_room", "leave_room", "left_rooms", "forget_room", "forget_rooms", "decline_and_block", "join_by_id_or_alias", "post_log", "room_preview", "knock", "knock_withdraw", "room_link",
        "set_join_rule", "space_open", "space_close", "space_add_child", "space_remove_child",
        "space_leave", "create_dm", "create_room", "room_members", "set_room_name",
        "set_room_avatar", "set_own_avatar", "own_room_profile", "set_own_room_name", "set_own_room_avatar", "set_room_topic", "invite", "search", "search_rooms", "search_messages", "search_index", "refresh_rooms", "rooms_resync", "ignored_users", "invite_rules", "set_invite_rules", "set_media_preview_config", "user_info", "avatar_full", "shared_rooms", "member_names", "kick", "ban", "unban",
        "room_settings", "set_user_level", "set_level", "set_history_visibility", "set_guest_access",
        "enable_encryption", "set_directory_visibility", "set_aliases", "add_alias", "remove_alias",
        "set_server_acl", "upgrade_room", "pin", "report_room", "report_user",
        "space_child_set", "space_reorder", "space_ban", "space_levels", "redact_recent",
        "verification_request_self", "verify_user", "verification_accept", "verification_start_sas",
        "verification_confirm", "verification_mismatch", "verification_cancel",
        "verification_show_qr", "verification_scan_qr", "verification_qr_confirm", "identity_pin", "identity_withdraw", "room_trust",
        "verify_device", "set_device_blocked", "send_anyway", "discard_room_key",
        "recovery_recover", "recovery_enable", "recovery_reset", "identity_reset",
        "export_keys", "import_keys", "export_chat_full", "export_chat_stop", "export_and_wipe",
        "devices", "delete_device", "rename_device", "profile", "set_display_name", "ignore_user",
        "unignore_user", "storage_info", "clear_media", "account_options", "change_password", "deactivate_account",
        "delete_other_devices", "own_qr", "set_time_zone",
        "call_start", "call_message", "call_end", "knock_answer", "knock_seen", "call_decline",
        "rtc_call", "rtc_pick", "rtc_hangup", "rtc_mute", "rtc_hold",
        "voip_send", "turn_server", "dev_ring",
    ];

    /// How many fields the commands require, all together. Like COMMANDS, a
    /// change here is a change of the contract.
    const REQUIRED_FIELDS: usize = 305;


    /// The names serde knows, from its own error for an unknown tag
    /// ("unknown variant `x`, expected one of `a`, `b`, ...").
    fn enum_names() -> Vec<String> {
        let err = parse(json!({"cmd": "__none__"})).unwrap_err();
        let (_, list) = err.split_once("expected one of").expect("serde lists the variants");
        list.split('`').skip(1).step_by(2).map(str::to_owned).collect()
    }

    /// The smallest object that parses as `name`: each field serde says is
    /// missing gets the first of "", false, [], 0, {} that it takes.
    fn minimal(name: &str) -> Value {
        let mut v = json!({"cmd": name});
        for _ in 0..16 {
            let err = match parse(v.clone()) {
                Ok(_) => return v,
                Err(e) => e,
            };
            let field = err
                .split_once("missing field `")
                .and_then(|(_, rest)| rest.split_once('`'))
                .map(|(f, _)| f.to_owned())
                .unwrap_or_else(|| panic!("{name}: {err}"));
            let fill = [json!(""), json!(false), json!([]), json!(0), json!({})]
                .into_iter()
                .find(|candidate| {
                    let mut t = v.clone();
                    t[&field] = candidate.clone();
                    parse(t).map_or_else(|e| !e.contains("invalid type"), |_| true)
                })
                .unwrap_or_else(|| panic!("{name}.{field}: no simple value fits"));
            v[&field] = fill;
        }
        panic!("{name}: too many required fields");
    }

    /// The enum's variant names, from serde's own list, are exactly the list
    /// above.
    /// Planted-bug: rename `Logout` to `LogOut`, or delete `CallDecline`.
    #[test]
    fn command_names_are_pinned() {
        let pinned: Vec<String> = COMMANDS.iter().map(|s| s.to_string()).collect();
        assert_eq!(enum_names(), pinned);
    }

    /// Each pinned name has a valid form, and parses to the variant of that
    /// name (not to a neighbour through an alias).
    /// Planted-bug: add `#[serde(rename = "log_out")]` to `Logout`.
    #[test]
    fn every_command_has_a_minimal_form() {
        for name in COMMANDS {
            let v = minimal(name);
            let debug = format!("{:?}", parse(v).unwrap());
            let variant: String = debug.chars().take_while(char::is_ascii_alphanumeric).collect();
            let snake: String = variant
                .chars()
                .enumerate()
                .flat_map(|(i, c)| {
                    let sep = (i > 0 && c.is_ascii_uppercase()).then_some('_');
                    sep.into_iter().chain(std::iter::once(c.to_ascii_lowercase()))
                })
                .collect();
            assert_eq!(&snake, name);
        }
    }

    /// docs/PROTOCOL.md's command tables name exactly the enum's commands.
    /// Planted-bug: delete the `call_decline` row from docs/PROTOCOL.md.
    #[test]
    fn protocol_md_lists_every_command() {
        let doc = include_str!("../../docs/PROTOCOL.md");
        let start = doc.find("## Commands").expect("a Commands section");
        let end = doc.find("## Events").expect("an Events section");
        let mut documented: Vec<String> = doc[start..end]
            .lines()
            .filter(|l| l.starts_with("| `"))
            .flat_map(|l| {
                let cell = l.split('|').nth(1).unwrap_or("");
                cell.split('`').skip(1).step_by(2).map(str::to_owned).collect::<Vec<_>>()
            })
            .collect();
        documented.sort();
        let mut names: Vec<String> = COMMANDS.iter().map(|s| s.to_string()).collect();
        names.sort();
        assert_eq!(documented, names);
    }

    /// Every required field is required: without it, null in its place or a
    /// number in its place, the command fails to parse. Their number is
    /// pinned too, so a field that quietly becomes optional is noticed.
    /// Planted-bug: put `#[serde(default)]` on `SendText::body`.
    #[test]
    fn required_fields_are_enforced() {
        let mut checked = Vec::new();
        for name in COMMANDS {
            let full = minimal(name);
            let fields: Vec<String> = full.as_object().unwrap().keys().filter(|k| *k != "cmd").cloned().collect();
            for field in fields {
                let mut without = full.clone();
                without.as_object_mut().unwrap().remove(&field);
                let err = parse(without).expect_err(&format!("{name} without {field}"));
                assert!(err.contains(&format!("missing field `{field}`")), "{name}: {err}");
                // a number field takes 12345, so a string is its wrong value
                let other = if full[&field].is_number() { json!("x") } else { json!(12345) };
                for wrong in [Value::Null, other] {
                    let mut t = full.clone();
                    t[&field] = wrong.clone();
                    assert!(parse(t).is_err(), "{name}.{field} = {wrong}");
                }
                checked.push(format!("{name}.{field}"));
            }
        }
        assert_eq!(checked.len(), REQUIRED_FIELDS, "required fields now: {checked:?}");
    }

    /// auto_save_config's times and sizes come as Qt writes a qint64:
    /// an integer, or a whole float (1.7e12); a fraction, a negative or a
    /// string is refused. Planted-bug: `since: u64` without whole_number
    /// (the float form refused, nothing ever saved).
    #[test]
    fn auto_save_config_takes_whole_floats() {
        let cfg = |since: Value| parse(json!({"cmd": "auto_save_config", "on": true, "since": since,
                                              "autoload": "always", "max_bytes": 20971520.0, "staging_dir": "/c/saving"}));
        for ok in [json!(1764633600000u64), json!(1.7646336e12), json!(1764633600000.0)] {
            assert!(cfg(ok.clone()).is_ok(), "{ok}");
        }
        for bad in [json!(1.5), json!(-1), json!(-1.0), json!("1764633600000"), Value::Null] {
            assert!(cfg(bad.clone()).is_err(), "{bad}");
        }
    }

    /// Input the UI should never send, but a bug or a hostile caller could:
    /// each is refused by the parser rather than reaching a handler.
    /// Planted-bug: add `#[serde(other)] Unknown,` as the enum's last variant.
    #[test]
    fn hostile_commands_are_refused() {
        let long = "x".repeat(1 << 20);
        let cases = [
            json!({}),
            json!({"room_id": "!a:b"}),
            json!({"cmd": null}),
            json!({"cmd": 5}),
            json!({"cmd": ["logout"]}),
            json!({"cmd": ""}),
            json!({"cmd": "Logout"}),
            json!({"cmd": "logout "}),
            json!({"cmd": "log\u{0}out"}),
            json!({"cmd": long}),
            json!({"cmd": "send_text", "room_id": "!a:b"}),
            json!({"cmd": "send_text", "room_id": "!a:b", "body": 1}),
            json!({"cmd": "send_text", "room_id": "!a:b", "body": "x", "markdown": "yes"}),
            json!({"cmd": "paginate_back", "room_id": "!a:b", "count": 70000}),
            json!({"cmd": "paginate_back", "room_id": "!a:b", "count": -1}),
            json!({"cmd": "paginate_back", "room_id": "!a:b", "count": 1.5}),
            json!({"cmd": "paginate_back", "room_id": "!a:b", "count": "30"}),
            json!({"cmd": "poll_vote", "room_id": "!a:b", "event_id": "$e", "answers": [1, 2]}),
            json!({"cmd": "poll_vote", "room_id": "!a:b", "event_id": "$e", "answers": "a"}),
            json!({"cmd": "poll_start", "room_id": "!a:b", "question": "q", "answers": ["a", 2], "multiple": false, "disclosed": true}),
            json!({"cmd": "poll_start", "room_id": "!a:b", "question": "q", "answers": ["a", "b"], "multiple": "no", "disclosed": true}),
            json!({"cmd": "knock_answer", "room_id": "!a:b", "user_id": "@u:b"}),
            json!({"cmd": "knock_answer", "room_id": "!a:b", "user_id": "@u:b", "accept": "true"}),
            json!({"cmd": "send_text", "room_id": "!a:b", "body": "x", "emotes": {"a": 1}}),
            json!({"cmd": "send_file", "room_id": "!a:b", "path": "/x", "w": -5}),
            json!({"cmd": "voip_send", "room_id": "!a:b", "content": {}}),
            json!({"cmd": "voip_send", "room_id": "!a:b", "type": "m.call.hangup"}),
            json!({"cmd": "decline_and_block"}),
            json!({"cmd": "set_auto_delete", "room_id": "!a:b", "after": 86400000}),
            json!({"cmd": "set_own_room_avatar", "room_id": "!a:b", "path": 1}),
            json!({"cmd": "change_password", "password": "old"}),
            json!({"cmd": "deactivate_account"}),
            json!({"cmd": "deactivate_account", "password": null}),
            json!("logout"),
            json!(null),
        ];
        for case in cases {
            assert!(parse(case.clone()).is_err(), "accepted: {}", &case.to_string()[..case.to_string().len().min(120)]);
        }
    }

    /// A command is an object. serde's internally tagged enums also take a
    /// sequence with the tag first, so `["logout"]` (any command without
    /// fields: identity_reset, clear_media) ran before `parse` refused it.
    /// Planted-bug: drop the is_object check in `parse` (it failed against
    /// the code before it).
    #[test]
    fn arrays_are_refused() {
        let accepted: Vec<String> = [json!(["logout"]), json!(["identity_reset"]), json!(["send_text", "!a:b", "hi"])]
            .into_iter()
            .filter_map(|case| parse(case).ok().map(|c| format!("{c:?}")))
            .collect();
        assert!(accepted.is_empty(), "accepted: {accepted:?}");
    }

    /// What the parser must keep accepting: extra fields, null for optional
    /// ones, empty and odd strings (the handlers judge those, not the parser).
    /// Planted-bug: add `#[serde(deny_unknown_fields)]` to the enum.
    #[test]
    fn lenient_where_documented() {
        let long = "y".repeat(1 << 20);
        let cases = [
            json!({"cmd": "logout", "extra": [1, 2, 3]}),
            json!({"cmd": "send_text", "room_id": "!a:b", "body": "x", "reply_to": null, "markdown": null,
                   "emotes": null, "thread_root": null, "from_the_future": true}),
            json!({"cmd": "send_text", "room_id": "", "body": ""}),
            json!({"cmd": "send_text", "room_id": "!a:b", "body": "x", "effect": "nic.custom.confetti"}),
            json!({"cmd": "send_text", "room_id": "!a:b", "body": "x", "effect": null}),
            json!({"cmd": "send_text", "room_id": "!a:b", "body": long}),
            json!({"cmd": "send_text", "room_id": "!a:b", "body": "nul \u{0} and \"quotes\" and \\ and \u{1F600}"}),
            json!({"cmd": "paginate_back", "room_id": "!a:b", "count": 65535}),
            json!({"cmd": "create_room"}),
            json!({"cmd": "mark_read", "room_id": "!a:b", "event_id": null}),
            json!({"cmd": "turn_server", "room_id": null}),
            // the type is judged by the handler (an error event), not here
            json!({"cmd": "voip_send", "room_id": "!a:b", "type": "m.room.message", "content": {}}),
        ];
        for case in cases {
            assert!(parse(case.clone()).is_ok(), "refused: {}", &case.to_string()[..case.to_string().len().min(120)]);
        }
        // the text arrives as sent, escapes decoded
        let raw = r#"{"cmd":"send_text","room_id":"!a:b","body":"a\u0000b\n\"c\""}"#;
        match serde_json::from_str::<Command>(raw).unwrap() {
            Command::SendText { body, .. } => assert_eq!(body, "a\0b\n\"c\""),
            other => panic!("{other:?}"),
        }
        // read up to one message: the event arrives with the command
        match parse(json!({"cmd": "mark_read", "room_id": "!a:b", "event_id": "$e:b"})).unwrap() {
            Command::MarkRead { event_id, .. } => assert_eq!(event_id.as_deref(), Some("$e:b")),
            other => panic!("{other:?}"),
        }
        // an edit carries its custom emoji and people, as a new message
        let edit = json!({"cmd": "edit", "room_id": "!a:b", "event_id": "$e:b", "body": "hi Ann :w:",
                          "emotes": {"w": "mxc://b/w"}, "mentions": [{"user_id": "@ann:b", "name": "Ann"}],
                          "rooms": [{"room_id": "!r:b", "name": "#r:b"}]});
        match parse(edit).unwrap() {
            Command::Edit { emotes, mentions, rooms, .. } => {
                assert_eq!(emotes.unwrap().get("w").map(String::as_str), Some("mxc://b/w"));
                assert_eq!(mentions.unwrap()[0].user_id, "@ann:b");
                assert_eq!(rooms.unwrap()[0].room_id, "!r:b");
            }
            other => panic!("{other:?}"),
        }
        assert!(parse(json!({"cmd": "edit", "room_id": "!a:b", "event_id": "$e:b", "body": "x"})).is_ok());
    }

    /// voip_send's content is the event's content: only an object is one,
    /// and it reaches the handler whole (the SDP and the candidates are
    /// nested, a lost field is a call that never connects).
    /// Planted-bug: make `content` a `serde_json::Value` (null, a string
    /// and an array would then be sent as an event's content).
    #[test]
    fn voip_send_content_is_an_object_kept_whole() {
        for content in [Value::Null, json!("x"), json!([1]), json!(5)] {
            let case = json!({"cmd": "voip_send", "room_id": "!a:b", "type": "m.call.invite", "content": content});
            assert!(parse(case).is_err(), "accepted content {content}");
        }
        let content = json!({"call_id": "c1", "party_id": "p", "version": "1", "lifetime": 60000,
                             "offer": {"type": "offer", "sdp": "v=0\r\n"}, "future_field": [1, {"x": null}]});
        let case = json!({"cmd": "voip_send", "room_id": "!a:b", "type": "m.call.invite", "content": content, "extra": 1});
        match parse(case).unwrap() {
            Command::VoipSend { r#type, content: got, .. } => {
                assert_eq!(r#type, "m.call.invite");
                assert_eq!(serde_json::to_value(&got).unwrap(), content);
            }
            other => panic!("{other:?}"),
        }
    }

    /// Only the nine legacy call types pass; voip_send must not become a way
    /// to post any event (a state-looking name, a ring, a message).
    /// Planted-bug: `kind.starts_with("m.call.")` in `voip_type_allowed`.
    #[test]
    fn voip_types_are_the_legacy_call_events_only() {
        for t in VOIP_TYPES {
            assert!(voip_type_allowed(t), "{t}");
        }
        for t in ["", "m.call", "m.call.", "m.call.member", "m.call.invite ", "M.call.invite", "m.room.message",
                  "m.call.notify", "org.matrix.msc4075.rtc.notification", "m.call.invitex",
                  "m.call.sdp_stream_metadata", "org.matrix.call.sdp_stream_metadata_changedx", "m.call.asserted_identity"] {
            assert!(!voip_type_allowed(t), "{t:?}");
        }
    }

    /// `given`: the UI's "" (and blank) mean nothing; text is trimmed.
    /// Planted-bug: drop the `.map(str::trim)`.
    #[test]
    fn given_treats_blank_as_absent() {
        assert_eq!(given(&None), None);
        assert_eq!(given(&Some(String::new())), None);
        assert_eq!(given(&Some("  \t\n".to_owned())), None);
        assert_eq!(given(&Some(" $event ".to_owned())), Some("$event"));
        assert_eq!(given(&Some("x".to_owned())), Some("x"));
    }
}
