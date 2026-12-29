// SPDX-License-Identifier: GPL-3.0-or-later
//! The core's tunables and fixed names in one place. Changing a value here
//! changes it everywhere it is used.

use std::time::Duration;

/// The version of the JSON protocol between the core and the UI
/// (docs/PROTOCOL.md), sent with "ready" and "logged_in". Must match
/// `kProto` in src/Keys.h.
pub(crate) const PROTO: u32 = 3;

// Names

/// The app's id towards the homeserver (the pusher) and Element Call (the
/// widget's client id): the D-Bus interface name, as in src/Keys.h. It is
/// the pusher's app id on every homeserver: never to change once pushers
/// exist.
pub(crate) const APP_ID: &str = "net.mowerk.harbour_rustrx";
/// The hosted Element Call, at its room route: the bare address is its
/// own start page ("Name of call") and ignores the widget's room. Its
/// origin is ORIGIN in qml/call-bridge.js.
pub(crate) const ELEMENT_CALL_URL: &str = "https://call.element.io/room";
pub(crate) const WIDGET_ID: &str = "rustrx-element-call";
/// Rustrx's page, as it registers itself with an account service (OAuth).
pub(crate) const CLIENT_URI: &str = "https://github.com/moWerk/rustrx";

// Timing

/// Room list updates arriving this close together are sent as one.
/// A push-woken process whose fetch takes longer than this (the room key
/// missing: 10-18 s on the jp26, the SDK waits for its key queries) posts
/// the notification at once without the text and updates it when the
/// event decrypts (`push_handle`); a fetch with the key at hand takes
/// 0.1-3 s
pub(crate) const PUSH_PROVISIONAL_AFTER: Duration = Duration::from_millis(1500);
/// how long the provisional notification waits for the sender's name
pub(crate) const PUSH_SENDER_WAIT: Duration = Duration::from_secs(2);
pub(crate) const ROOM_LIST_BATCH: Duration = Duration::from_millis(150);
/// The room list is rebuilt in full at the first update this long after
/// the last full pass (and after a lagged update stream).
pub(crate) const ROOM_LIST_FULL_REBUILD: Duration = Duration::from_secs(600);
/// Wait before syncing again after a sync error.
pub(crate) const SYNC_RETRY_DELAY: Duration = Duration::from_secs(5);
/// a sync service that fails within this time of starting failed at once
pub(crate) const SYNC_QUICK_FAIL: Duration = Duration::from_secs(2);
/// from this many such failures in a row it rests before starting again
pub(crate) const SYNC_QUICK_FAILS: u32 = 3;
/// its first rest, doubled on each further failure up to the longest
pub(crate) const SYNC_REST_FIRST: Duration = Duration::from_secs(5);
pub(crate) const SYNC_REST_MAX: Duration = Duration::from_secs(300);
/// a sync service that ran this long before an error starts again at
/// once; errors after shorter runs rest as above
pub(crate) const SYNC_SETTLED: Duration = Duration::from_secs(60);
/// a join that takes longer is given up (a room on another server may
/// take a while; the SDK alone retried a refusal without end)
pub(crate) const JOIN_TIMEOUT: Duration = Duration::from_secs(120);
/// How long the debug log's upload into the testing room may take (post_log):
/// the SDK retries a failing request without end, and the UI waits for an
/// answer. About 2.5 MB, so a slow mobile network has room.
pub(crate) const POST_LOG_TIMEOUT: Duration = Duration::from_secs(300);
/// a read receipt that failed (a weak network) is tried again after these
pub(crate) const MARK_READ_RETRIES: [Duration; 3] =
    [Duration::from_secs(2), Duration::from_secs(5), Duration::from_secs(15)];
/// A single sign-on waits this long for the browser to come back.
pub(crate) const SSO_TIMEOUT: Duration = Duration::from_secs(10 * 60);
/// After a QR code was scanned, the other device answers within seconds;
/// past this its server most likely keeps the answer from arriving (a
/// proxy that compresses the rendezvous weakens its ETag, and the answer
/// is refused with 412: tchncs.de, 2026-11-20)
pub(crate) const QR_CHANNEL_TIMEOUT: Duration = Duration::from_secs(60);
/// A token refresh the server refused is asked again after these waits
/// before the session counts as ended (the first at once).
pub(crate) const SESSION_GONE_WAITS: [Duration; 3] =
    [Duration::from_secs(0), Duration::from_secs(5), Duration::from_secs(30)];
/// Another person's verification request waits this long for their
/// profile name; past it the request goes out with the user ID only.
pub(crate) const VERIFY_NAME_TIMEOUT: Duration = Duration::from_secs(5);
/// A room's state of its members' devices (room_trust) is looked up for
/// rooms up to this many members: every member's devices are read from
/// the crypto store, and a larger room says nothing.
pub(crate) const ROOM_TRUST_MAX_MEMBERS: usize = 200;
/// How room keys are shared, the one place to change it (session.rs).
/// Relaxed (restricted mode off): a send fails rather than reach a person
/// we verified whose identity changed, or a device of theirs they did not
/// verify themselves; everyone else's devices get the keys (the author,
/// 12-07). The SDK's default would be AllDevices.
/// Restricted (0.9.7, MSC4153): only devices their owner cross-signed get
/// keys, the others get m.unverified withheld; a person without
/// cross-signing gets none, and nothing is sent while this device is not
/// verified itself (the send queue's CrossVerificationRequired).
pub(crate) fn room_key_strategy(restricted: bool) -> matrix_sdk_base::crypto::CollectStrategy {
    if restricted {
        matrix_sdk_base::crypto::CollectStrategy::IdentityBasedStrategy
    } else {
        matrix_sdk_base::crypto::CollectStrategy::ErrorOnVerifiedUserProblem
    }
}

/// What a received message's sending device must be to be decrypted.
/// Relaxed: none set, the SDK's default (Untrusted: every message is
/// decrypted, an unsigned device's with a red mark). Restricted (MSC4153):
/// CrossSignedOrLegacy, so a device its owner did not cross-sign is
/// refused (a placeholder line with its cause, serialize.rs), while keys
/// from the backup, an import or a forward ("legacy") still decrypt.
pub(crate) fn decryption_settings(restricted: bool) -> Option<matrix_sdk_base::crypto::DecryptionSettings> {
    restricted.then_some(matrix_sdk_base::crypto::DecryptionSettings {
        sender_device_trust_requirement: matrix_sdk_base::crypto::TrustRequirement::CrossSignedOrLegacy,
    })
}
/// The classic sync's line on what its responses brought comes at most
/// this often (sync.rs `SyncTally`; a sum of what came between).
pub(crate) const CLASSIC_SYNC_TALLY_EVERY: Duration = Duration::from_secs(10);
/// Distinct "message not parsed" lines logged per run at most
/// (serialize.rs `log_unparsed`).
pub(crate) const UNPARSED_LINES_KEPT: usize = 50;
/// A logout waits this long for the server; after it, the phone's side is
/// done anyway (the SDK alone would retry for up to 15 minutes).
pub(crate) const LOGOUT_SERVER_TIMEOUT: Duration = Duration::from_secs(15);
/// A room's send queue switched off by a network error is switched on
/// again after this (sooner when the sync comes back).
pub(crate) const SEND_RETRY_DELAY: Duration = Duration::from_secs(30);
/// How long a request of a logged-in client may go unanswered (the SDK's
/// own is 30 s). Meant for keys/claim and keys/query, which the server
/// answers only after asking the other side's servers: in matrix.org's
/// outage of 2026-11-29 every encrypted send gave up on keys/claim after
/// 30 s. The SDK sets no timeout per key request, so it is the client's
/// default; what passes its own config (the event send, sliding sync,
/// media) keeps the SDK's. Only an unanswered request waits longer.
pub(crate) const REQUEST_TIMEOUT: Duration = Duration::from_secs(60);
/// How long a reply from a notification may take to reach the server
/// before it counts as not sent: inside the 30 s a process woken for it
/// stays (kPushIdleMs), login included (0.8 audit)
pub(crate) const NOTIFICATION_REPLY_WAIT: Duration = Duration::from_secs(20);
/// Timeline changes this close together are sent as one snapshot
/// (rooms and threads).
pub(crate) const TIMELINE_COALESCE: Duration = Duration::from_millis(60);
/// Of the shutdown's budget, at most this (and at most a fifth) is kept
/// for stopping the runtime after the client paused.
pub(crate) const SHUTDOWN_RUNTIME_RESERVE: Duration = Duration::from_millis(500);
/// How much of a quit a running native call may take to leave (review 4).
pub(crate) const RTC_SHUTDOWN: Duration = Duration::from_millis(2_000);
/// How many of the rooms (and threads) that had a timeline lately get
/// their event caches held at shutdown, besides the open ones: those whose
/// timeline went shortly before may still be shrunk from the store.
pub(crate) const TIMELINE_ROOMS_KEPT: usize = 8;
/// How long a call ring lasts when the caller sets no lifetime (MSC4075).
pub(crate) const RING_LIFETIME_DEFAULT_MS: u64 = 30_000;
/// The longest ring lifetime accepted from a caller.
pub(crate) const RING_LIFETIME_MAX_MS: u64 = 120_000;

// Limits

/// Older events fetched per back-pagination, when the UI names no count,
/// and to fill the first screen of a room.
pub(crate) const PAGINATE_DEFAULT: u16 = 30;
/// Events around the target when a room opens at one (a jump to a date).
pub(crate) const FOCUS_CONTEXT: u16 = 40;
/// Older replies fetched when a thread opens.
pub(crate) const THREAD_FILL: u16 = 50;
/// Rounds of THREAD_FILL at most, until the thread's start (its root) is in
/// (a thread of two replies took 4 on the C2: each cached chunk is a round).
pub(crate) const THREAD_FILL_ROUNDS: u32 = 30;
/// How long a kick, ban or unban waits for the member's new state from the
/// sync before the person's info goes out, and how often it looks.
pub(crate) const MODERATE_SETTLE: Duration = Duration::from_secs(5);
pub(crate) const MODERATE_POLL: Duration = Duration::from_millis(200);
/// Events per room kept by the room list (for unread counting).
pub(crate) const ROOM_LIST_TIMELINE_LIMIT: u32 = 20;
/// Rooms asked from the public directory per search.
pub(crate) const SEARCH_ROOMS_LIMIT: u32 = 20;
/// A room tag's name with its "u." at most (the spec's limit for m.tag keys).
pub(crate) const MAX_TAG_BYTES: usize = 255;
/// Names asked at once for the list of who reacted (one message's
/// reactions; a key with more people than that shows the rest by id).
pub(crate) const MEMBER_NAMES_MAX: usize = 500;
/// An invitation's reason in the room list and the inbox, in characters
/// (a stranger's text: a line, not a letter).
pub(crate) const INVITE_REASON_MAX: usize = 200;
/// Search across rooms (message_search.rs): the phone's matches kept per
/// search, the server's asked per page, and the characters of a message's
/// text sent to the page.
pub(crate) const SEARCH_DEVICE_MAX: usize = 300;
/// The events read from the phone's store per search: per room and in all
/// (a room's newest first), so a search's memory stays small whatever the
/// store holds (one chunk of events at a time).
pub(crate) const SEARCH_ROOM_EVENTS: usize = 3000;
pub(crate) const SEARCH_DEVICE_EVENTS: usize = 60000;
pub(crate) const SEARCH_SERVER_PAGE: u32 = 30;
pub(crate) const SEARCH_BODY_CHARS: usize = 2000;
/// People asked from the user directory per search.
pub(crate) const SEARCH_USERS_LIMIT: u64 = 10;
/// Characters of a room's latest message kept for the list (it shows 1 to
/// 3 lines and fades the last).
pub(crate) const PREVIEW_CHARS: usize = 400;
/// A message body up to this many bytes names an exported file.
pub(crate) const MAX_FILENAME_FROM_BODY: usize = 200;
/// Edits of one message asked per page for its edit history, and the
/// pages at most (the page then says that older ones were left out).
pub(crate) const EDIT_HISTORY_PAGE: u32 = 50;
pub(crate) const EDIT_HISTORY_PAGES: u32 = 10;
/// Characters of a room's name in an exported chat's file name.
pub(crate) const CHAT_EXPORT_NAME_CHARS: usize = 60;

// Picture sizes (pixels, square thumbnails asked from the server)

pub(crate) const ROOM_AVATAR_PX: u32 = 192;
pub(crate) const OWN_AVATAR_PX: u32 = 256;
/// A person's picture shown large (avatar_full): the side asked of the
/// server's thumbnailer, scaled (not cropped), sharp on a phone's screen.
pub(crate) const AVATAR_LARGE_PX: u32 = 800;
pub(crate) const MEDIA_THUMB_PX: u32 = 640;
/// Small: a custom emoji is drawn at the height of a line.
pub(crate) const EMOTE_PX: u32 = 96;
/// A custom emoji's file larger than this is not kept: it stays its name
/// (audit FFI-2; the 96 px thumbnail asked for is a few KiB).
pub(crate) const EMOTE_MAX_BYTES: usize = 256 * 1024;
/// Custom emoji downloads at a time (FFI-2).
pub(crate) const EMOTE_FETCHES_AT_ONCE: usize = 4;
/// The height given to custom emoji in sent HTML, for other clients.
pub(crate) const EMOTE_HTML_HEIGHT: u32 = 32;

// The room's media and files (gallery.rs)

/// Events asked per page of the gallery's history (one batch of the
/// event cache's back pagination).
pub(crate) const GALLERY_BATCH_EVENTS: u16 = 50;
/// Batches at most per "media_more": a room of talk may hold no picture in
/// a batch, and the paging stops after these whatever it found.
pub(crate) const GALLERY_PAGE_BATCHES: u32 = 6;
/// A "media_more" stops once this many new pictures, videos and files came.
pub(crate) const GALLERY_PAGE_ITEMS: usize = 30;
/// The gallery lists at most this many (pictures and files together), and
/// asks no further page beyond them.
pub(crate) const GALLERY_MAX_ITEMS: usize = 1000;

/// A gallery message (MSC4274) with more items than this is shown as its
/// text, not as a grid (each item is one picture to fetch and draw); and
/// one sent from here has at most this many (the pickers' choice is split).
pub(crate) const GALLERY_MESSAGE_MAX_ITEMS: usize = 20;

/// How long send_gallery waits for its items' send_file commands (which
/// run beside it, each preparing a picture or video) before it sends what
/// has come.
pub(crate) const GALLERY_WAIT: std::time::Duration = std::time::Duration::from_secs(120);

// A room's poll history (polls.rs); its pages are of the gallery's size
// (GALLERY_BATCH_EVENTS)

/// Batches at most per "polls_more": polls are rare, so a page looks
/// further than the gallery's before it stops.
pub(crate) const POLLS_PAGE_BATCHES: u32 = 10;
/// A "polls_more" stops once this many new polls came.
pub(crate) const POLLS_PAGE_ITEMS: usize = 10;
/// The history lists at most this many polls, and asks no further page.
pub(crate) const POLLS_MAX_ITEMS: usize = 500;

// Link previews (link_preview.rs)

/// A link longer than this is not previewed.
pub(crate) const PREVIEW_URL_MAX: usize = 2048;
/// A preview's title is cut to this many characters.
pub(crate) const PREVIEW_TITLE_CHARS: usize = 160;
/// The small picture of a preview: the side of the thumbnail asked for.
pub(crate) const PREVIEW_IMAGE_PX: u32 = 128;
/// A preview's picture larger than this is not kept (the card shows none).
pub(crate) const PREVIEW_IMAGE_MAX_BYTES: usize = 256 * 1024;
/// Previews (and their pictures) asked from the server at a time.
pub(crate) const PREVIEW_FETCHES_AT_ONCE: usize = 2;
/// Previews kept in memory per account, answers without one included.
pub(crate) const PREVIEW_CACHE: usize = 300;

// Power levels (Synapse's defaults, as Element sends them)

pub(crate) const POWER_MOD: i64 = 50;
pub(crate) const POWER_ADMIN: i64 = 100;
/// a join older than this is history (the first sync brings old ones), not news
pub(crate) const JOIN_NOTIFY_MAX_AGE: Duration = Duration::from_secs(600);

// Runtime

/// Tokio worker threads: one runtime per process, so these serve every
/// account at once.
pub(crate) const WORKER_THREADS: usize = 2;
/// Blocking threads at most (store calls, file work, and DNS lookups:
/// reqwest resolves on this pool, so a hung lookup on a bad network must
/// not starve the stores; 32 leaves room for that), and how long an idle
/// one is kept: tokio's 512 and 10 s made threads again after every pause.
pub(crate) const MAX_BLOCKING_THREADS: usize = 32;
pub(crate) const BLOCKING_KEEP_ALIVE: Duration = Duration::from_secs(60);
/// Connections per database: the SDK keeps one of them for writing, so
/// this leaves two readers (the room list reads several rows at once).
pub(crate) const STORE_POOL_SIZE: usize = 3;

// Files and directories in the data directory

pub(crate) const SESSION_FILE: &str = "session.json";
/// Who was logged in and on which device, after the server ended a session.
pub(crate) const RELOGIN_FILE: &str = "relogin.json";
pub(crate) const DEVICE_ID_FILE: &str = "device_id";
/// The matrix-sdk sqlite store.
pub(crate) const STORE_DIR: &str = "store";
/// the SDK's crypto database in the store, and the key its to-device
/// position has there (matrix-sdk-sqlite 0.20.0, crypto_store.rs)
pub(crate) const CRYPTO_DB: &str = "matrix-sdk-crypto.sqlite3";
pub(crate) const NEXT_BATCH_TOKEN_KEY: &str = "next_batch_token";
/// Marks a store that was made with a passphrase.
pub(crate) const ENCRYPTED_MARKER: &str = "rustrx-encrypted";
/// The SDK's other databases in the store (matrix-sdk-sqlite 0.20.0,
/// event_cache_store.rs and media_store.rs; the state store's name is
/// matrix_sdk::STATE_STORE_DATABASE_NAME).
pub(crate) const EVENT_CACHE_DB: &str = "matrix-sdk-event-cache.sqlite3";
pub(crate) const MEDIA_DB: &str = "matrix-sdk-media.sqlite3";
/// Before a database's file name: that database's cipher is wrapped under
/// the key itself (HKDF), no longer under its PBKDF2 (session.rs, CB3).
/// Its own file, never a line in ENCRYPTED_MARKER: builds before 0.8.2
/// remove the store when that file is not the bare fingerprint.
pub(crate) const KEY_BASED_MARKER: &str = "rustrx-key-based-";
/// The key's fingerprint in a stable form (FNV-1a, session.rs), beside
/// ENCRYPTED_MARKER, whose std hash may change with the toolchain.
pub(crate) const KEY_FINGERPRINT_FILE: &str = "rustrx-key-fingerprint";
/// The SDK's media cache (the media database) at most this big; uploads
/// waiting in the send queue are not counted and never removed. (Rustrx's
/// own copies in media/ have their limit in media_cache.rs.)
pub(crate) const SDK_MEDIA_CACHE_MAX_BYTES: u64 = 100 * 1024 * 1024;
pub(crate) const MEDIA_DIR: &str = "media";
/// Inside MEDIA_DIR.
pub(crate) const EMOTE_DIR: &str = "emotes";
pub(crate) const AVATAR_DIR: &str = "avatars";
/// The app's folder of files prepared for sending (Keys::kOutgoingDir,
/// in its cache): the only place whose files a command may delete after
/// the upload (audit FFI-9).
pub(crate) const OUTGOING_DIR: &str = "outgoing";
/// The own picture, inside AVATAR_DIR beside the rooms'.
pub(crate) const OWN_AVATAR_FILE: &str = "_own.img";

/// Removing a person's recent messages: how far back to look, how many of
/// theirs at most, and the pause between two (the server limits the rate).
pub(crate) const REDACT_RECENT_SCAN: u32 = 200;
pub(crate) const REDACT_RECENT_MAX: usize = 100;
pub(crate) const REDACT_RECENT_PACE_MS: u64 = 300;
/// A role or permission given across a space's rooms: the pause between
/// two rooms' power level events (the server limits the rate).
pub(crate) const SPACE_LEVELS_PACE: std::time::Duration = std::time::Duration::from_millis(300);
/// Deleting one's own messages after a while (auto_delete.rs): the first
/// pass this long after the start (not in its busiest minutes), then one
/// every 20 minutes (nheko's pace), a room's history read this many events
/// a page (one's own only; the server filters), one deletion every
/// AUTO_DELETE_PACE_S, slow enough to leave the server's rate limit to the
/// user's own sends.
pub(crate) const AUTO_DELETE_FIRST_S: u64 = 120;
pub(crate) const AUTO_DELETE_PACE_S: u64 = 2;
pub(crate) const AUTO_DELETE_EVERY_S: u64 = 20 * 60;
pub(crate) const AUTO_DELETE_PAGE: u32 = 100;
/// Saving received media by itself (auto_save.rs): files fetched at once,
/// and the event ids of saved ones remembered (none is saved twice).
pub(crate) const AUTO_SAVE_FETCHES_AT_ONCE: usize = 2;
pub(crate) const AUTO_SAVED_KEPT: usize = 500;
/// A message decrypted after the sync that brought it (its keys came
/// later) is saved only when it was sent at most this long before: a key
/// backup opened on a new login decrypts months of history at once.
pub(crate) const AUTO_SAVE_LATE_WINDOW_MS: u64 = 24 * 60 * 60 * 1000;
/// A room setting this device sent is shown over the room's own state
/// until the sync brings it, at most this long (moderation.rs, Sent).
pub(crate) const SENT_OVERLAY_MAX: Duration = Duration::from_secs(120);

#[cfg(test)]
mod restricted_tests {
    use super::*;
    use matrix_sdk_base::crypto::{CollectStrategy, TrustRequirement};

    /// Relaxed keeps the strategy of 0.9.2 and the SDK's decryption
    /// default (nothing set); restricted shares by cross-signing and
    /// decrypts only cross-signed or legacy senders (0.9.7, MSC4153).
    /// Planted-bug: the two strategies swapped; restricted with
    /// CrossSigned (backup history lost); relaxed with a requirement set.
    #[test]
    fn restricted_mode_picks_strategy_and_decryption() {
        assert_eq!(room_key_strategy(false), CollectStrategy::ErrorOnVerifiedUserProblem);
        assert_eq!(room_key_strategy(true), CollectStrategy::IdentityBasedStrategy);
        assert!(decryption_settings(false).is_none());
        let strict = decryption_settings(true).expect("restricted sets a requirement");
        assert!(matches!(strict.sender_device_trust_requirement, TrustRequirement::CrossSignedOrLegacy));
    }
}
