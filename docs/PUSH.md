# UnifiedPush beside the stand-in

Status: built in 0.4.5 (2026-11-16), tested on two phones with Foghorn
0.7.1. The implementation has an own QtDBus connector
(no Leghorn), the connector name org.unifiedpush.Connector.rustrx with
its D-Bus service file (RUSTRX_PUSH_WAKE, sailjail's UnifiedPush
permission), the push server's own Matrix gateway or the UnifiedPush
common gateway, an HTTP pusher with event ids only, and the SDK's
notification client fetching the one message in the woken process. The
plan below is the original one.

Original plan: Written 2026-11-15 from public sources:
the UnifiedPush idea, Foghorn's OpenRepos page, and Xmatic's push work
(ProjectMoon's pull request 9 on JimKnopfIoT/harbour-xmatic, merged
2026-10-09, Apache-2.0, with its docs/PUSH.md), which uses the same
distributor and the same SDK. Foghorn's own repository (git.agnos.is)
was not read: it sits behind a bot check.

## Why

Rustrx's background mode is a stand-in: Rustrx without a window, synced
all the time, started with the phone. It notifies within seconds, at the
cost of a running process and its sync. UnifiedPush is the other way: one
distributor holds one connection for every app and wakes an app when
something arrives. On Sailfish OS the distributor is **Foghorn**
(OpenRepos), on ntfy or Mozilla's push service; its Rust crate
**Leghorn** does the app side, including finding a push gateway that
speaks Matrix (logic borrowed from Element X).

Both stay. Settings > Notifications gets a choice for when Rustrx is
closed: nothing (default, as now), the stand-in, or UnifiedPush (only
offered when a distributor is installed).

## How it would work

1. **Register.** Rustrx registers with the distributor (Leghorn), gets
   an endpoint (the push address, a bearer secret: never shown, never
   logged).
2. **Gateway.** The homeserver does not push to the endpoint itself but
   to a Matrix push gateway: the push service's own (ntfy has one,
   Mozilla's has not), the UnifiedPush project's public one
   (`matrix.gateway.unifiedpush.org`), or one the user enters. No default,
   https only, as Xmatic does it. Rustrx asks the push service's host
   (`/_matrix/push/v1/notify`): its own gateway if it says so, the public
   one for any other HTTP answer. No answer at all (network, TLS) is asked
   again 30 s, 2 min and 8 min later; only then the public one is taken,
   as a guess that is asked about again at the next login and replaced by
   the push service's own if it answers then (audit 0.8.4 NET-11).
3. **Pusher.** The core sets an HTTP pusher on the homeserver through
   the SDK, `format: event_id_only`: a push carries a room and an event
   id, never text.
4. **Wake.** A push reaches Rustrx over D-Bus. It must not start the
   window: the connector gets its own D-Bus name with a service file that
   starts a systemd user unit running Rustrx as the stand-in for one job
   (sync once, notify, exit), under the same sailjail profile. If the app
   or the stand-in runs already, it takes the push itself.
5. **Notify.** The woken core fetches and decrypts the event and shows
   the notification as now, following the privacy settings (text or "New
   message") and the account's push rules (muted stays quiet). The
   rules decide on the decrypted event, on servers without sliding sync
   too: there the short classic sync brings the keys, and `push_handle`
   shows the event only when the actions the SDK computed after
   decryption (`Room::event`) notify (`push_verdict`), with a sound only
   where they set one, as the notification client does with sliding sync.
   A fetch that takes longer than 1.5 s (the room key missing: the SDK's
   encryption sync then waits for its own key queries, 10-18 s on the
   jp26 for an account in large federated rooms) posts the room's line at
   once without the text, as "%n new messages" with the room's name as
   the privacy settings allow (not in a muted or mentions-only room).
   That first line is quiet (0.9.4): no banner, and the category without
   feedback (`x-harbour-rustrx.silenced`), since lipstick plays a
   category's sound, light and vibration at every publish, preview or
   not. The decrypted event updates that line in place, without a second
   count, with the message's category and preview: the banner and the
   sound come with the text. An event that shows nothing once decrypted
   takes it back (`push_retract`), quietly; a fetch that fails sends the
   first line once more without `provisional`, now with its banner and
   sound; a woken process that ends before its fetch does (2 minutes at
   the most) leaves the quiet line.
   A classic call's invite (`m.call.invite`) rings in the woken process
   as it does in the stand-in: `push_handle` sends it to the UI as the
   sync handler would ("voip"), the room's line is held while it rings,
   and an unanswered ring leaves the missed call. The process stays while
   it rings (main.cpp: the 30 s and the 2 min wait for the ring's end) and
   hands the ringing call to the app on Answer or a tap. While it rings,
   each pushed event of that room is fetched first: the caller's hangup
   and candidates, encrypted, are pushed, but the push rules filter them
   out once decrypted. In a room without encryption the server does not
   push them at all, and our own devices' answers and declines are never
   pushed: the ring then lasts its lifetime and ends as a missed call.
6. **Off / logout.** Remove this installation's pusher, unregister from
   the distributor, forget the endpoint.
7. **Dropped by the distributor.** The distributor's `Unregistered`
   (Foghorn sends it to every app when the user switches its push server
   or removes its account; the spec: "If the app wants to remain
   registered, it MUST register again"). With push off it is the
   confirmation of our own Unregister and only forgotten. With push on:
   the homeserver's pusher for the dead endpoint is removed (a process
   woken by the call does it at its login, `dropEndpoints`), push.json
   gets `dropped` (the token goes, a new one comes with the next
   registration), and the stand-in covers while push stays chosen: the
   app sets the background flag as for `blocked`, a woken process asks
   for the stand-in as it leaves, and the stand-in starts on `dropped`
   without the flag. The distributor is asked again once at once; after
   that once per start of the app or the stand-in (a woken process never
   registers at its start: no loop through D-Bus activation) and when
   the distributor comes back on the bus. A second Unregistered before
   any new endpoint, or a failed Register, is a refusal: no more asking
   until then, and Settings says so. The wait ends when the new
   endpoint's pusher is set (`pusher_set`, so a woken process that
   leaves before still hands over to the stand-in), and a running
   stand-in leaves once push works for every account (after a call,
   never during one). A NewEndpoint with another endpoint and no
   Unregistered (the push server moved the address) replaces the pusher:
   `push_set` names the old endpoint, which the core deletes.

8. **A dead endpoint.** A push server can lose the channel behind an
   endpoint (its own restart or expiry) while the distributor still lists
   the registration. Two ways it shows, and both get a new endpoint: the
   gateway refuses the endpoint and the homeserver deletes the pusher
   (`push_check` at the login finds it gone), or the gateway takes the
   pushes and they go nowhere, the homeserver keeps the pusher and nothing
   tells (deleting Rustrx's registration in Foghorn mends it by hand). For
   the second, the app and the stand-in compare: a rise of a room's count
   as the server keeps it (`server_notifications`, not the count Rustrx
   computes, which can be higher where the server notifies nothing) is a
   message the homeserver pushed, and with push active the push reaches
   the process holding the connector, the app included. A notifying message
   with no push from 1 min before it to 2 min after it is a miss; three in
   a row (any push ends the row), at most one counted per 10 min and none
   in the first 2 min after the login (the catch-up), mean a dead channel.
   The new endpoint: `Register` with a new
   token (the spec: a new token, a new endpoint), and once that endpoint
   is in, `Unregister` with the old one (`staleToken` in push.json until
   then: sent first, it lost against the start's own `Register` for the
   old token, still on its way, and Foghorn kept the old registration);
   the distributor's `Unregistered` for the old token is no longer ours
   and is no drop; the new endpoint's `push_set` removes the
   old pusher. Once per start, then not before 1 h, 4 h, 16 h and 24 h
   while no push came between (`renewedAt`, `renewals` in push.json);
   within that the same endpoint is set again, as before.
   A pusher found missing before the distributor is looked up, or while
   the connector's name is still being asked about (a start right after
   another Rustrx left), waits for both, and the dead endpoint is not set
   again meanwhile; a second `Register` for a token whose answer is still
   out is not sent (Foghorn answers once the push server gave the
   endpoint; the second ran into the 10 s timeout). The log says
   only that it happened, never an endpoint or a token. Settings shows what it shows at any
   registration ("Setting up: registered, waiting for an endpoint") until
   the new pusher is set: no new text.

## What leaves the phone

Not messages. The gateway and the push service learn the push address
and, per push, the room and event id, the time and the unread count: an
activity profile, not content. With ntfy and its own gateway that is one
server (one's own, if self-hosted), otherwise two. The Settings text says
so before it is switched on.

## Open points

- Leghorn is not on crates.io: a git dependency pinned to a commit on
  git.agnos.is (Xmatic pins
  `853d6e35720e5e0eccfa9c1a3a68a0e128335b73`, features `matrix`, no
  default features). The e15 build would fetch from there; the author
  decides whether that host is acceptable for the build, or whether to
  vendor it.
- After a reboot the store key (sailfish-secrets, bound to the device
  lock) is not there until the phone is unlocked: a push then can only
  say "New message".
- Two processes on one store: the woken one must hand over to the app
  the way the stand-in does (the session bus name as the lock).
- Test with Foghorn from OpenRepos on a test phone, with ntfy.sh first.

## Who holds the names (audit 0.8.4)

- **The distributor (IPC3).** Foghorn by its exact name
  (`org.unifiedpush.Distributor.Foghorn`), else the first by name; a
  name that only ends in "Foghorn" no longer wins. The one chosen first is
  kept in the data folder's push.json (`distributor`, across logouts too).
  While it is installed push stays with it, another one besides it
  included. When it is gone and another is there, push pauses and the app
  asks once per start ("Use %1 for push?", `pages/DistributorDialog.qml`);
  the window-less processes never switch and never ask.
- **The connector's name (IPC2).** When another process holds
  `org.unifiedpush.Connector.rustrx`, it is asked to prove that it is a
  Rustrx (`src/NameProof.h`: an HMAC under the data folder's `bus-secret`,
  bound to the name, its unique name and a nonce). A Rustrx on its way out
  is waited for and the name taken after it. Anyone else: no registration
  with the distributor, the pusher removed from the homeserver, `blocked`
  in push.json (so `activeOnDisk` is false), the stand-in runs while push
  stays chosen, and Settings > App says so in red under "When Rustrx is
  closed". A start that finds the name free again clears it and sets the
  pusher anew. Nothing notices a squat while no Rustrx process runs.
  Only a name that has an owner can be squatted: a free name that the
  sandbox does not let Rustrx own (no distributor installed, so no
  UnifiedPush permission; `registerService` fails with ServiceUnknown) blocks
  nothing and clears an old block. With push off the name is not looked
  into at all; switching push on looks again.
- **Reply** in a notification always goes to the app's own name
  (`net.mowerk.harbour-rustrx`, sailjail's own rule), so with Rustrx closed
  it opens the app; Mark as read and the emoji go to the connector, as their
  content is in the arguments anyway, but not while the name is held by
  another app.
- **The app's name (IPC6).** A push-woken process that finds
  `net.mowerk.harbour-rustrx` held by a program that cannot prove it is a
  Rustrx posts "Rustrx could not start" once per boot, then leaves.

## The notification check (0.9.3)

Settings > Account > Check notifications walks the way a message becomes
a notification: this phone's switch for the account, Do not disturb
(lipstick's `/lipstick/do_not_disturb`), the master rule and the
defaults, the mode when Rustrx is closed, the distributor, the
registration, the pusher on the homeserver (`push_check` asked again:
`UnifiedPush::pusherFound`) and a test push. The test push goes from the
phone straight to the gateway as a homeserver would send it
(`event_id_only`, our pushkey and app id) with a made-up room
(`!rustrx-push-test:localhost`) and event id; the gateway hands it to the
push server and the distributor, and `message()` recognises it by both
ids and fetches nothing. It proves the gateway and the distributor, not
the homeserver (the pusher line covers that). The gateway and the push
server see one more push without content, as with any message.

## The push pause (0.9.5)

With push registered, an open Rustrx out of front pauses its sync, so the
phone can rest while Foghorn holds the one connection.

- **When it pauses.** A minute (`Keys::kPushPauseAfterMs`) after the app
  leaves the front (a cover, or the screen off), for each account whose
  push is available, switched on and registered, on sliding sync. The app
  sends `sync_pause` and the core stops the account's sync service; its
  stopped state is not shown as a lost connection.
- **What resumes it.** The front; a push (the sync brings the message and
  its notification as usual); a counts-only push (a chat read in another
  client, so its notification goes at once); push going away
  (unregistered, switched off); the safety check. Each sends
  `sync_resume`. Out of front, the app pauses again a minute later.
- **What never pauses.** The core refuses while a call rings or runs (in
  the WebView or native), while this phone runs a live location share, and
  while a message or file is still being sent; the app asks again a minute
  later. The stand-in and a push-woken process never pause, and classic
  sync is left alone. A pause and a resume run one at a time
  (`sync_pause_lock`), and a resume that comes while a pause is still in
  its checks wins (`resume_seq`), so a push at the pause's minute is not
  lost.
- **The off switch.** Settings > App > Notifications, "Pause the
  connection while out of view", shown only with push chosen; on by
  default (`Keys::kPushPause` in Rustrx's own settings file). Off, a paused
  sync runs again at once and none pauses after.
- **A dead push channel.** A paused sync relies on push. The safety check
  looks every five minutes (`Keys::kPushPauseCheckMs`) and resumes a sync
  paused for half an hour of wall time (`Keys::kPushPauseSafetyMs`). It is
  a timer, so it runs only while the phone is awake: a sleeping phone does
  not wake for it, and with a dead push channel the messages wait for the
  first wakeup after the half hour (mce's wake windows, the screen, another
  app). Incoming calls while paused also depend on the push; that the
  homeserver's push rules push a ring (`m.call.invite` and the MatrixRTC
  `rtc.notification`) is being tested on the phone.
