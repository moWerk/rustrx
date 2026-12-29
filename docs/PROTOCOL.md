# The core protocol

Rustrx is two halves: the Rust core (`core/`, matrix-rust-sdk) and the Qt/QML
UI. They talk through C functions (`src/rustrx_core.h`) and JSON:

- `rustrx_version()`: the core's version.
- `rustrx_set_restricted(on)`: restricted mode (0.9.7, MSC4153) for the
  whole process, before `rustrx_start`, in every process (the app, the
  stand-in, a push wake): the first client is built with it. Changed while
  running by `set_restricted_mode`.
- `rustrx_set_store_key(key)`: the store's key from sailfish-secrets, once,
  before `rustrx_start`. It is the store's passphrase and seals
  `session.json` (the access and refresh tokens); without it both stay
  unencrypted.
- `rustrx_start(data_dir, callback, ctx)`: once per account; the first one
  makes the process's runtime, which every account's core shares.
- `rustrx_command(json)`: one command object, `{"cmd": "...", ...}`.
- The callback given to `rustrx_start`: one event object per call,
  `{"ev": "...", ...}`, on a core thread; the bridge (`src/Rustrx.cpp`)
  hands it to the GUI thread.
- `rustrx_stop()`: no event reaches the callback afterwards.
- `rustrx_shutdown(timeout_ms)`: at the process's end, within the time
  given: running commands are aborted, the session is saved, the client's
  stores close and the shared runtime's threads stop. No command runs
  afterwards, and no `rustrx_start` succeeds.

**Version 3** (since 0.8.2: a timeline, and the room list, go out as their order plus only the changed items or rooms; version 2, since 0.4.7, was one name per concept). The core sends `"proto": 3` with `ready` and `logged_in`
(`PROTO` in `core/src/consts.rs`); the bridge warns in the log when it expects
another (`kProto` in `src/Keys.h`). Both halves ship in one package, so a
mismatch means a build mix-up, not an upgrade path.

The command list below is the enum in `core/src/protocol.rs`, which is the
source of truth: a command whose fields do not match it fails before anything
runs, and the error event carries serde's message (`missing field "body"`).
Fields marked `?` may be absent or `null`; unknown extra fields are ignored.

## Commands

### Session
| cmd | fields | answered by |
|---|---|---|
| `probe_server` | `user?`, `homeserver?` | `server_info` |
| `login_password` | `user`, `password`, `homeserver?` | `logged_in` or `login_error` |
| `login_sso` | `user?`, `homeserver?`, `idp?`, `done_page?` (the text the browser shows once it came back, the UI's translation; absent, an English one) | `open_url`, then `logged_in` or `login_error` (after 10 minutes without the browser coming back, too) |
| `login_oauth` | `user?`, `homeserver?`, `signup?` (make an account first), `done_page?` (as for `login_sso`) | `open_url` (the account service's page), then `logged_in` or `login_error` (also after 10 minutes) |
| `login_qr` | `user?`, `homeserver?` | `qr_login` (`state`: `qr` with `width` and `modules` ("1" dark, row by row), `scanned`, `waiting` with `user_code`, `syncing`, `done`), then `logged_in` or `login_error` |
| `qr_check_code` | `code` (the two digits the other device shows) | |
| `qr_scanned` | `data` (base64 of the bytes the camera read, `rustrx_decode_qr`) | logged out: `qr_login` (`state`: `connecting`, `check` with `check_code` to type on the other device, `waiting`, `syncing`, `done`), then `logged_in` or `login_error`; logged in: `qr_grant` (`connecting`, `check` with `check_code`, then as `grant_qr` from `consent`); no answer from the other device within a minute: `login_error` or `qr_grant` `error`; a code of the other kind or none: `qr_login`/`qr_grant` `refused` with `reason` (`not_login`, `logged_in_code`, `new_device_code`) |
| `grant_qr` | | `qr_grant` (`state`: `qr` with `width` and `modules`, `scanned` (type the new device's two digits: `qr_check_code`), `consent` (with `open_url`: the account service asks in the browser), `syncing`, `done`, `error` with `message`) |
| `login_cancel` | | `login_error` of the waiting `login_sso`, `login_oauth` or a scanned QR login; `qr_grant` `error` of a waiting grant |
| `register_start` | `homeserver`, `username` (without @ and server), `password` | `register_step` for each step the server asks for; once the account is made (with `inhibit_login`, on a client without a store), the ordinary password login: `logged_in` or `login_error`. Servers with an account service sign up through `login_oauth` with `signup` |
| `register_continue` | `token?` (step `token`), `accept?` (step `terms`), neither after the step `browser` | `register_step` or the login, as `register_start` |
| `register_cancel` | | nothing; the registration's password is dropped |
| `password_reset_start` | `user?`, `homeserver?`, `email?` (classic servers) | `password_reset` |
| `password_reset` | `password`, `logout_devices?` (default true) | `password_reset` (`done`, `not_confirmed`, `error`) |
| `restore` | | `ready` (as at start); the saved session opened again after the store key arrived late (`rustrx_set_store_key` first); ignored while logged in |
| `set_classic_sync` | `classic` (true: the classic /sync; false: the server's choice, sliding sync where advertised) | the session stops and is restored with it: `logged_in` (its `sliding_sync`), then `rooms`; for servers whose sliding sync sends only part of the rooms |
| `set_restricted_mode` | `on` (restricted mode for the whole app; the app sends it to every account's core) | refused with `error` for on while this account's store is not encrypted; else, logged in and built with the other mode, the session stops, the event cache is emptied (what it kept was decrypted under the other mode) and the session is restored: `logged_in`, `rooms`; then `restricted_mode`. Restricted: room keys only to devices their owner cross-signed (`IdentityBasedStrategy`), messages only from such devices or legacy sessions (`CrossSignedOrLegacy`), `send_anyway` and `call_start` in a room that is or may be encrypted refused, `url_preview` never in such a room, no received file saved by itself, plain http refused at login also on the home network, and a message into an encrypted room refused while someone there has a changed identity not accepted (`send_held`, then `error`) |
| `sync_pause` | — | the app is in the background and push brings the messages: the sync service stops, unless a call, a live location share this phone runs or a message on its way out needs it (sliding sync only); answered by `sync_paused` |
| `sync_resume` | — | the sync service again after `sync_pause` (the app in front, a push, the safety check); answered by `sync_paused` with `paused` false |
| `logout` | | `logged_out` |

### The open room
| cmd | fields | answered by |
|---|---|---|
| `open_room` | `room_id`, `hide_changes?` (false; true leaves joins, leaves, invitations, profile changes and the room's name, picture and topic out of the timeline, kicks and bans stay), `hide?` (some of those only, by kind: `joins` (joins and leaves), `invites` (invitations and their answers), `knocks`, `profiles` (name and picture changes), `room` (the room's name, picture and topic); unknown kinds are left out; `hide_changes` true is all of them), `at_event?` (the history around that event instead of the newest messages, a jump to a date: no receipts tracked, newer messages by `paginate_forward`; a new `open_room` without it is the live room again) | `draft`, then `timeline` (repeatedly), `first_page`, `typing`; `room_settings` again whenever a power levels event of the room comes in |
| `save_draft` | `room_id`, `text` ("" removes it; kept in the encrypted store), `thread_root?` (a thread's draft) | |
| `close_room` | | |
| `paginate_back` | `room_id`, `count?` (30) | `paginated` |
| `paginate_forward` | `room_id`, `count?` (30; newer history of a room opened `at_event`) | `paginated_forward` |
| `event_at_time` | `room_id`, `ts` (ms; the start of a day) | `event_at_time` (the server's /timestamp_to_event, MSC3030: the first event at or after `ts`; one in a thread is passed over for the last event before `ts`, so the room's own timeline opens around it) |
| `search_back` | `room_id` (the open room), `until` (ms; the picked day's local start), `ask` (a number naming this run) | `search_back` after each page, then `search_back` with `done`; the open room's timeline paged back (pages of 50, 250 ms apart) until a message older than `until` is loaded, the room's start (then `paginated` with `at_start` too), 5000 timeline items, or ten pages in a row that load nothing; the rows reach the UI as `timeline` events, so the in-room search sees them as they come. What is loaded already is not asked for again: a run to a date the timeline reaches loads no page. A newer run ends the older one |
| `search_back_stop` | `ask` | the run `ask` ends before its next page: its `search_back` with `done` and `end` `stopped`; what came stays in the timeline |
| `timeline_resync` | `room_id`, `thread_root?` (the open thread's) | the next `timeline` (`thread_timeline`) is `full`; the UI asks when an event skips one of its stream or names an id it does not have |
| `send_text` | `room_id`, `body`, `reply_to?`, `markdown?` (true), `emotes?` (shortcode → mxc: custom emoji in the HTML), `thread_root?`, `emote?` (an m.emote, as /me sends), `notice?` (an m.notice, as /notice sends: everything else as for a text; `emote` wins over it; an edit of a notice keeps it one), `mentions?` (`{user_id, name}`: the names become pills, m.mentions; "@room" in the body mentions the room), `rooms?` (`{room_id, name}`, rooms of this account picked with #: the first place each name is written outside a link becomes a link to the room's matrix.to permalink, its alias else its id with via; no m.mentions; a room not found stays text), `effect?` (a chat effect's msgtype, one of Element's six: `nic.custom.confetti`, `nic.custom.fireworks`, `io.element.effect.rainfall`, `io.element.effect.snowfall`, `io.element.effects.space_invaders`, `io.element.effect.hearts`; the message is then `{msgtype, body}` with the body plain, into the room (a reply with `reply_to`), the other options unused, as Element sends it; any other msgtype is refused with `error`) | `timeline` |
| `notification_reply` | `room_id`, `body` (typed into a notification) | `reply_sent` once the server took it; `reply_failed` when it refused it, gave no answer within 20 seconds or anything failed before (never `error`): the message is taken back out of the queue and its text added to the room's draft (`draft`) |
| `send_sticker` | `room_id`, `mxc`, `body`, `info?`, `thread_root?` | `timeline` |
| `send_location` | `room_id`, `latitude`, `longitude` (degrees), `accuracy?` (metres), `body` (the text for clients without maps; when empty "Location: " and the coordinates, e.g. "Location: 51.198100, 6.685040"), `thread_root?` | `timeline` (an m.location of the sender's own place, m.self) |
| `live_location_start` | `room_id`, `duration_ms` (1 minute to 8 hours) | `live_location` (`live` true, `until`): our beacon_info (MSC3489/MSC3672), live, sent as the room's state for our user; a share of ours there before is replaced. Refused (`error`) by a room whose power levels keep us from that state event: checked before sending against the stored power levels (message `live location: not allowed in this room`), else the server's M_FORBIDDEN |
| `live_location_beacon` | `room_id`, `latitude`, `longitude` (degrees), `accuracy?` (metres), `fixed_at?` (when the fix was made, ms since the epoch: the beacon's time; the time of sending when missing or in the future) | `live_location`, never `error`: `sent` true or false (a beacon event related to the share's beacon_info, through the room, not the timeline's send queue; never logged); or `live` false when the share is over: its time is up (the stop is sent, `reason` `ended`), the room's own beacon_info of ours is newer or stopped (another device, `elsewhere`), or this process started none there (`none`) |
| `live_location_stop` | `room_id` | `live_location` (`live` false, `reason` `stopped`): the share's beacon_info again with live false (other clients match it to the start by its fields); a share an earlier run started is stopped through the room's state (one this phone kept, with its own content, unless the room's beacon_info shows it over or replaced: then `reason` `ended` or `elsewhere` and nothing is sent). A stop the server refused keeps the share (`error`). The core also stops every share at quit and at logout |
| `open_thread` | `room_id`, `thread_root` | `draft` (with `thread_root`), then `thread_timeline` (live until `close_thread`) |
| `close_thread` | | |
| `retry_send` | `room_id`, `txn_id` (a message the server did not take) | `timeline` |
| `send_file` | `room_id`, `path`, `mime?`, `caption?`, `w?`, `h?`, `thumb_path?`, `thumb_w?`, `thumb_h?`, `blurhash?` (a picture's or video's, MSC2448, made from the thumbnail; an invalid one is dropped), `voice?`, `duration_ms?` (a voice message's or a video's length), `thread_root?`, `spoiler?` (a picture or video covered until tapped: `page.codeberg.everypizza.msc4193.spoiler: true` in the content, as Cinny sends it; ignored for other files), `reply_to?` (an answer to that message: a voice message recorded while replying), `gallery?` (a picture or video kept as an item of the gallery message of this id, MSC4274, until `send_gallery`; at most 20 per gallery; anything else goes as a message of its own), `gallery_index?` (its place in that gallery) | `timeline` |
| `send_gallery` | `room_id`, `gallery` (the id the items came under), `caption?`, `thread_root?`, `count?` (how many items were sent for it: commands run side by side, so it waits until that many have come, prepared or failed, at most two minutes; a failed one is left out) (the items, in their `gallery_index` order, as one gallery message, `dm.filament.gallery`, with the caption; one item alone goes as a picture or video of its own; none: an error) | `timeline` |
| `react` | `room_id`, `event_id`, `key` (toggles; on a state row of the open room too: sent to the room, or our own reaction there redacted) | `timeline` |
| `redact` | `room_id`, `event_id?` or `txn_id?` (discards a local echo), `reason?` | `timeline` |
| `edit` | `room_id`, `event_id?` or `txn_id?`, `body`, `emotes?`, `mentions?`, `rooms?` (as for `send_text`; the message's own pills, room links and custom emoji stay where the new body still has the name or shortcode; a sent picture, video, audio or file gets the body as its new caption, its file staying as it is) | `timeline` |
| `forward` | `room_id`, `event_id` (a message of this account), `to_room` (a joined room of the same account) | `forwarded`; the content as it reads now (its latest edit), without reply, thread or mentions; a file's or picture's address and key travel in it, nothing is uploaded again, except from an encrypted room into an unencrypted one: a file, picture, video, audio or sticker that carries its key is uploaded anew unencrypted (`forward_copy`), and a location goes without its map picture, so no key enters that room; polls, live locations, removed and unreadable messages are refused (`error`) |
| `poll_vote` | `room_id`, `event_id`, `answers` (answer ids) | `timeline` |
| `poll_start` | `room_id`, `question`, `answers` (texts; trimmed, empty ones left out, 2 to 20), `multiple` (each voter may pick up to all answers, else one), `disclosed` (votes shown while open, else once ended) | `timeline` (through the send queue, a local echo first); `error` for fewer than two answers or more than 20, or no question |
| `poll_end` | `room_id`, `event_id` (one of our own open polls in the loaded timeline) | `timeline`; others' polls, ended ones and other messages are refused (`error`) |
| `poll_edit` | `room_id`, `event_id` (one of our own polls in the loaded timeline, open and without votes), `question`, `answers`, `multiple`, `disclosed` (as `poll_start`) | `timeline` (an edit, m.replace, with the new question and answers; answer ids from "1" again); others' polls, ones with votes or ended, and other messages are refused (`error`) |
| `report` | `room_id`, `event_id`, `reason?` | |
| `mark_read` | `room_id`, `private?` (a private receipt), `marker?` (default true; false leaves the fully-read marker), `event_id?` (read up to this message, never backwards; without it the whole room); clears `marked_unread` | `rooms` |
| `mark_unread` | `room_id` (m.marked_unread, until a receipt or `mark_read` clears it) | `rooms` (`marked_unread`) |
| `typing` | `room_id`, `typing?` | |
| `set_presence` | `presence` (`online`, `unavailable`, `offline`; offline is set at every login, before the first sync), `status_msg?` (absent keeps the server's, `""` removes it; one line, at most 200 characters), `immediate?` (true; false changes only what later sync requests carry, the status message untouched) | `presence` (one's own, when immediate) |
| `get_presence` | `user_id` | `presence` (sliding sync brings none; the classic sync sends changes by itself) |
| `get_media` | `room_id`, `event_id`, `thumb?`, `dest_dir?` (a copy for other apps: the UI's staging folder, from where `place_saved` puts it into the folder for its kind), `index?` (that item of a `gallery` row: fetched, cached and exported as that picture or video alone) | `media` |
| `place_saved` | `path` (a staged file: in a folder of its own under the staging folder `auto_save_config` named), `dest_dir`, `event_id`, `auto?` (a new file in `dest_dir` under the staged name or, taken, with the event id before it, then numbered; a taken name that holds the same bytes, a regular file, is answered instead of a new copy; the staged copy goes either way, auto_save.rs; `auto`: one saved by itself, whose failure is only logged) | `media_placed` |
| `fetch_emote` | `mxc` (a custom emoji's address) | `emote`; none for one over 256 KiB or not a JPEG, PNG, GIF or WebP (it stays its name) |
| `url_preview` | `room_id`, `link` (an http(s) address from a message, at most 2048 bytes), `mode` (the setting: `off`, `unencrypted`, `everywhere`) | `url_preview`; nothing where `mode` does not allow it in this room (`unencrypted`: only a room known to be unencrypted; in restricted mode `everywhere` counts as `unencrypted`). The server's `preview_url` (authenticated media, Matrix 1.11; the SDK falls back to media/v3 on older servers) fetches the page. The link is never logged |
| `image_packs` | `room_id` | `image_packs`; a second one later when the kept packs, asked again in the background, changed. Both names are read: `im.ponies.room_emotes` and `m.room.image_pack` (state), `im.ponies.emote_rooms` and `m.image_pack.rooms` (the enabled lists, each naming packs of its own type), `im.ponies.user_emotes` (the own pack; the spec has no stable one) |
| `room_preview` | `room_or_alias`, `via?` | `room_preview` |
| `knock` | `room_or_alias`, `reason?`, `via?` | `knocked` |
| `knock_withdraw` | `room_id` (one's own request to join taken back: a plain leave of the knocked room; refused for a room the store has in another state) | `knock_withdrawn` |
| `room_link` | `room_id` | `room_link` |
| `set_join_rule` | `room_id`, `rule` (invite, knock, public, restricted, knock_restricted), `allow?` (for the last two: the space ids whose members may join; absent: the rule's list now, else the room's spaces; other kinds of entries are kept) | `join_allow`, `rooms` |
| `space_open` / `space_close` | `space_id` | `space_rooms` (live until closed) |
| `space_add_child` / `space_remove_child` | `space_id`, `room_id` | `space_rooms` |
| `space_leave` | `space_id`, `with_rooms?` | `rooms` |
| `knock_answer` | `room_id`, `user_id`, `accept`, `ban?`, `reason?` | `knock_requests` |
| `knock_seen` | `room_id`, `user_ids` | `knock_requests` |
| `add_user_emote` | `shortcode` (kept to the spec's grammar: letters, digits, `-`, `_`, at most 100 bytes; `emoji` where nothing of it is left), `mxc`, `room_id?`, `state_key?`, `pack_type?` (a room's pack, which the user may change; without `room_id` one's own pack, made by its first picture; `state_key` or a room pack type without `room_id` is refused, never taken as the own pack) | `emote_added`, `pack_changed`; the same picture already in the pack keeps its name, usage and text |
| `add_user_emote_file` | `shortcode`, `path` (a picture the UI prepared in its outgoing folder, at most 256 KiB, removed after the upload), `w?`, `h?`, `room_id?`, `state_key?`, `pack_type?` (as `add_user_emote`) | `emote_added`, `pack_changed` (uploaded unencrypted, as every pack image) |
| `pack_list` | | `pack_list` (the pack editor; the enabled lists and the own pack are asked of the server) |
| `pack_create` | `name`, `room_id?` (a room where the user may send `im.ponies.room_emotes`; without it one's own pack, refused where one exists) | `pack_changed`; a room pack is written as `im.ponies.room_emotes`, its state key from the name (the shortcode grammar, lower case, a number added when a pack of either type has it) |
| `pack_edit` | `op` (`rename_pack` with `to`, an empty one removes the name; `rename_image` with `shortcode`, `to`, refused when taken or not in the grammar; `remove_image` with `shortcode`; `usage` with `shortcode`, `emoticon`, `sticker`, at least one true), `room_id?`, `state_key?`, `pack_type?` (the pack, as `add_user_emote`) | `pack_changed` |
| `pack_remove` | `room_id?`, `state_key?`, `pack_type?` (the pack: its content becomes `{}`; a room's is also taken out of the enabled list of its type) | `pack_changed` (`exists` false), `pack_enabled` for a room's |
| `pack_enable` | `room_id`, `state_key`, `pack_type` (`im.ponies.room_emotes` goes into `im.ponies.emote_rooms`, `m.room.image_pack` into `m.image_pack.rooms`), `enabled` | `pack_enabled` |

Every pack write (`add_user_emote*`, `pack_*`) runs under one lock: the newest content is read from the server (the account data, or the room's state event; only a 404 counts as none), changed in the one field it is about, every other field kept (on the content, the `pack` object and the images; other entries of an enabled list keep their inner objects), and written back to the type it was read from. A room pack is written only where the power levels let the user send that state event.
| `event_source` | `room_id`, `event_id` | `event_source` |
| `edit_history` | `room_id`, `event_id` (a loaded message) | `edit_history`; the edits are asked of the server (relations of type `m.replace`, up to 10 pages of 50) |
| `thread_list` | `room_id` | `thread_list` (live until `close_thread_list`) |
| `close_thread_list` | | |
| `mark_thread_read` | `private?` (a private receipt; the open thread) | |
| `open_media` | `room_id` | `room_media` (live until `close_media`); the first page of older ones is asked at once. One room at a time |
| `media_more` | `room_id` (the open one) | `room_media` with `loading`, then the list; back pagination until 30 more came, the room's start or 6 batches of 50 events, none past 1000 in the lists. It pages the room's shared event cache: the open room's `timeline` grows with it |
| `close_media` | | |
| `open_polls` | `room_id` | `room_polls` (live until `close_polls`); the first page of older ones is asked at once. One room at a time |
| `polls_more` | `room_id` (the open one) | `room_polls` with `loading`, then the list; back pagination until 10 more polls came, the room's start or 10 batches of 50 events, none past 500. It pages the room's shared event cache, as `media_more` |
| `close_polls` | | |

### Rooms
| cmd | fields | answered by |
|---|---|---|
| `get_notification_mode` | `room_id` | `notification_mode` |
| `set_notification_mode` | `room_id`, `mode` (`all`, `mentions`, `mute`, other: the account's default) | `notification_mode` |
| `set_account_notifications` | `enabled` (false: the server's master rule on, nothing notifies) | `account_notifications` |
| `set_default_notification_mode` | `kind` (`dm`, `group`), `mode` (`all`, `mentions`; encrypted and unencrypted rooms alike) | `account_notifications` |
| `set_push_rule` | `rule` (`room_mention`: .m.rule.is_room_mention, `invites`: .m.rule.invite_for_me, `calls`: .m.rule.call, `user_mention`: .m.rule.is_user_mention, `display_name`: .m.rule.contains_display_name, `user_name`: .m.rule.contains_user_name (a content rule), `bot_notices`: .m.rule.suppress_notices turned round, `enabled` true turns that rule off), `enabled` | `account_notifications` |
| `add_keyword` / `remove_keyword` | `keyword` (a content push rule; trimmed, never empty) | `account_notifications` |
| `set_rule_enabled` | `kind` (override, content, room, sender, underride), `rule_id`, `enabled` (the rule's own state: the master rule on silences everything) | `account_notifications` |
| `set_favourite` / `set_low_priority` | `room_id`, `value?` (true) | `rooms` |
| `set_is_direct` | `room_id`, `value?` (true; the account's m.direct; marking only in a joined room with one other member, unmarking any time) | `rooms` once the sync brings it |
| `set_room_tag` | `room_id`, `tag` (the name without "u."; trimmed, not empty, at most 253 bytes), `value?` (true; false takes it off) | `rooms` (the row's `tags`, once synced); `error` on a bad name |
| `get_room_ring` / `set_room_ring` | `room_id` / `room_id`, `value` ("Ring me in this room": whether a call there rings; kept on this device, call.rs) | `room_ring` |
| `auto_save_config` | `on`, `since` (ms), `autoload` (`always`, `private`, `never`), `max_bytes`, `staging_dir` ("Save received media" and when it went on, the media autoload setting, the largest file saved, the UI's private staging folder; per login, nothing is saved before it came, auto_save.rs) | none |
| `get_auto_save` / `set_auto_save` | `room_id` / `room_id`, `mode` (`default`, `save`, `never`: a room's own choice for saving received media, from now on; kept on this device) | `auto_save` |
| `auto_save_loaded` | `room_id`, `event_id` (the user loaded a file the media autoload setting held back: saved now where the choice says so) | `auto_saved` or none |
| `get_auto_delete` / `set_auto_delete` | `room_id` / `room_id`, `after` (`off`, `day`, `week`, `month`: one's own messages in the room deleted that long after they were sent, the earlier ones too; kept on this device and done only while the core runs, auto_delete.rs) | `auto_delete` |
| `join_room` / `leave_room` | `room_id` | `rooms` |
| `left_rooms` | | `left_rooms` |
| `forget_room` | `room_id` (a left room: the Matrix forget, it goes from the store too) | `forgotten`, then `left_rooms` |
| `forget_rooms` | `room_ids` (left rooms, forgotten one after the other; one not left is skipped, one that fails does not stop the rest) | `forgotten` for each, `left_rooms` once, then an error naming how many failed |
| `decline_and_block` | `room_id` (an invitation: declined, and its sender as the invitation names them ignored) | `ignored_users` |
| `join_by_id_or_alias` | `room_or_alias`, `via?` | `joined` |
| `post_log` | `target` (a room id or alias), `path` (the anonymised debug log, a text file), `caption?` (the user's note) | `log_posted`; joined first where the account is no member (without `joined`), the file read first (nothing is joined for a file that cannot go), then sent as an `m.file` (text/plain) with the note as its caption, awaited rather than through the send queue and given up after 5 minutes (`upload: timed out`); an `error`'s message begins with `joining:` or `upload:` |
| `create_dm` | `user_id`, `encrypted?` (true; false: an unencrypted direct chat with them, else a new one without encryption, never an encrypted one) | `dm_ready` |
| `create_room` | `name?`, `topic?`, `public?`, `alias?`, `encrypted?` (not public), `space?` (a space instead of a room), `parent?` (the space it goes into), `join_rule?` (invite, knock, public, restricted), `federate?` (true; false: m.federate false, only the own server's people may ever join), `call_room?` (false; true: a call room, Element's video room: the creation's `type` `org.matrix.msc3417.call`, widgets for admins only; not with `space`) | `joined` |
| `room_members` | `room_id` | `members` |
| `set_room_name` / `set_room_topic` | `room_id`, `name` / `topic` | `rooms` |
| `invite` | `room_id`, `user_id`, `reason?` (shown with the invitation; refused where the invitation hands over the keys of earlier messages: encrypted with the history shared or world readable, since the SDK's invite takes no reason), `check?` (false; true: the person's profile is looked up first, and none found answers `invite_unknown` instead of inviting) | `invite_unknown` |
| `search` | `term` | `search_results` |
| `search_rooms` | `term` (blank: the directory's biggest rooms, to look through), `server?` (a server's public directory; the own one without, or blank; a name that is no server name is an `error`, and so is a named server's directory that could not be searched) | `room_search_results` |
| `search_messages` | `term`, `ask` (a number the answers carry), `next_batch?` (the server's next page only) | `message_search` (from the phone, then with the server; never `error`) |
| `search_index` | `backfill?` (bool: the search index's backfill on or off for this account, kept in its store; none: unchanged) | `storage` |
| `set_room_avatar` | `room_id`, `path`, `w?`, `h?` (a prepared picture) | `rooms` (through the sync) |
| `own_room_profile` | `room_id` | `own_room_profile` |
| `set_own_room_name` | `room_id`, `name` (one's name in this room only, the own member event; blank: the profile's name again) | `own_room_profile` |
| `set_own_room_avatar` | `room_id`, `path?` (a prepared picture for this room only; none: the profile's picture again) | `own_room_profile` |
| `refresh_rooms` | | `rooms`, built anew and full (for tests: `tools/test/dev.sh`) |
| `rooms_resync` | | `rooms`, full (the UI lost track of the list's stream: see "Room list events") |

### Encryption
| cmd | fields | answered by |
|---|---|---|
| `verification_request_self` | | `verification` |
| `verify_user` | `user_id` (someone else, in a direct chat) | `verification` |
| `verification_accept`, `verification_start_sas`, `verification_cancel` | `flow_id` | `verification`, `sas` |
| `verification_confirm`, `verification_mismatch` | `flow_id` | `sas`, `verification_state` |
| `verification_show_qr` | `flow_id` (a request in `ready` whose `qr_show` is true) | `qr_verification` (`shown`), or `error` when no code can be made |
| `verification_scan_qr` | `flow_id`, `data` (base64 of the code's bytes, from the camera; a code of another flow or not a verification code is an `error`) | `qr_verification` (`reciprocated`) |
| `verification_qr_confirm` | `flow_id` (the other device scanned this one's code and says so) | `qr_verification`, `verification` (`done`) |
| `identity_pin` | `user_id`, `room_id?` (their changed identity accepted: the room's warning goes) | `user_info`, `identity_warnings` |
| `identity_withdraw` | `user_id`, `room_id?` (our verification of them taken back after their identity changed) | `user_info`, `identity_warnings` |
| `room_trust` | `room_id` | `room_trust` |
| `verify_device` | `user_id` (someone else), `device_id` (one of their devices: a to-device request to it alone) | `verification` |
| `set_device_blocked` | `user_id` (someone else), `device_id`, `blocked` (true: the SDK's blacklist, it gets no room keys from us; false: its trust from cross-signing again), `room_id?` | `user_info` |
| `send_anyway` | `room_id`, `devices` (each `{user_id, device_id}`, as a refused message's `send_error_devices`; one's own allowed) | `error` in restricted mode; else none: the devices get the local trust "ignored" (the user's explicit choice; keys go to them, the room-key strategy no longer refuses them), and every message of the room kept as failed for `unsigned_device` is sent again |
| `discard_room_key` | `room_id` (encrypted; the next message goes with a new key) | `room_key_discarded` |
| `recovery_recover` | `recovery_key` | `recovery_done` |
| `recovery_enable`, `recovery_reset` | `passphrase?` (opens the backup too, beside the recovery key; `recovery_recover` takes it as its `recovery_key`) | `recovery_key` |
| `identity_reset` | | `identity_reset_approval` and `open_url` (where the server asks for approval in the browser), then `recovery_key` |
| `export_keys` / `import_keys` | `path`, `passphrase` | `keys_exported` / `keys_imported` |
| `export_chat_full` | `room_id`, `folder` (Documents), `room_name`, `day`, `media` (bool), `ask` (a number naming this export), `words?` (the files' fixed words in the phone's language: `removed`, `not_decrypted`, `poll`, `image`, `video`, `audio`, `file`, `sticker`, `stopped` with %1 the day; each one missing is English) | `chat_export_progress` after each page of history, then `chat_exported` (or `chat_export_stopped`); a new folder `rustrx-chat-<room>-<day>` (mode 0700; `-2`, ... when taken) with `chat.txt`, `chat.html`, `chat.json` and, with `media`, `media/NNNN-<file name>` (mode 0600). At most 200 000 events, a file of at most 100 MB, 2 GB of files in all |
| `export_chat_stop` | `ask` | the export `ask` stops between pages and its folder goes: `chat_export_stopped` |
| `export_and_wipe` | `folder` (Documents), `day`, `passphrase` | `session_exported` (`keys_path`, `note_path`, `keys`), then `logged_out` with reason `session_exported`; nothing is removed unless the keys file reads back as written and opens with the passphrase |

### Account and devices
| cmd | fields | answered by |
|---|---|---|
| `devices` | | `devices` |
| `delete_device` | `device_id`, `password` (`""` where the server confirms in the browser), `session?` (back from that page: the same removal again, finished there) | `device_deleted`; or `device_confirm_page` where the server confirms with single sign-on only: its own fallback page is opened, then `delete_device` again with that `session` (a second refusal: the page was not finished, in `error`); other stages are said in `error` (an account service's devices are removed on its page, `devices`' `manage_url`) |
| `delete_other_devices` | `password`, `session?` (as `delete_device`, for every device of the account but this one, in one request) | `device_deleted` with `device_id` `""`; or `device_confirm_page` with `device_id` `""`, then `delete_other_devices` again with its `session`; no other device is an `error` |
| `rename_device` | `device_id`, `name` (trimmed; blank is an `error`) | `devices` |
| `own_qr` | | `own_qr` |
| `set_time_zone` | `tz?` (an IANA name, the phone's; none takes it out): the profile's `m.tz` and `us.cloke.msc4175.tz` (MSC4175) | `profile` |
| `profile` | | `profile` |
| `set_display_name` | `name` | |
| `set_own_avatar` | `path` (a prepared picture) | `profile` |
| `ignore_user` / `unignore_user` | `user_id` | `ignored_users` |
| `ignored_users` | | `ignored_users` |
| `invite_rules` | (the server's invite rule, MSC4380 `m.invite_permission_config`) | `invite_rules` |
| `set_media_preview_config` | the account's media preview setting (MSC4278 account data, the unstable `io.element.msc4278.media_preview_config`; the stable `m.media_preview_config` is read too): `media_previews` ("on", "private", "off"), `invite_avatars` ("on", "off"); either may be absent and then stays as it is; written as the unstable type, as the SDK does | `media_preview_config` |
| `set_invite_rules` | `block` (true: the server turns every invitation away, `default_action` block; false: the rule taken off; refused where the server does not name `org.matrix.msc4380.stable`) | `invite_rules` |
| `account_options` | | `account_options` |
| `change_password` | `password` (the current one), `new_password` (the server logs the other devices out) | `password_changed`; a server without a password stage is said in `error` |
| `deactivate_account` | `password` (closes the account on the server for good; this phone's store and media go as with `logout`) | `logged_out` with `reason` `deactivated` |
| `user_info` | `user_id`, `room_id?` | `user_info` |
| `avatar_full` | `user_id`, `room_id?` (their picture as the room shows it, else their profile's) | `avatar_full`; `error` where they have none or it is no picture Rustrx shows |
| `shared_rooms` | `user_id` | `shared_rooms` |
| `member_names` | `room_id`, `user_ids` (at most 500 are looked up) | `member_names` |
| `kick` / `ban` / `unban` | `room_id`, `user_id`, `reason?` | `user_info` |

### Moderation

| Command | Fields | Answer |
|---|---|---|
| `room_settings` | `room_id` | `room_settings` (also unasked for the open room, after a power levels event there) |
| `set_user_level` | `room_id`, `user_id`, `level` (0 member, 50 moderator, 100 admin) | `user_info`, `room_settings` |
| `set_level` | `room_id`, `permission` (`users_default`, `events_default`, `state_default`, `invite`, `kick`, `ban`, `redact`, `notify_room`, `calls` (both call membership kinds at once), or an event type like `m.room.name`), `level` | `room_settings` |
| `set_history_visibility` | `room_id`, `value` (`world_readable`, `shared`, `invited`, `joined`) | `room_settings` |
| `set_guest_access` | `room_id`, `allowed` | `room_settings` |
| `enable_encryption` | `room_id` (one way) | `room_settings` |
| `set_directory_visibility` | `room_id`, `listed` | `room_settings` |
| `set_aliases` | `room_id`, `canonical?`, `alt` | `room_settings` |
| `add_alias` | `room_id`, `alias` | `alias_added`, `room_settings` |
| `remove_alias` | `room_id`, `alias` | `room_settings` |
| `set_server_acl` | `room_id`, `allow`, `deny`, `allow_ip_literals` (refused when the own server would be shut out) | `room_settings` |
| `upgrade_room` | `room_id`, `version` | `room_upgraded` |
| `pin` | `room_id`, `event_id`, `pinned` | `room_settings` |
| `report_room` | `room_id`, `reason?` | `reported` |
| `report_user` | `user_id`, `reason?` | `reported` |
| `space_child_set` | `space_id`, `room_id`, `suggested?`, `order?` ("" removes it) | the space's rooms |
| `space_reorder` | `space_id`, `room_ids` (in the new order) | the space's rooms |
| `space_ban` | `space_id`, `user_id`, `reason?` | `space_banned` |
| `space_levels` | `space_id`, `user_id?` (a person's role) or `permission?` (as `set_level`), `level`, `apply?` (false: a preview, nothing sent) | `space_levels` |
| `redact_recent` | `room_id`, `user_id`, `reason?` (up to 100 of the last 200 events, paced) | `redact_progress` |
| `storage_info` | | `storage` |
| `clear_media` | | `storage` |

### Push (UnifiedPush, docs/PUSH.md)
| cmd | fields | answered by |
|---|---|---|
| `push_set` | `endpoint`, `gateway`, `old?` (an endpoint to remove), `lang?` | `pusher_set` |
| `push_remove` | `endpoint` | |
| `push_check` | `endpoint` | `pusher_checked` |
| `push_handle` | `room_id`, `event_id` (a pushed message) | `push_notification`, or nothing when the account's rules keep it quiet (a woken process whose fetch waits: a provisional `push_notification` first, then the full one or `push_retract`); in a push-woken process a classic call's event also as `voip` (an invite then `push_notification` too, the other call events nothing else) |

### Calls (docs/CALLS.md)
| cmd | fields | answered by |
|---|---|---|
| `call_start` | `room_id` (in restricted mode an unencrypted room only: the widget driver shares the call's keys with every device; `error` otherwise), `voice?`, `skip_lobby?` (ignored since 0.9.3: the lobby is always skipped), `allow_calls?` (the answer to `calls_closed`: true opens calls to everyone, false calls as it is) | `call_url`, then `call_message`; where members may not take part and we may change that, without `allow_calls` only `calls_closed` (nothing starts, a running call stays); with false where we may not take part ourselves, `error` |
| `call_message` | `data` (a widget API postMessage from the page) | `call_message` |
| `call_end` | | `call_ended` |
| `call_decline` | `room_id`, `event_id` (the ring) | |

### Native calls (MatrixRTC without the WebView; docs/CALLS.md "Native calls")
| cmd | fields | answered by |
|---|---|---|
| `rtc_call` | `room_id`, `answer?` (a ring being answered, or a running call joined: rings nobody) | `rtc` events until one with state `ended` (also at once with `failed` when the room is not found); a native call running elsewhere is ended first, and the new one joins once it has left |
| `rtc_pick` | `room_id` (a direct chat) | `rtc_pick`: which call "Direct Matrix call" places there |
| `rtc_hangup` | | `rtc` with state `ended` |
| `rtc_mute` | `on` (the microphone off; false: on again) | `rtc` with the new `muted` |
| `rtc_hold` | `on` (hold: our microphone and the others' voices muted here, MatrixRTC having no hold of its own; false: taken back, the microphone as `rtc_mute` left it) | `rtc` with the new `held` |

### 1:1 calls (legacy m.call.*; the call itself runs in the UI)
| cmd | fields | answered by |
|---|---|---|
| `voip_send` | `room_id`, `type` (`m.call.invite`, `answer`, `candidates`, `hangup`, `select_answer`, `reject`, `negotiate`, `sdp_stream_metadata_changed` (0.8.9, a video call's camera off or on), and `org.matrix.call.sdp_stream_metadata_changed` (older Element's name; received, never sent by Rustrx); anything else is an error), `content` (an object, the event's content) | `voip_sent` |
| `turn_server` | | `turn_server` |

### Tests only
| cmd | fields | answered by |
|---|---|---|
| `dev_ring` | `room_id` (a room with one other member) | `voip` (a made-up `m.call.invite` from that member, lifetime 60 s, age 0, its SDP a placeholder); refused unless the data folder has the `dev-commands` file. Nothing of such a call is ever sent: `voip_send` drops every event whose call id begins with `rustrx-dev-ring-` (answer, reject, a busy hangup) |

## Events

| ev | fields |
|---|---|
| `ready` | `logged_in`, `proto`, `kept_user?` (a store kept from an ended session), `restore_failed?` (a saved session could not be opened: no session, or restoring it failed) |
| `logged_in` | `proto`, `user_id`, `device_id`, `homeserver`, `sliding_sync`, `store` (`encrypted`, `unencrypted`: made before sailfish-secrets, or `no_secrets`: no key on this phone; the UI says `secrets_refused` for it when Secrets refused Rustrx's collection) |
| `logged_out` | `reason?` (`session_expired`, or `deactivated`: after `deactivate_account`), `soft_logout?`, `user_id?` (whose store is kept for a login again), `wiped?` (a session the server ended for good: its store and media went, `gone_for_good` in `session.rs`) |
| `login_error` | `message`; a refusal the UI words itself adds `reason` and its fields: `insecure_http` with `server` (a homeserver over plain http away from the phone and the home network; also as `error` of `probe_server`), `other_account` with `got` and `wanted` (a browser login ended in another account than the full Matrix ID typed; that session was logged out), `login_interrupted` (`login_oauth`: the loopback was answered with an error, whose text another app on the phone can choose; the text goes only to the log), `browser_cancelled` (`login_oauth`: the user's Cancel on the account service's page; no error to show, unlike `login cancelled` the browser is in front), `wrong_password` (`login_password`: the server refused the user name or the password, M_FORBIDDEN; its text goes only to the log) |
| `server_info` | `server`, `homeserver`, `password`, `sso`, `idps`, `sliding_sync`, `signup_url?`, `account_service`, `qr_login` |
| `qr_login` | `state` (`qr`: `width`, `modules`; `scanned`; `waiting`: `user_code`; `syncing`; `done`) |
| `qr_grant` | `state` (`qr`: `width`, `modules`; `scanned`; `connecting`; `check`: `check_code`; `consent`; `syncing`; `done`; `refused`: `reason`; `error`: `message`, and `reason` `foreign_page` with `host` when the new device sent a consent page not on the account service's host: nothing was opened) |
| `server_features` | `device_login` (the account service logs devices in by a code), `qr_rendezvous` (the server keeps the QR rendezvous); once after every `logged_in` |
| `open_url` | `url` (SSO: to open in the browser) |
| `sync_state` | `state` (`idle`, `running`, `offline`, `error`, `terminated`), `message?` |
| `sync_paused` | `paused`, `why?` (why not: `call`, `live location`, `sending`, `classic sync`, `resumed` when a `sync_resume` came during the pause's checks); answers `sync_pause` and `sync_resume`; while paused the stopped service sends no `sync_state` |
| `rooms` | `stream`, `seq`, `full`, `order`, `items`: see "Room list events" below |
| `timeline` | `room_id`, `stream`, `seq`, `full`, `order`, `items`: see "Timeline events" below |
| `paginated` | `room_id`, `at_start` |
| `paginated_forward` | `room_id`, `at_end` (the newest message is in) |
| `search_back` | `ask`, `room_id`, `done`; with `done` false (after each page) `pages` and `oldest` (ms, the oldest loaded message before that page, null when none); with `done` true `end` (`date`: a message older than the day is loaded; `start`: the room's first; `limit`: 5000 items or pages that brought nothing; `stopped`: `search_back_stop` or a newer run; `closed`: the room is not the open one), `pages` and `oldest` (ms, the oldest loaded message at the end, null when none or the room is closed) |
| `first_page` | `room_id`, `ok` (false: the server could not be asked); once per `open_room`, when the first page of the room's history is in (a room the store has nothing of waits for the sync and the server first); not sent for an open that a close or another open replaced |
| `event_at_time` | `room_id`, `asked` (the `ts` asked for), `found`; found: `event_id`, `ts` (its time); not found: `reason` (`none`: nothing at or after that time, `unsupported`: the server has no /timestamp_to_event) |
| `left_rooms` | `rooms`: `{room_id, name, avatar_path?, alias?, is_dm, join_rule, via, left_ts?, removed, banned}` (the store's left and banned rooms, no spaces, no invitations we declined (our own leave right after the invitation; a room with no member event of ours, a request to join withdrawn or refused and an invitation taken back stay listed), the latest left first; `left_ts` from the own member event when stored, `removed`: someone else made us leave) |
| `forgotten` | `room_id` |
| `draft` | `room_id`, `thread_root?` (a thread's), `text` (what was being written there; "" for none) |
| `forwarded` | `room_id`, `event_id` (the message forwarded), `to_room` (where it went: in its send queue) |
| `reply_sent` | `room_id` (a `notification_reply` the server took) |
| `reply_failed` | `room_id`, `kept` (its text was added to the room's draft), `message` |
| `typing` | `room_id`, `names` (others typing), `user_ids` (theirs, in the same order) |
| `media` | `room_id`, `event_id`, `index` (a gallery item's, else null), `thumb`, `exported`, `voice` (a voice message), `path` (a thumbnail, picture or sticker that is no JPEG, PNG, GIF or WebP by its bytes is named `.bin`; an export is named after the message's `filename`, cleaned, and is staged for `place_saved`) |
| `emote` | `mxc`, `path` |
| `url_preview` | `link`; and where the server has a preview: `title` (one line, at most 160 characters, may be empty), `site` (the link's host), `image_path?` (a 128 px thumbnail in the media folder, JPEG, PNG, GIF or WebP, at most 256 KiB). Without `site`: no preview |
| `room_polls` | `room_id`, `polls` (the room's polls, newest first, as timeline items with their answers and votes; local echoes left out), `loading`, `more` (as `room_media`) |
| `room_media` | `room_id`, `pictures` (images and videos), `files` (files and audio files; voice messages are in neither), each oldest first as timeline items; `loading` (a page is on its way), `more` (older ones can be asked for) |
| `image_packs` | `room_id`, `packs` (`id`, `name`, `source` user/global/room, `avatar_mxc`, `images`: `shortcode`, `mxc`, `body`, `info`, `emoticon`, `sticker`) |
| `emote_added` | `shortcode` (as stored, a number added when taken), `mxc`, `room_id` (only for a room's pack) |
| `pack_list` | `user` (the own pack or null), `rooms` (room packs: of the joined rooms whose state the store has, the ones the picker kept, and every enabled one, those the server no longer has included with `exists` false), `can_create_in` (room ids where the user may add a pack). A pack: `type` (`im.ponies.user_emotes`, `im.ponies.room_emotes` or `m.room.image_pack`), `room_id`, `state_key`, `room_name`, `name` (its `display_name`, may be empty), `avatar_mxc`, `exists`, `can_edit`, `enabled` (room packs), `images` (`shortcode`, `mxc`, `body`, `emoticon`, `sticker`, the usage resolved as for `image_packs`) |
| `pack_changed` | `pack` (as in `pack_list`, without `enabled`; `exists` false after `pack_remove`) |
| `pack_enabled` | `room_id`, `state_key`, `type`, `enabled` |
| `members` | `room_id`, `members`: `{user_id, name, power, role, membership, has_avatar, verified}` (joined, invited, knocking and banned; `has_avatar`: a picture in the room, for `avatar_full`; `verified`: we verified them, only looked up in rooms up to 200 members, else false) |
| `verified_users` | `users`: the people of this account's direct chats whom we verified; at login and whenever an identity changes |
| `room_settings` | `room_id`, `own_level`, `role` (`creator`, `admin`, `moderator`, `member`), `version`, `version_default`, `versions` (stable ones, for those who may upgrade), `may` (`name`, `topic`, `avatar`, `join_rules`, `history`, `guest`, `encryption`, `server_acl`, `upgrade`, `aliases`, `pin`, `power_levels`, `space_child`, `invite`, `kick`, `ban`, `redact_other`, `notify_room`), `levels` (the fields of `set_level`, `events`: by type), `history_visibility`, `guests`, `encrypted`, `directory_public`, `canonical_alias`, `alt_aliases`, `server_acl` (`allow`, `deny`, `allow_ip_literals`, or null), `own_server`, `pinned`, `creators`, `staff` (`{user id: role}` for those with a level of their own at moderator or above and a v12 room's creators: the chat's role badges), `default_role` (everyone else's) |
| `room_upgraded` | `room_id`, `replacement` |
| `reported` | `room_id` or `user_id` |
| `alias_added` | `room_id`, `alias` |
| `space_banned` | `space_id`, `user_id`, `rooms` (banned in), `skipped` (no power, or not joined) |
| `space_levels` | `space_id`, `applied`, `user_id`, `permission`, `level`, `rooms` (each `room_id`, `name`, `is_space`, `outcome`: `change`, `same`, `not_allowed`, `not_joined`; after `apply` `changed`, `same` or `failed`): the space's rooms as its m.space.child events list them, a subspace as one room, its own rooms not |
| `join_allow` | `room_id`, `rule`, `allow` (`spaces`: each `room_id`, `name` or null, `joined`; `other`: entries of other kinds, kept) after a `set_join_rule`; `room_settings` carries the same `join_allow` as the synced state has it |
| `register_step` | `step`: `token` (a registration token), `terms` (`policies`: each `name`, `url`, https only), `browser` (`url`: the stage's own page on the homeserver, a captcha), `closed` (no sign-ups from apps), `unsupported` (`stages`: what the server needs, email or a phone number), `error` (`reason`: `taken`, `username`, `password`, or `message`); `message?` with a refused step |
| `password_reset` | `step`: `page` (`url`: the account service's recovery page), `no_page`, `email` (the address is needed), `mail_sent`, `not_confirmed` (the link was not opened yet), `done`, `error` (`reason?`: `unknown_email`, `closed`; `message`) |
| `redact_progress` | `room_id`, `user_id`, `done`, `total`, `finished` |
| `notification_mode` | `room_id`, `mode` (`all`, `mentions`, `mute`, `default`) |
| `room_ring` | `room_id`, `ring` (the room's "Ring me in this room") |
| `auto_delete` | `room_id`, `after` (`off`, `day`, `week`, `month`) |
| `auto_save` | `room_id`, `mode` (`default`, `save`, `never`) |
| `auto_saved` | `room_id`, `event_id`, `path` (in the staging folder), `voice` (a received file saved by itself, staged: the UI checks it and places it with `place_saved`, or deletes it) |
| `media_placed` | `event_id`, `path` (where `place_saved` put the file), `auto` (as the command said) |
| `own_room_profile` | `room_id`, `name` and `avatar_path` (a cached file) as the room shows them, `global_name` (the profile's), `own_name`, `own_avatar` (each differs from the profile's) |
| `account_options` | `manage_url` (the account service's account page, or null without one), `deactivate_url` (its page for closing the account, where it has one), `change_password` (a server without an account service that takes a new password from Rustrx) |
| `password_changed` | |
| `account_notifications` | `enabled` (the master rule off), `dm` and `group` (the default for encrypted direct chats and groups: `all`, `mentions`, `mute`), `room_mention`, `invites`, `calls`, `user_mention`, `display_name`, `user_name`, `bot_notices` (whether those switches are on: the rule's state, turned round for `bot_notices`; null where the server has no such rule), `keywords` (the enabled keyword rules' words), `ruleset` (every rule in the order the server applies them: `kind`, `rule_id`, `default`, `enabled`, `notify`, `sound`, `highlight`, `pattern?`; the switches above are read from it); after every `logged_in`, on every change and after each command that sets one |
| `joined` | `room_id` |
| `log_posted` | `room_id`, `event_id` (`post_log`'s file, sent) |
| `dm_ready` | `room_id`, `user_id` |
| `room_search_results` | `term`, `server`, `rooms`: `{room_id, name, alias, topic, member_count, avatar_mxc, is_space, joined}` |
| `live_location` | `room_id`, `live`; with `live` true `until` (the end, ms since the epoch) and, after a position, `sent`; with `live` false `reason` (`stopped`, `ended`, `elsewhere`, `none`). `leftover` true: a share this phone started that an earlier run left live (a crash, a kill), found at the start and after each room list pass from `live-shares.json` in the account's directory (the room, the beacon_info's event id and content, never a position); this process sends no positions for it, `live_location_stop` stops it; one another device of the account started is never reported. Never a position |
| `message_search` | `ask`, `source` (`device`: the phone's event cache, its newest messages scanned and the search index's finds (whole words) read from it; `server`: the merged list, the phone's and /search's, each event once, newest first; `server_more`: a later page's new hits), `hits`: `{room_id, room_name, event_id, sender, sender_name, ts, body}` (an edited message under its own id with its newest text; `body` at most 2000 characters), `rooms` (with `device`: rooms read), `next_batch` (null: no more), `failed` (the server did not search) |
| `search_results` | `term`, `users`: `{user_id, name}`, `rooms`: `{room_id, name, alias, topic, member_count, joined}` |
| `verification` | `flow_id`, `state`, `other_user`, `we_started`, `self_verification`; `requested` and `ready` add `other_device`, `other_device_name`, `ready` adds `qr_show` (they can scan this device's code) and `qr_scan` (they can show one to scan; with neither, the requester starts the emoji at once), `requested` from another person adds `requested` from another person `other_user_name` (their profile name, if it came within 5 s) |
| `sas` | `flow_id`, `state`, `emojis?`, `decimals?`, `reason?` |
| `qr_verification` | `flow_id`, `state` (`shown`: `width`, `modules`, this device's code; `scanned`: the other device read it, the user confirms; `confirmed`; `reciprocated`: we read theirs and wait for them; `done`; `cancelled`: `reason`) |
| `identity_warnings` | `room_id` (the open room), `warnings`: `{user_id, name, state}` (`pin_violation`: their identity changed since it was first seen; `verification_violation`: it changed after we verified it); the full list on every change, empty when none is left; only while the room's page is open and for an encrypted room |
| `send_held` | `room_id`, `users` (their user IDs): restricted mode refused a message into this room until each one's changed identity is accepted (`identity_pin`); the command's `error` follows |
| `restricted_mode` | `on`: the answer to `set_restricted_mode`, after the client was built anew |
| `room_trust` | `room_id`, `state` (`unsigned`: a member has a device its owner did not verify; `verified`: we verified every other member; `""` otherwise, and for unencrypted rooms or rooms over 200 members), `unsigned_members` |
| `verification_state` | `state` (`verified`, `unverified`, `unknown`) |
| `recovery_state` | `state` (`enabled`, `disabled`, `incomplete`, `unknown`) |
| `recovery_key` | `recovery_key` (shown once) |
| `room_key_discarded` | `room_id` |
| `own_qr` | `link` (https://matrix.to/#/ and the own user ID), `width`, `modules` (its QR code, as `qr_verification`'s) |
| `recovery_done` | |
| `keys_exported` / `keys_imported` | `path` (where the file went: the name asked for, or `-2`, `-3`, ... before the extension when a file has it) / `imported`, `total` |
| `devices` | `devices`: `{device_id, name, last_seen_ts, last_seen_ip, current, keys, verified, manage_url}` (`keys`: it has encryption keys; `verified`: cross-signed by us; `manage_url`: the account service's page that removes it, null without one), `account_url` (the account service's device list, or null): with an account service the server takes no password to remove a device; `remove_in_browser` (no account service, and the login takes no password but single sign-on: a removal is confirmed on the server's page, `device_confirm_page`) |
| `device_deleted` | `device_id` (`""`: every other device, `delete_other_devices`) |
| `device_confirm_page` | `device_id`, `url` (the homeserver's single sign-on fallback page for this removal, built by the core), `session` (the interactive-auth session, for `delete_device` once back) |
| `ignored_users` | `users`: `{user_id, name}` (name where the server gives a profile) |
| `media_preview_config` | `media_previews` ("on", "private", "off"; null: the account has none), `invite_avatars` ("on", "off"; null: none). Unknown values come as "off" (MSC4278). Sent at each login and on every change from any device |
| `invite_rules` | `supported` (the server names `org.matrix.msc4380.stable`), `block` (its rule turns every invitation away) |
| `member_names` | `room_id`, `names` (`{user id: name}`: the display name in the room, else the id's localpart) |
| `presence` | `user_id`, `presence` (`online`, `unavailable`, `offline`), `status_msg` (or null), `last_active_ago` (ms, or null), `currently_active` (or null), `fetched` (true: asked for, not kept up to date by the sync) |
| `user_info` | `user_id`, `name`, `has_identity`, `verified`, `ignored`, `is_self`; for someone else `devices` (`{device_id, name, trust, blocked}`, trust `verified` by us, `signed` by its owner only, `unsigned`; `blocked`: set_device_blocked) and `identity_state` (`verified`, `pinned`, `pin_violation`: known only with the `room_id` of the open room, `verification_violation`, `""` without an identity); with a room: `room_id`, `membership`, `power`, `role`, `can_kick`, `can_ban`, `can_set_level`, `can_mute`, `own_level`, `events_default`; `avatar_path` (their picture, small, as the room shows it, else their profile's; null without one); `time_zone` where their profile has one (MSC4175, an IANA name) |
| `profile` | `display_name`, `user_id`, `avatar_path` (a cached file), `avatar_v`, `time_zone` (the own profile's, MSC4175, or null) |
| `storage` | `store` (bytes, without the search index), `media_files` (bytes), `crypto?`, `state?`, `event_cache?`, `media_cache?`, `search_index` (bytes on disk), `index_on_disk` (false without the store's key: an index of this run only, no backfill), `index_backfill` (the switch), `index_phone_ready` (charging on Wi-Fi now), `index_all` (every encrypted room indexed back to its start), `index_back_to` (ms: the date every encrypted room is indexed back to; null before each had a batch, or with `index_all`) |
| `error` | `cmd`, `message`, `reason?` and its fields (as `login_error`); from the send queue, not answering a command: `send_too_large` (a send refused as too large, dropped), `send_encryption` with `room_id` (a send's key requests got no answer; once per room until a send there goes out) |
| `thread_timeline` | `room_id`, `thread_root`, `stream`, `seq`, `full`, `order`, `items` (as `timeline`; a thread root carries `thread`: `count`, `latest_sender_name`, `latest_sender` (its user ID), `latest_body`, `latest_id`, `latest_ts`, `latest_own`, `unread` (no read receipt of ours, threaded or not, reaches the latest reply)) |
| `thread_list` | `room_id`, `threads` (`root`, `latest`: `event_id`, `sender`, `sender_name`, `is_own`, `ts`, `body`; `count`, `unread`), `loading` |
| `space_rooms` | `space_id`, `loading`, `rooms` (`room_id`, `name`, `topic`, `alias`, `avatar_mxc`, `is_space`, `member_count`, `children`, `join_rule`, `state`, `suggested`, `via`) |
| `room_preview` | `room_or_alias`, `ok`, and when ok: `room_id`, `name`, `topic`, `alias`, `avatar_mxc`, `member_count`, `is_space`, `join_rule`, `state`; else `error` |
| `knocked` | `room_id` |
| `knock_withdrawn` | `room_id` |
| `invite_unknown` | `room_id`, `user_id`, `reason` (null without one): an invitation held back, no profile found; the UI asks and sends `invite` again without `check` |
| `shared_rooms` | `user_id`, `rooms`: `{room_id, name, avatar_path?, is_dm, is_space}` (the joined rooms the person is in too, as the store knows the members: a big room whose members are not all loaded can be missing; by name; a space named as one of the rooms left out; none for oneself) |
| `member_joined` | `room_id`, `room_name`, `user_id`, `name`: someone new in a room (not a direct chat) where we are a moderator or admin; fresh joins only, not our own |
| `room_link` | `room_id`, `link` (matrix.to with via) |
| `knock_requests` | `room_id`, `room_name`, `is_space`, `requests` (`event_id`, `user_id`, `name`, `reason`, `ts`, `seen`), for rooms and spaces with the knock join rule where we may invite |
| `event_source` | `event_id`, `json` (as received), `edit` (its latest edit, or null) |
| `edit_history` | `event_id`, `versions` (newest first, the message as sent last: `{ts, body}`, the body of a picture, video or file its caption or else its file name; `{ts, utd: true}` for an edit not decrypted; only the sender's own replacements of this event, removed ones left out), `more` (older edits than the pages asked were left out) |
| `chat_exported` | `path` (the folder) with `ask`, `room_id`, `messages`, `media`, `complete`: false when it stopped at the limit) |
| `chat_export_progress` / `chat_export_stopped` | `ask`, `room_id`, `events`, `messages`, `media`, `oldest` (ms) / `ask`, `room_id` |
| `session_exported` | `keys_path`, `note_path`, `keys` (how many room keys the file holds) |
| `identity_reset_approval` | `url` (the account service's approval page) |
| `pusher_set` | `endpoint` |
| `pusher_checked` | `endpoint`, `present` (the homeserver still has our pusher) |
| `push_notification` | `room_id`, `event_id`, `room_name`, `sender_name`, `body`, `body_kind` (`voice` or `call`: the app says it in the phone's language, `body` the English fallback; null for a text), `is_dm`, `noisy`, `provisional` (only in a push-woken process whose fetch waits longer than 1.5 s, a missing room key mostly: sent at once with `body` null and posted quietly; the same event's next `push_notification` updates it with its banner and sound, or `push_retract` takes it back; a fetch that fails sends the same line again without `provisional`) |
| `push_retract` | `room_id`, `event_id`: the provisional `push_notification`'s event shows nothing once fetched (filtered out by the rules, a call's other event, redacted) |
| `call_url` | `room_id`, `url` (Element Call, for the WebView) |
| `call_message` | `data` (for the page) |
| `call_ended` | `room_id` |
| `call_ring` | `room_id`, `room_name`, `sender`, `sender_name`, `ring` (asked for a ring, the room's "Ring me in this room" is on and the account's Calls rule too; else the quiet line of a group call), `event_id`, `expires_ms` |
| `rtc` | the native call: `room_id`, `state` (`calling`: it rings the other member of a direct chat; `connecting`: joining, or the other side answered and their voice is still on its way; `connected`: their voice reached us and decrypts, the call's time starts; `ended`), `peer` (the other member of a direct chat, else empty), `peer_name` (theirs, or the room's name), `direct` (a direct chat: a one-to-one call that can ring), `muted`, `held` (on hold here, `rtc_hold`), `reconnecting` (the media connection is being re-established after a dropout), `since_ms` (with `connected`: when their voice was first heard, epoch ms), `reason` (with `ended`: `declined`, `unanswered`, `others_left`, `left`, `hangup`, `failed`, or another name matrix-rust-rtc gives) |
| `rtc_pick` | `room_id`, `native` (a native call; false: a classic one), `join` (a MatrixRTC call runs there: joined, ringing nobody), `why` (`running`: a MatrixRTC call of someone else's runs there, `member`: the other member has been in a MatrixRTC call there, `classic`: no MatrixRTC membership of theirs and a classic call of theirs there in the last 30 days, `default`: anything else, so native; docs/CALLS.md "Which call") |
| `calls_allowed` | `room_id` |
| `calls_closed` | `room_id`, `own_blocked` (we may not take part either until they open): a `call_start` without `allow_calls` where calls are for moderators and we may change the room's levels |
| `voip` | `room_id`, `room_name`, `type` (an m.call.* type), `sender`, `sender_name`, `own` (sent by this account, from any of its devices, this one too), `content` (the event's content as received, decrypted), `event_id`, `age_ms`, `is_dm` (the room is a direct chat), `ring` (an invite in a room whose "Ring me in this room" is on; false makes it quiet, and false on every other type) |
| `voip_sent` | `room_id`, `type`, `call_id` (from the content, "" without), `event_id` |
| `turn_server` | `username`, `password`, `uris` (empty when the server has no TURN or the request failed), `ttl` (seconds) |
| `log` | `line` (a log line; the sandbox drops stderr, the UI puts it in the journal) |

### Room object
`room_id`, `name`, `topic`, `alias`, `avatar_path` (a cached file), `avatar_v`, `has_avatar`,
`state` (`joined`, `invited`), `inviter`, `inviter_known`, `invite_reason` (an invitation's reason, one line of at most 200 characters, or null), `is_dm`, `call_room` (the room is a call room, MSC3417's room type `org.matrix.msc3417.call`: Element's video rooms; its call is joined from the room, never started there), `direct_call` (a direct chat with at most two joined: a call there is one-to-one and rings, natively where it can; the core's one definition, for native calls and the UI), `dm_user` (the person of a direct chat), `is_fav`, `is_low`, `tags` (the room's tags of one's own, m.tag `u.*`, without the `u.`, sorted; the room filter by tag), `encrypted`,
`unread` (counted from our read receipt over the events in memory as the SDK counts them, core/src/core/unread.rs: exact while the receipt is in memory and kept when the SDK unloads it, the last count plus what came since; short of the receipt the highest floor known, which never falls back when the room is closed: the SDK 0.20 count then fell to the messages of its last chunk), `unread_floor` (true when `unread` is above 0 and only a floor: the SDK's count without our receipt, which was not among the events in memory when the count began, so it counted every message there (a stored count after a start, higher than that, is not one); false once the receipt is in memory, and kept false when the SDK unloads it; the room list and the cover show the number as "20+"), `notifications_floor` (the same for `notifications` where that number is ours, higher than the server's: a room set to all messages shows it), `marked_unread` (marked unread by hand, m.marked_unread), `joined_members`, `notifications`, `highlights` (the server's, or ours counted the same way when higher), `server_notifications` (the server's `notifications` alone: a rise is a message the homeserver pushed, for the push channel's liveness check, src/UnifiedPush.cpp), `inbox` (the room's unread mentions for the inbox, newest first, each `event_id`, `sender`, `name`, `ts`, `preview` (at most 100 characters, the first line that is not a reply's quote): what the push rules highlight among others' messages, collected over the event cache, so encrypted rooms too; kept in `inbox.json` across a restart; core/src/core/inbox.rs), `ts` (last activity, ms), `latest_event_id`,
`preview`, `preview_kind` (what is not text, said by the app in the phone's language: `photo`, `photos`, `video`, `audio`, `voice`, `file`, `location`, `live_location`, `call`, `invitation`, `encrypted`, `sticker`, `poll`, `membership`, `topic`, `room_name`, `room_avatar`, and a membership line's `member_joined`, `member_left`, `member_removed`, `member_invited`, `member_banned`, `member_knocked`, `member_renamed`, `member_picture`, `member_profile`, `member_changed`; null for a text; `preview` is then the English line; also on each `inbox` mention), `preview_args` (what goes into the app's word: a file's name; a member's name, for `member_renamed` the name before and the new one; absent when none; also on `inbox` mentions), `preview_sender`, `preview_sender_own` (true: `preview_sender` is the English "You" before one's own last message in a group, which the app says in the phone's language), `latest_own` (true: the latest event is one's own, sent here or from another device, in any room, a direct chat too; a notification then shows its count, not the preview), `preview_sender_avatar` (in a group, the cached picture of
the latest message's sender, a file per picture shared by every room; null until the core has
it, and the row comes again when it arrives; never for direct chats, invitations or one's own
messages).

### Room list events
`rooms` comes when a room of the list changed, came or went, and not
when nothing the list shows changed. `order` holds every room's
`room_id`, invitations first, then by activity (the id breaking ties);
`items` maps a room id to its room object (above), for the rooms new or
changed since the stream's last event only, all of them when `full`. A
room that went is in `order` no more. Each run of the core's room list
(every login, and the session restarted by `set_classic_sync`) is a new
stream: `stream` grows with each one in the process, `seq` counts its
events from 1. The first event of a stream is `full`, as is the one
after a full rebuild that changed something (a lagged update stream,
the sweep every 10 minutes), after `rooms_resync` and after
`refresh_rooms`. The UI keeps the rooms by id and drops what `order` no
longer names; room ids are stable across streams, so a `full` event
needs no new row for a room that did not change. An event of an earlier
stream is old and dropped; one that skips a `seq`, comes from a later
stream before its full one, or names a room the UI does not have, is not
applied, and the UI sends `rooms_resync` (once, until a full event
comes). Until 0.8.2 (version 3) `rooms` carried the whole list as an
array each time. A space's row carries `child_ids`, the room ids of its
`m.space.child` events that are not empty (`children` is their number),
and every row `parents`, the room ids of its `m.space.parent` events: the
UI's filter by space follows them (`RoomLists::spaceKeys`).

### Timeline events
`timeline` and `thread_timeline` come on every change of the open
timeline (coalesced, 60 ms), and not when nothing changed. `order` holds
every item's `id`, oldest first; `items` maps an id to its item (below), for
the items new or changed since the stream's last event only, all of them
when `full`. Each open (`open_room`, `open_thread`) starts a new stream:
`stream` grows with each one in the process, `seq` counts its events from 1.
The first event of a stream is `full`, as is the one after a reset of the
SDK's timeline and after `timeline_resync`. The UI keeps the items by id
and drops what `order` no longer names. Ids are unique within a stream
only: on a `full` event the UI takes every item as new. An event of an
earlier stream is old (a room opened again) and dropped; one that skips a
`seq`, comes from a later stream before its full one, or names an id the UI
does not have, is not applied, and the UI sends `timeline_resync`.

The first event of a room goes out before the readers' display names and
the threads' `unread` are looked up (store reads): `read_by` has
localparts (`read_markers` no `avatar`) and `unread` is false there for a moment; the next event
carries them. `own_read` is in the first already (the room opens there).

### Timeline item
Every item: `id` (unique, stable), `kind` (`event`, `date`, `readmarker`, `start`).
Date dividers carry `ts`. Events carry `event_id` (absent for a local echo),
`txn_id`, `sender`, `sender_name`, `sender_ambiguous` (only when true: another member
has this display name, so the UI adds the user ID), `sender_avatar` (the sender's picture as an mxc address, where they have one: the picture beside a group's run of messages), `is_own`, `ts`, `read_by` (the names of those whose read receipt sits here, neither ours nor the sender's), `read_by_ids` (their user IDs, in the same order: each name in its person's colour), `read_markers` (`{user_id, name, avatar?, ts?}`, `avatar` the picture's mxc address, `ts` when the receipt was made (ms; absent where it has no time), listed in the message's details: every receipt here but ours, the sender's too, the newest first; the pictures beside the bubble), `own_read` (true on the
message our own read receipt is on: the unread count runs from it), `editable`,
`highlight` (mentions us), `send_state` (`sending`, `failed`, `sent`), `local_echo` (only when true: still our local echo; with `sent` the server took it (it has its `event_id`) but its copy has not come back through the sync, which makes it a remote item, in the room), `send_error` (with `failed`: `too_large`, the server takes no file or event this large; `encryption`, a key request before the event (keys/claim, keys/query, sendToDevice) got no answer, tried again by the queue; `identity`, a person we verified has a new identity, `unsigned_device`, a person we verified has a device they did not verify themselves (both refused by the room-key strategy, ErrorOnVerifiedUserProblem, and kept as failed until sent again); `unverified_phone`, restricted mode only: this device is not verified, or the account has no cross-signing (IdentityBasedStrategy, the SDK's CrossVerificationRequired), with `send_error_users`, their user IDs, and for `unsigned_device` `send_error_devices`, each device as `{user_id, device_id}`: blocking them (`set_device_blocked`) lets the message go when sent again, the strategy withholds the keys from a blocked device; or `send_anyway` sends it to them),
`shield` (`red:<code>`, `grey:<code>` for unverified or unverifiable senders),
`shared_by` and `shared_by_name` (only on a message whose key came in an MSC4268 key bundle, the room's earlier history handed over at an invitation: the user ID and the name of the member who shared it; the UI says "shared by" in place of "not verifiable"),
`reactions` (`{key, count, me, senders}`; `senders` the user ids, each once, in the order they reacted), `reply_to` (`{event_id, sender, sender_name, sender_ambiguous, body, voice}`; `voice` true when the original is a voice message: the quote says "Voice message"; left out on a thread message whose reply is only the thread's fallback, `is_falling_back`),
`thread_root`, `edited`, `body_kind` and `body_args` (a `membership`, `state` or `call` row, and a live location: the kind the app words its line with, `body` the English fallback; the member kinds of `preview_kind` and `member_unbanned`, `member_removed_banned`, `member_accepted`, `member_declined`, `member_invite_withdrawn`, `member_let_in`, `member_knock_withdrawn`, `member_turned_down`, `call_joined`, `call_left`, `room_name`, `topic`, `room_avatar`, `state_roles`, `state_join_rule`, `state_history`, `state_guests`, `state_addresses`, `state_servers`, `state_encryption`, `state_upgraded`, `state_pins`, `state_created`, `state_space_rooms`, `state_other` (its argument the event type), `call`, `live_location`; `body_args` the names, absent when none), and by `type`:
`text`, `notice`, `emote` (`body`, `html`; a `text` that is a server notice (m.server_notice, from the homeserver itself) also `server_notice` true; a `text` of a msgtype outside the spec's also `msgtype`: Element's six chat effects, e.g. `nic.custom.confetti`, the only custom msgtypes the timeline keeps as rows (`row_filter`), which the UI plays: qml/effects.js), `image`, `video`, `audio`, `file`
(`caption`, `mime`, `size`, `w`, `h`, `has_thumb`, `filename`, `duration`; `image` and `video` also `blurhash`, from the event's `xyz.amorgan.blurhash` or `blurhash` (MSC2448), only a well-formed one of at most 166 characters; `image` and `video` also `spoiler` (true where the content or an edit's new content marks it, MSC4193 under Cinny's name or `m.spoiler`); an `audio`
recorded as a voice message `voice`: true), `gallery` (several pictures or videos in one message, MSC4274's `dm.filament.gallery`: `caption` (its body, when not empty), `html`, `items`, each with the fields of an `image` or `video` row and its `type`; `spoiler` when any item is marked; a gallery with another kind of item, none, or more than 20 is a `text` row with its body),
`sticker`, `location` (`geo_uri`; a live location share (MSC3489) also `live_until`, its end in ms since the epoch, `live`, false once stopped or its time was up when the row was made, and with its newest position `geo_uri` and `located_at`, that position's time; no `geo_uri` before the first), `poll` (`body` the question, `answers`:
`{id, text, count, mine}`, `max_selections`, `disclosed` (false for an undisclosed poll, whose counts the UI hides until `ended`), `ended`), `verification`,
`membership` and `state` (`body`, one line), `redacted`, `utd` (not decrypted yet; `utd_cause` where restricted mode's trust requirement refused the sender's device: `unsigned_device`, its owner did not verify it; `unknown_device`, it cannot be found securely; `identity_changed`, the sender's verified identity changed). A message the SDK could not parse: an m.room.message whose encrypted file (or thumbnail) came without `hashes` (a bridge's) is read leniently and comes as its kind with `integrity_unchecked` (its media fetched and decrypted by the core, unchecked); any other is `unknown` with `unreadable`.

`membership` and `state` rows of the open room carry `reactions` too, in the
same shape. The SDK's timeline keeps none for state events, so the core
counts them (`core/src/core/state_reactions.rs`): each state event in the
loaded timeline gets its annotations fetched once (`/relations/{eventId}/m.annotation`,
the first 100), the sync adds new ones and takes redacted ones away, and the
timeline is sent again when that changes a row. Thread timelines
(`thread_timeline`) leave them out. The counts stay for the last 10 rooms
opened (per account), with the reply originals the core fetched for them
(a `reply_to` whose original is not loaded): a room opened again shows
them, and asks again for neither while they were fetched less than 10
minutes ago; older, they show while the counts are fetched again (and
replaced) and the originals asked again. A failed fetch is asked again at
the next open.
