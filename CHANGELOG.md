# Changelog

What each Rustrx release brought, newest first. The short version of the
newest release is in the [README](README.md); the release
pages on [GitHub](https://github.com/moWerk/rustrx/releases) have the notes
for every version, with the download.

## 0.9.7 (2026-12-30)

**Restricted mode.** A switch in Settings > Privacy for the stricter
encryption of MSC4153, on for new installs (if you already use Rustrx,
it stays off until you switch it on): your messages are encrypted only for
devices their owners verified, and messages from other devices are not
shown (a line says why). This phone must be verified to send; a message
that waits for that says so, with Verify this phone in its menu. Send
anyway is not offered, Element group calls are not offered in encrypted
rooms (native calls stay), and a contact's changed identity holds your
messages to their room until you review it. The settings that weaken the
protection are off while it is on and say so: saving received media,
the debug log, link previews in encrypted rooms and keeping metadata in
pictures; a plain http server is refused also on the home network. Only
with every account's data encrypted by Sailfish Secrets; on a phone
without it, it stays off. Off again, everything is as before.

**Pictures and files from bridges that left out their checksum.** Some
bridges (Beeper's) send encrypted files without the checksum that proves
them unchanged. Such messages vanished; now they show and open, and their
details say the integrity was not checked. Any other message Rustrx cannot
read shows a line saying so instead of nothing.

**Gentler on servers that limit requests.** When the server answers the
search index's history fetching with "too many requests", it now rests for
an hour and longer instead of trying again every minute all night.

**The settings search understands English everywhere.** English words
find a setting whatever the phone's language: "hide join" finds Hide
joins, leaves and changes on a German phone too.

**Quieter logs.** The Matrix library warns about every message it cannot
decrypt yet, again at each sync: thousands of lines in a few minutes on
one phone, each a write to the system log and the debug log. Now the first
three of each kind a minute are logged in full, and one line says how
many more there were. Thanks to Lowxorx for measuring it.

## 0.9.6.3 (2026-12-29)

**No more missing messages on the classic sync.** On an account that uses
the classic sync (Settings > Accounts > Classic sync, needed for Beeper),
messages that came while Rustrx was closed were notified but never showed
in their room, not even after a restart. They now do. Thanks to Tine.

## 0.9.6.2 (2026-12-29)

**Security update of the Matrix library.** matrix-rust-sdk 0.20.1 fixes
six problems in device verification (RUSTSEC-2026-0699 to 0704): among
them a homeserver slipping in its own signing key during QR verification
of your own devices, an emoji verification swapped for another one while
it runs, and in-room verification requests used to reach encrypted
history. Nothing changes in how you use Rustrx.

**Logging out takes its notifications along.** The notifications of an
account you log out of now go at once, and an old one tapped later opens
Rustrx as it is instead of an empty login page. Left-over ones from
earlier logouts go at the next start.

## 0.9.6.1 (2026-12-28)

**Send anyway.** A message held back because of an unverified device
(often a bridge's, or an old session of your own) can now go anyway:
"Send anyway" in its menu. When the device is one of your own sessions,
the message says so and its menu opens your devices, where you verify
or sign it out. Thanks to kempertom.

## 0.9.6 (2026-12-23)

**A seek bar for voice messages, audio files and videos.** Sailfish's own
slider under a voice message or sound, and at the bottom of the video
page: its dot follows the playback, a tap jumps there, a drag too.

**Bubbles with one sharper corner.** A message bubble's corners are a bit
rounder, and the corner it comes from is far less round: the bottom right
for your own messages, the top left, where the name is, for others'.
Pictures without a bubble have all four corners round.

**Mute in the room list.** A room's long-press menu offers Mute (Unmute
on a muted room) where Leave was; leaving is in Room info.

**Fixed**
- Muting a room (or any room notification choice) did not stick when the
  room's rule had been switched off before, in Rustrx's push rules page or
  in another client. Thanks to Cahoots.
- A newly muted room now leaves a "Hide muted" list at once, not at its
  next message.
- Opening Rustrx after a push notification announced that message again,
  with its sound (from the app grid also with an empty banner). Thanks to
  sopvkore.
- A pushed message whose key came a moment late could play its sound
  without showing its banner.

## 0.9.5.1 (2026-12-20)

**The volume keys reach voice messages, audio files and videos again.**
Since 0.9.4 whatever Rustrx played counted as a call to the phone's audio
policy, so the volume keys set the ringtone or call volume and the
sound stayed at one fixed level. Now it plays as media again. Thanks to
dopi04 in the forum. The price: as before 0.9.4, once something played
in Rustrx, a clock alarm or a cellular call ringing during a Matrix call
can mute the other side while it rings.

## 0.9.5 (2026-12-19)

Two wishes of the author and two pull requests by Paludan.

**Sharing what you just took**
- A photo or video taken with the camera in the last minute: an open chat offers it in a pill above the message field, "Share new photo" or "Share new video". A tap opens the send page with it, the cross on its right drops it, and it goes by itself once its minute is over. What you typed in the field becomes its caption.
- "Add more" on the send page, a button above Send and in the pull-down menu, picks more pictures or videos. Several go as one gallery message and show as a grid of thumbnails before you send. It also works for pictures and videos shared to Rustrx from other apps.

**Push and battery** (Paludan's pull request #8)
- With push, an open Rustrx stops its own connection a minute after it leaves the front (a cover, or the screen off) and lets push bring the messages. A push, a chat read in another client or Rustrx back in front starts it again. A call, a live location share or a message still being sent keeps it running.
- Settings > App > Notifications has a switch for it, "Pause the connection while out of view", on by default.

**Notifications** (Paludan's pull request #9)
- A notification never shows your own message, or your reaction from another device, as the news. When the newest is your own, it shows the count, and the message follows quietly once it is there.
- A notification with only the count offers no reaction buttons.

## 0.9.4 (2026-12-15)

The audit release, and the last of the work planned before 1.0. Since November Rustrx went from a first evening's client to calls, several accounts, push, spaces, search, export and its own sign-up; 0.9.4 went over all of it once more, as code and as a new user would meet it. From here on only reports from users and the quiet weeks before 1.0.

**The audit**
- The code: the QML pages, the C++ bridge, the Rust core and the tests searched for duplicates and dead code. 19 places now share one implementation (room rows for four lists, the logins' guard, the notice dialogs, counts and notifications of the room lists, a call's SDP, the gallery and poll history, and more), dead code is gone from the app and the core, and the test suites share their fixtures. Meant to change nothing you see, and checked on both test phones.
- The click-through: the whole app used as a brand-new user on a Jolla C2, against a test server of our own with an account service: sign-up, login, encryption and verification, two accounts on one phone, invitations and requests to join, threads, members, spaces, export, calls, settings with restarts. 41 findings. The bugs are fixed, and the questions of look and wording went to the author, whose answers are built.
- Then the behaviour that needs two phones, tested between a Jolla C2 and a Jolla Phone 2026: the few bugs that turned up there are fixed too.

**Translations**
- German, checked by the author on the phone.
- Everything Rustrx shows follows the phone's language now, also the room list's previews, notifications, the state lines in a chat ("Anna joined", "Topic changed") and Export chat.
- Rustrx in your language: open an issue on GitHub or write in the forum thread. You get a draft of the whole app in your language, with a note on where each text appears. You read it and correct what sounds wrong, and it ships with the next release, your name in About. German took about three hours of reading.

**Login, sign-up and accounts**
- After a login or sign-up in the browser, Rustrx comes back to the front by itself, and the browser page says you can close it. Cancelling on the account service's page shows no error.
- A wrong password says so plainly and closes the keyboard, so the line can be seen.
- Sign-up follows the server as you type it after "Other", and a long server name no longer runs off the button.
- Two accounts on one phone can verify each other: the request reaches the account that is not shown, and a verification survives switching accounts.
- An account with only an invitation shows the dot in the account list.

**Encryption**
- After the first login without Key-Backup, a notice leads to turning it on, once per account; the Encryption page then starts with it.
- The Recovery-Key is shown once, its groups never broken.
- "Verify this phone" with no other device leads straight to the Recovery-Key.
- Messages restored from Key-Backup, and your own verification request, no longer say "not verifiable".
- When the phone's key store is not ready after a start, Rustrx says so, asks again by itself and opens your messages as soon as it can.
- The account service's pages (deactivate the account, and others) carry a line that they may need another browser than the Sailfish Browser.

**Rooms, invitations and spaces**
- Search in a room back to a date you pick.
- The join page looks an address up when you stop typing, takes room IDs without a server part (newer rooms have them), and offers Open as soon as a room has let you in.
- The invite dialog suggests @name:your-server for a bare name.
- Invitations you declined no longer show in Left rooms, also after a restart.
- An invitation counts only on its own tab.
- Once someone you let in has joined, the room list says so instead of "asked to join".
- A new direct chat shows the person's name at once, not their Matrix ID; names stay after a member is removed or banned.
- A person's page follows a removal or ban done from it.
- Direct chats no longer offer "Listed in the room directory".
- With all accounts in one list, "Add an existing room" offers only the space's own account's rooms.

**Messages and threads**
- Voice messages say "Voice message" everywhere, not their file name.
- A thread reply in the main timeline no longer quotes the thread; a thread opened from a reply's link goes back to its first message; its message field stays put when the keyboard opens.
- An in-room verification request is no longer an unread message with a notification.
- A file the server refuses no longer holds back the messages after it; it can be sent again or discarded. Save shows only once a message is sent, and saving a file twice gives the one saved before.
- Export chat leaves out a reply's quoted fallback, as the timeline does.

**Calls and notifications**
- The volume keys set a classic call's volume. Thanks dodoradio for the report.
- The ringback plays without Qt Multimedia, so the call keeps its audio routing.
- Rustrx's own sounds are no longer muted by an alarm.
- With several accounts, a notification's title names the account.
- A push's first "1 new message" stays quiet; the banner and sound come with the message itself.
- The push rules list says "Jitsi calls" instead of a raw rule id, and the push path applies the rules to the decrypted message.

**Fixed**
- On some phones the background stand-in and push-woken Rustrx stopped at once; the missing Qt platform plugin is installed with Rustrx now. Thanks Mephisto!
- Many smaller things from the click-through, such as a room's title that did not follow its new name, and an error line written to the log twice on every room open.

**Thanks**
- Brill and Mephisto are in the credits now, in About and the README.

## 0.9.3 (2026-12-09)

**Search and export**
- Search across rooms finds older messages of encrypted rooms too: an encrypted index on the phone, filled while it charges on Wi-Fi (Settings > App > Storage & bandwidth; it finds whole words).
- Export chat writes the whole history, back to the first message, as text, a web page and JSON into Documents, pictures and files optionally.
- Danger Zone: "Export keys and log out" saves the room keys and a note, then logs out; nothing is deleted unless the keys file reads back.

**Messages**
- Mention chips over the message field: a tap removes the mention, Backspace removes a mentioned name at once.
- Code blocks in colour, for 24 languages.
- Gallery messages: several pictures or videos in one message, shown as a grid; "Send as one gallery" on the attachment page.

**Calls**
- Call rooms (Element's video rooms): a camera mark in the room list, lit while a call runs; a tap joins. They can be created too.
- Hold, and a dial pad, in the call page's button row; the dial pad works between Rustrx phones too.
- Every call starts or joins with one tap, without Element Call's lobby.
- Ringtone and message sound of your choice, also per room; ringer volume and silent mode still rule.

**Rooms, spaces and accounts**
- Hide a space's or a tag's rooms from the lists; "Hidden spaces and tags" brings them back.
- Left spaces show in Left rooms and can be forgotten.
- Restricted joins with an editable list of spaces; change a role or a permission across all of a space's rooms at once.
- Create an account in the app, reset a forgotten password, and pick a homeserver from a list.
- Settings > Account > Notifications: "Check notifications" walks through every step and sends a test push; "Push rules" shows and edits every rule.

**Appearance and privacy**
- Monochrome: names, accounts and checks in shades of the ambience's colour.
- Pictures in invitations can be switched off; it and the autoload choice are shared with your other devices.

**Fixed**
- The crash when quitting Rustrx.
- Sync could stop for good after a token refresh until Rustrx was restarted; it now starts again by itself.
- A room made with "New room in this space" now lands in the space.
- A classic call could connect without sound either way; the answer now always carries the voice codec.

## 0.9.2 (2026-12-08)

**Messages**
- Forward a message to several rooms at once.
- Edit your own poll until someone votes; Room info > Polls lists a room's open and ended polls.
- Add a caption to a picture or file that has none, or remove one.
- Send pictures and videos as spoilers; received ones show as a white box until tapped.
- Copy a picture. Reply with a voice message. Voice messages play at 1, 1.25, 1.5 or 2x, remembered.
- Emoji-only messages are drawn large; long messages fold after 15 lines.
- Removed messages in a row collapse into one line; a tap shows them.
- Undecryptable messages, removed ones and server notices each have their own small icon.
- "N hours later" between messages; the read-by list shows when each person read it.
- A floating date while you scroll.
- More slash commands, among them /notice, /knock, /jumptodate, /startdm, /myavatar, /delete, /verify and /discardsession.
- Search in a room can show only the messages that mention you.
- Web addresses in formatted messages are links too, not only in plain ones. Thanks Cahoots!

**Rooms and people**
- Filters for invitations and low-priority rooms; "Forget all" for left rooms.
- Accept or decline all invitations; invitation reasons are shown; Rustrx asks before inviting an ID it cannot find.
- Mark a chat as a direct chat; withdraw a request to join; "Rooms you share" on a person's page.
- Role badges in group chats. A tap on a direct chat's header opens the person.
- Create a room without federation, or an unencrypted direct chat behind a warning.
- "Block all invitations" where the server supports it.
- The cover counts a low-priority room only by its mentions. Thanks Sharks!

**Encryption and accounts**
- Stricter key sharing: a message to someone you verified with a new identity or an unverified device is held back with a clear reason, and you can block that device from the message.
- Verify or block single devices; a new room key; recovery with a passphrase; remove all other devices.
- Your Matrix ID as a QR code, and scanning one to start a chat.
- The person's page shows when they were last active and their local time (share yours in Settings > Account). Verified badges and the trust mark in the room header.
- Settings > Account opens with the security ring; its notifications section holds this account's switches, notifications on this phone included.

**Settings**
- Settings > App is sorted by where a setting acts: Notifications, Chat view, Room / Channel list, General appearance & behaviour, Storage & bandwidth.
- New: show formatting, send with markdown, replace emoticons, double tap reacts, Twemoji, hide event types per kind and per room, Shift+Enter from any hardware keyboard, a fallback STUN server for calls (off by default).
- Message times follow the phone's 12/24-hour setting.

**Thanks**
Sharks for the cover wish, Cahoots for the links report.

## 0.9.1 (2026-12-07)

Native MatrixRTC calls and headsets, both from Paludan's pull requests.

Calls:

- "Direct Matrix call" speaks MatrixRTC natively (Element X's calls),
  through LiveKit's WebRTC with the media encrypted as Element X does. It
  places a classic m.call call where the other side used one in the room
  in the last 30 days and never MatrixRTC. Answering an Element X ring in
  a direct chat joins natively; group calls stay on the Element Call page.
- The call page names the protocol (MatrixRTC or Matrix VoIP), plays a
  ringback tone while it rings out, ignores a hang-up tap for a second
  after the phone leaves the ear, and says "Connecting…" until the other
  side is heard and "Reconnecting…" during dropouts.
- A classic invite during a native call is answered busy. Answering over
  the lock screen or the app lock keeps the call window. A redial right
  after the other side ended no longer shows a stale "ended".
- Native calls play on the low-latency output like classic ones.

Headsets:

- USB-C, wired and Bluetooth headsets take the call, classic and native.
  A device plugged in during a call takes it; unplugging returns to the
  earpiece. A USB device's microphone is used once chosen ("First call
  with <name>: Headset / Phone", remembered per device). With a device
  connected, the speaker button becomes a route button.
- Bluetooth hands-free: the call leaves the policy's null sink, so the
  other side is heard in the headset.

Also:

- A volume key silences a ring while the call page shows it.
- The menu says "Direct Matrix call" and "Element group call".
- A typed plain-http server is refused before any request.
- The README is now a user guide; this changelog holds the release
  history.

Thanks to Paludan for both pull requests and the low-latency find.


## 0.9.0 (2026-12-06)

An inbox, search across all rooms, an app lock, the main features from
the comparison with other clients, and every bug and leftover we found
ourselves. The comparison's long tail follows in 0.9.2 and on.

Inbox:

- A row under the tabs, only while something personal waits: mentions,
  invitations and requests to join. A filled yellow bell at the right,
  under the filter icon, with the counts beside it; a tap rolls the
  list out of the row like the filter and account menus, and a tap on
  an item jumps to the message or opens the invitation or request. Read
  items leave by themselves. Mentions in encrypted rooms are found on
  the phone. With all accounts in one list, one inbox with each
  account's bar.
- Settings > App > Appearance > "Mentions in the inbox" turns mentions
  off; invitations and requests always stay.
- While you share your live location, a blinking pin sits at the left
  of the row, and the list leads to the chat.

Search:

- "Search" in the main pull-down searches the messages of all rooms:
  first what the phone has loaded, which covers encrypted rooms, then
  the server for unencrypted rooms far back. Results by room, newest
  first, the matches lit; a tap opens the room at the message, years
  back too. The search inside a room lights its matches the same way.

App lock:

- Settings > Privacy > "Lock Rustrx" asks for the phone's own security
  code or fingerprint when Rustrx starts, through the system's prompt.
  "Lock after 30 sec idle" asks again after Rustrx was out of sight for
  30 seconds. While locked, nothing of the chats shows, on the cover
  neither; calls still ring.

Rooms:

- Room tags: Room settings > Tags puts your own tags on a room, and
  "Filter by tag" in the filter menu narrows the lists to one. They are
  Matrix room tags, so Element shows them too.
- "Public rooms on other servers" in Add room or contact: browse or
  search another server's directory. The last five servers are
  remembered; a long press forgets one.
- Inviting someone to an encrypted room says whether they can read the
  earlier messages; where the room's history allows it, the keys go
  with the invitation, and those messages say who shared them.

Live location:

- Attach > Live location shares your position for 15 minutes, 1 hour
  or 8 hours, every 30 seconds, also in the background; a banner in the
  room stops it, and it ends by itself, on quit and on logout. Received
  shares show the newest position and open in a maps app. A share left
  on after a crash shows in the inbox and the room and can be stopped.
  No position ever reaches the log.

Calls:

- Direct calls play through the phone's low-latency output: about 130
  ms instead of 270 ms on the Jolla Phone 2026, 125 instead of 220 on
  the Jolla C2 (thanks Paludan for the find).
- Element Call draws smoothly (it ran at one frame a second while it
  rang), shows "Call is being established" until the other side joins,
  gets camera and microphone at once, and shows its own error screen
  when it cannot connect.

Chat:

- Code blocks get a black box with the code in white Liberation Mono,
  between the text around them; inline code too.
- All chat text is in one colour for readability; names, quotes, links
  and senders' own colours keep theirs.
- When a busy room's read marker lies further back than Rustrx has
  loaded, its unread badge says "2+": at least 2, maybe more, instead
  of a confident but wrong "2".
- GIFs play with the tap that loads them.

Notifications:

- A notification no longer waits up to 15 seconds for a message's key:
  it shows at once and fills in the text when the key arrives.
- When the push channel goes dead, Rustrx asks the distributor for a
  fresh one by itself (thanks doctorflynt for the report and the log).
- A reply typed into a notification is sent, or Rustrx says it was not.

Debug log:

- Settings > Account > "Send to the Rustrx testing room" posts the log,
  anonymised, to #rustrx-testing:matrix.org; the log itself keeps no
  names or message texts.

Fixes:

- An open room that stopped updating after a long connection drop
  catches up by itself.
- Videos the phone's hardware decoder stalls on play through the
  software decoder; one that still cannot play offers "Open in another
  app".
- Large rooms no longer download their whole state for emoji packs.
- No QML warnings in a pass through every page.

Thanks to dodoradio, Sharks, Paludan, Lowxorx and doctorflynt for the
reports, ideas and testing behind this release.

## 0.8.9 (2026-12-04)

Encrypted Element Call, video in direct calls, and a chat that tells
people apart.

Calls:

- Element Call in encrypted rooms, through the community Gecko 153
  WebView (sailfish-browser-next153 by aviarus). Sailfish OS 5.2's Gecko
  115 cannot encrypt a call, so in an encrypted room without the add-on
  Rustrx says why and how to install it, with a link to its OpenRepos
  page: install it in Storeman (with aviarus's repository enabled) or
  from that page, about 75 MB to download and 260 MB on the phone, then
  close Rustrx, open it again and start the call again. It installs
  beside the system's engine; the browser and the other apps stay as
  they are. Unencrypted rooms work without it.
- The room's chat is attached to the Element Call page: a swipe left
  shows it while the call goes on, a swipe back or the chat's call row
  returns to the call.
- Video in direct calls, as a switch on the call page: any call can turn
  it on, as Element adds video to a call, with no separate video call.
  VP8 both ways beside the sound, front and back camera, the camera off
  and on again; a ringing video call says so and offers the camera.
- While video shows, the sound goes to the loudspeaker and the screen is
  not darkened at the ear; when video stops, the sound goes back where
  it was, unless you moved it meanwhile.
- The pulley names the two kinds of call: "Direct call (Matrix VoIP)"
  nearest the finger in a direct chat, "Group call (Element Call)" above
  it (thanks Paludan).

Chat:

- Settings > App > Appearance > "Chat text size": nine steps for the
  chat's text and bubbles, from Microscopic to Gigantic, with Large, the
  size so far, as the default (thanks Sharks, and dodoradio for keeping
  Large the default).
- Senders told apart in group rooms: the first message of a run shows
  the sender's name and picture beside the bubble. Direct chats stay
  plain (thanks Sharks).
- Every person's name has a colour of its own, the same everywhere it
  shows: sender names, reply quotes, read receipts, the details, the
  typing line, mentions, thread summaries, members, who reacted, a
  person's page, search results.
- The room header is mirrored: the picture at the left, the name beside
  it, the description under it. In a direct chat the name takes the
  partner's colour.
- Own messages sit at the right edge, without your own picture (thanks
  Paludan).
- Others' messages keep a gap on the right as wide as the one left of
  your own, so the two sides never line up.
- Own messages show their state with checkmarks in the time row instead
  of "read by": a clock while sending, one check once the server took
  it, two once it came back through the sync, two green checks once
  someone read it, with the readers' names after them.
- Picture messages: the picture's width limits its time row, so a long
  row no longer pushes your own picture off the right edge. On pictures,
  videos, stickers and files a tap on the content opens it, and a tap
  elsewhere on the row shows the details, as on text. A picture opened
  from the chat is alone in the viewer, and a swipe back returns to the
  chat; swiping through a room's pictures stays in Media and files.

Camera and video:

- The camera records video in the largest 16:9 size it offers (1080p on
  the Jolla C2, 1440p on the Jolla Phone 2026), stops at 10 minutes and
  plays the stock camera's start and stop sounds; it remembers whether
  it was on photo or video.
- The video player is left with a swipe up or down.

Settings:

- Settings > Account > Debug log says how far back the log reaches
  before you share it ("It goes back to …").
- A note under a page button that wraps is held to the button's width,
  so no lone word sits on its last line.

Thanks to Sharks, Paludan, Lowxorx and dodoradio for the reports and
ideas behind this release.

## 0.8.8 (2026-12-02)

Chat effects, an emoji and sticker pack editor, jump to a date, and the
core on matrix-sdk 0.20.

Chats:

- Chat effects, as Element has them: confetti, fireworks, rainfall,
  snowfall, space invaders and hearts over the chat when a new message
  brings them, by its emoji or its Element effect type, never for older
  messages. /confetti, /fireworks, /hearts, /rainfall, /snowfall and
  /spaceinvaders send what Element sends. Off switch: Settings > App >
  Appearance > "Chat effects".
- A tap on a message shows its details in place of its time, as Jolla
  Messages does: the full date and time, the sender's Matrix ID, sent or
  read for your own, the encryption, "edited" (a tap opens the edit
  history) and the names of those who read up to it. A second tap hides
  them; a double tap still replies.
- A tap on a sender's name mentions them in the text field.
- The "More…" page shows the whole message as it looks in the chat, with
  every action in view below it.
- "Jump to a date" on a room's page: a loaded day at once, an older one
  looked up on the server, its first message marked; "↓ Newest" brings
  the live room back.
- The picture viewer swipes between a room's pictures, in the chat and in
  Media and files, and a swipe down leaves it, as in the Gallery. Save
  moved into its push-up menu.
- Send and the emoji button stay at the bottom of a long message, resting
  on the text field's underline, also while editing.
- A room whose newest message is longer than the screen opens at its end
  with the message field in view.
- Editing an /me keeps it an /me, and custom emoji in an /me go out as
  pictures.

Emoji:

- "Emoji and sticker packs": your own pack and the room packs you may
  change. Create, rename and remove packs; add, rename and remove images,
  each as emoji, sticker or both; switch a room's pack on for every room.
- Settings > Account has a "Custom emoji" section with "Create emoji from
  image" (was "Make custom emoji") and "Emoji and sticker packs".

Settings and rooms:

- The settings search opens from a magnifying glass beside the tabs, in
  place of the search line at the top of every page.
- Settings > Account > "Left rooms": the rooms you left or were removed or
  banned from, with when. A tap shows their history read only where the
  server allows; Rejoin where the room's join rule allows it, and Forget.
- With several accounts, starting a chat, creating a room and searching
  say which account acts ("as …"), and the all-accounts list answers every
  account's requests to join, each through its own account.

Trust:

- Verification says what it waits for and from whom (the other person,
  or your own device by name), and after a while what to do if nothing
  happens, and that going back and starting again is safe.
- A verification you asked for no longer stalls when the other side
  starts the emoji comparison first (thanks dodoradio for the log from
  Beeper).
- A scanned QR code with the wrong keys is named as such.
- Removing a device on a server that confirms through its sign-in page
  opens that page in the browser and finishes the removal on return.

Push and background:

- A distributor (Foghorn) installed after "Keep running in the
  background" was chosen for lack of one now takes over, also while
  Rustrx runs (thanks Cahoots).
- A push registration that Foghorn drops, for example after switching
  its provider, is handled: Rustrx registers again, and the background
  stand-in covers meanwhile (thanks projectmoon).
- An update installed while Rustrx runs no longer mixes old and new: the
  background stand-in restarts, and an open Rustrx asks to be closed and
  opened again (thanks Cahoots).

Media:

- "Save received media" also saves what is decrypted later, and a file
  that reaches several accounts only once.
- A picture Rustrx cannot take the location and camera data out of
  (HEIC, for example) is not sent while Settings > Privacy > "Leave out
  when sending" asks for that, with a note.
- A file shared into Rustrx is copied in the background, so the screen no
  longer freezes.

Fixes:

- With "Show who is typing above the message field" off, its line no
  longer lies over the newest message (thanks dodoradio).
- A direct chat's online dot in the room list now shows on accounts with
  sliding sync too: the person's presence is fetched when the chat opens
  and for the five most recent direct chats; a stale dot goes out.
- Unread counts in busy rooms no longer grow with every visit, and a room
  whose unread messages lie far back opens at its newest message.
- A room no longer says "No messages yet" while it is still loading.
- A room whose emoji packs cannot be fetched (very large rooms) is asked
  again only after a growing pause, not on every open.

Under the hood:

- The core moved to matrix-sdk 0.20. The first start after the update
  fetches each room's history again, so the first open of each room is
  slower once.
- Rustrx frees memory after you leave a room.

## 0.8.7 (2026-12-02)

Trust, media, the settings search, and the first outside code
contribution.

Trust:

- When someone's identity is reset, an encrypted room they are in shows a
  banner. Their page offers Verify, Withdraw verification (if you had
  verified them) or Dismiss the warning.
- A room's page says how many members have a device they did not verify,
  and a person's page lists their devices, each marked when its owner did
  not verify it.
- Verification by QR code, both ways ("Show my code", "Scan their code"),
  next to the emoji comparison.

Media:

- "Media and files" on a room's page: its pictures and videos in a grid
  and its files in a list, loaded in bounded steps, older ones on
  request; they open and save from there.
- Settings > App > Behaviour > "Load pictures and videos automatically":
  Always, In private rooms only (direct chats and invite-only rooms) or
  Never. Held ones show "Tap to load"; your own always show.
- Settings > Privacy > "Link previews": Off, Unencrypted rooms only (the
  default) or Everywhere. A card with the page's title and picture under
  a message's first link. Your server fetches the page, so it learns the
  link; the link is never logged.
- "Save" (was "Save to Downloads") puts a file where it belongs: pictures
  into Pictures, videos into Videos, sound into Music, documents into
  Documents, each under Rustrx; voice messages and anything whose name and
  content disagree into Downloads (thanks doctorflynt).
- "Save received media", opt in: Settings > App > Behaviour for the whole
  app, and a room's own choice on its page (Default, Save, Do not save).
  Only what others send after it went on, up to 20 MB each; where
  pictures wait for a tap, they are saved once loaded (thanks
  doctorflynt).
- "Create emoji from image": a picture from a picture's menu in the chat,
  or from the gallery on Settings > Account. A square crop, a shortcode,
  at most 256 px, into your own pack (thanks dodoradio).
- The camera records videos too: "Take a photo or video" in the push-up
  menu, a photo/video switch beside the shutter as in Jolla's camera, the
  time at the top while recording. A recorded video goes out as one from
  the gallery: metadata stripped, smaller when the setting asks for it.
- The push-up menu has three entries instead of four: "Send a file" is a
  row on the "Send media or file" page, beside Pictures, Videos and
  Location.

Chats:

- A long press on a link opens the message's menu instead of the link; a
  tap still opens it (thanks doctorflynt).
- "Select" in a message's menu: select several messages to forward,
  delete or copy together.
- "Location" on the push-up menu's media page sends where you are, with
  its accuracy, no map. A location in the chat shows its coordinates, and a tap opens
  it.
- Status: Settings > Account > Status (Automatic, Online, Away, Offline)
  and a status message. A person's page shows their status, and a direct
  chat's picture in the room list a dot while the person is online or
  away, where the server tells (sliding sync carries no presence of
  others).

From Lowxorx (pull request #5, the first outside code contribution):

- More slash commands: /myroomnick (your name in this room), /unflip,
  /whois (opens the person's page), and /j, /goto, /part, /remove and
  /roomnick as other names for /join, /leave, /kick and /myroomnick. In a
  thread, the commands that act on the whole room are left out.
- "Read by" no longer names the message's sender.
- Settings > App > Appearance > "Show who is typing above the message
  field". Off, it stays in the room's header.

Room list:

- "Filter by space" in the filter menu: one space's rooms and those of its
  subspaces, in every tab but Spaces. The row names the space; its cross
  ends the filter.
- "Unread" and "Mentions" in the filter menu show only the rooms with
  unread messages or with a mention of you.
- The filter icon pulses while the filter menu is open, a hint that a tap
  there closes it.

Settings:

- "Search settings" as the first line of every settings tab and page
  (but Link a new device, while its QR flow runs): a
  page with all settings, narrowed as you type, by name, description,
  hints, choices and the tab, section and page names ("Priv" finds all of
  Privacy). A tap jumps to the setting and lights it for a second;
  nothing is changed from the search. Settings hidden at the moment are
  left out.

Calls:

- Settings > App > Behaviour > "Pause music during calls", on by default:
  music and other players that play pause while a call rings or runs, also
  during Element Call, and only those play again 2 s after it ends.

Fixes from the checks on the Jolla C2:

- A location row shows its coordinates, not the raw geo URI, and a sent
  location's text reads "Location: <lat>, <lon>".
- The crop square of a new emoji is removed only after the crop dialog is
  gone.
- Verification texts no longer speak of emoji only ("Verified.", "Accept
  to verify, by emoji or QR code.").
- The space filter page no longer logs a colour warning, and a missing
  emoji pack on the server is no longer logged as an error.

Rustrx now asks for the Location permission, so Sailfish asks once after
the update to confirm the permissions.

## 0.8.6 (2026-12-01)

Features inspired by the popular clients (Element X, Element Web, nheko,
FluffyChat, Fractal and Cinny) that Rustrx had not thought of or needed so far.

Chats:

- "Search in this room" on the room's page: filters the loaded chat by
  text, sender name or user ID, also in encrypted rooms, and loads older
  messages on request. A tap goes to the message.
- A long press on a reaction shows who reacted, each reaction with its
  people.
- Polls: "Create a poll" on the room's page (a question, two to twenty
  answers, one or several choices, votes shown while open or only at the
  end) and "End poll" for your own. A vote on a multiple-choice poll adds
  or removes one answer instead of replacing the vote. A poll whose votes
  show only at the end hides its counts until then; your own vote still
  shows.
- "Quote" (below More… by default) puts "> Sender: text" into the message
  field.
- "Edit history" on an edited message: its versions, newest first.
- Edit changes the caption of a picture, video, file or audio message and
  keeps the file.
- Voice messages play at 1x, 1.5x or 2x, a toggle on the player after the
  first tap.
- "Export chat" on the room's page: the loaded chat as plain text into
  Documents.
- Pictures and videos show a blurred preview (blurhash) while they load,
  and the ones Rustrx sends carry one.
- Settings > App > Behaviour > "Hide joins, leaves and changes". Removals
  and bans still show.
- Room changes read as words ("Roles and permissions changed", "Who can
  join changed") in the chat, Select text and Export chat, and profile
  changes name the person ("Anna changed their name to Bo"), with the
  user ID only beside a shared name.

Composer:

- "/" lists the matching commands with a line each as you type, now 21 of
  them. New: /ban, /deop, /ignore, /kick, /leave, /lenny, /msg, /op,
  /roomname, /spoiler, /tableflip, /unban, /unignore. Commands your role
  does not allow are hidden and refused, the list follows a changed role
  at once, and /leave and /ignore run after a countdown.
- The suggestion list is up to seven rows high and scrolls beyond, so "/"
  shows every matching command, not only five.
- ":" and a few letters suggests emoji, your custom emoji first; "#"
  suggests rooms and links them.
- A message with @room in a group, where you may notify the room, goes
  after a countdown ("Notifying everyone in the room"), so you can still
  stop it.
- With a hardware keyboard, Settings > App > Behaviour > "Send with a
  hardware keyboard" sets the send key (Off, Enter while the slide-out
  keyboard is open, or Ctrl+Enter), and Up in an empty message field
  edits your last message.

Rooms:

- "Mark as unread" in a room's long-press menu (a badge without a number
  until you read it), and "Mark all as read" in the room list's pulley.
- Searching other servers' room directories: the join page's "Directory"
  takes another server, and a typed name that is no server name is
  refused instead of searching your own.
- An invitation's menu has "Decline and block", which also ignores the
  person who sent it.
- "My name in this room" and "My picture in this room" on the room's page,
  for that room only.
- "Delete my messages" on the room's page: off, or after 1 day, 1 week or
  1 month, your own messages there once they are that old, while Rustrx
  runs.
- People you invite can read the room's earlier encrypted messages where
  its history is shared.

Notifications:

- Settings > App > Notifications holds your account's rules on the
  server: the default for direct chats and for groups, @room mentions,
  invitations, calls, and Keywords.

Account:

- Devices can be renamed (Settings > Account > Devices, from a long
  press). This phone shows "This phone" on a line of its own under its
  name.
- Account management on the Account tab: "Change password" (or the
  account service's page where the server has one) and "Manage account".
  "Deactivate account" sits under Danger Zone and takes the password,
  after which the phone forgets the account.

Calls:

- Element Call joins only after you tap Call on the first-call notice.
  Before, it could join, and ring the other side in a direct chat, while
  the notice was still open.

Security, the open items of our own audit, done or decided (the record in
[docs/audits](docs/audits/README.md) is updated):

- A room opened from another app's `matrix:` or matrix.to link sends no
  read receipt until you touch or scroll it, also when it was open
  already. Notification taps and rooms opened in Rustrx read as before.
- A browser login that comes back with an error (which another app on
  the phone can send) shows "The login in the browser was interrupted.
  Please try again."; the raw error goes to the log only.
- The message HTML cleaning handles bare ampersands and entities in
  attributes, reads attributes in one pass, and removes nested reply
  fallbacks in linear time.
- With the debug log off, only warnings reach the system journal; log and
  voice files are private to Rustrx.
- A crash note in the log names the place and the first 40 characters,
  the full text only with `RUSTRX_LOG`.
- The core deletes an uploaded file only from its own outgoing folder.
- The event callback is guarded, and an event that cannot be read is
  dropped.
- The push gateway is decided only by a real answer from the server; no
  answer is tried again, then guessed and asked again at the next login.
- The test hooks' password login and add-account need the test setup's
  token.
- Sender pictures unused for 30 days are swept from the cache.
- A dependency check (cargo-deny) runs nightly; curve25519-dalek 5.1.0.

Speed:

- The core is built with a release profile (opt-level 3, one codegen
  unit, thin LTO). On the Jolla C2 the library went from 84.9 to 57.9 MB,
  the memory in use from 45 to 34 MB, and a cold start reaches sync in
  340 ms instead of 460 ms.
- The performance audit's other open items: some measured and left as
  they are, ten found fixed already, a few still open; its record is
  updated.

## 0.8.5 (2026-11-29)

Chats:

- A message's long-press menu in your own order: Settings > App >
  Behaviour > "Longpress option order" is a list to drag, with More… as
  one of its lines. The entries above it go into the menu as far as the
  chat's height has room for them, the rest onto the More… page.
- "Copy text" is one entry, so pictures and files with a caption have it in
  the menu too.
- Voice messages in one tap: recording starts as soon as the recorder
  opens, and the recorder has Pause, Discard and Send. A paused recording
  leaves no gap in the file (thanks Tealk).
- A message that could not be encrypted because the server did not answer
  says so: "Could not set up encryption with the other side, the server
  did not answer". Key requests that go through other servers get more
  time.

Calls:

- "Ring me in this room" on each room's page. It starts on in rooms of two
  and off in groups, and stays as it is when more people join. Off, a call
  there is a quiet notification with Answer and Decline.

Rooms and settings:

- Leaving a room or space is a button at the end of its page, no longer
  the pulley entry nearest the finger, and the pulley starts with Call
  (thanks dodoradio).
- What cannot be undone sits under its own "Danger Zone" header at the end
  of a page: leaving a room or space, logging out, resetting encryption, a
  new recovery key, and lowering your own role in a room.
- The Account tab is called "Accounts" when there is more than one.

Background:

- Rustrx drops the sandbox permission to start services (AppLaunch). The
  app and the stand-in write a request file in their own config folder,
  and two systemd user path units start the stand-in or the app on it.
  Because the permissions change, Sailfish asks once after the update to
  confirm them.

## 0.8.4 (2026-11-27)

Calls:

- An incoming call opens the call page full screen with Answer and
  Decline, as the phone app does: with Rustrx closed, behind other apps,
  and over the lock screen, in a window of its own that is answered
  without unlocking and shows nothing else of Rustrx.
- Settings > App > Behaviour > "Force Call UI in front on incoming calls"
  (on by default) turns that off: a ring is then its notification only.
- Calls ring with Rustrx closed on phones with a push distributor
  (Foghorn). Before, such a call came only as a message line. The caller's
  hangup ends the ring in encrypted rooms.
- A call nobody answered leaves one "Missed call" notification, as the
  phone app's, whose tap opens the room, and no message line for it.
- The ring lasts as long as the invite is still valid, not a flat minute,
  and the caller waits 10 s past the invite's lifetime, so an answer that
  arrives late on two slow servers still connects.
- Calls ring only in rooms of two. In a group, a call is a quiet
  notification with Answer and Decline, with no ringtone and no call
  page. (0.8.5 turns this into "Ring me in this room", a switch per
  room.)
- Calls go through the server's relay by default (Settings > Privacy).
- An Answer on a ring that is already over opens the room and starts
  nothing.
- "Call again" shows only for a call placed on this phone, never over the
  lock screen, and a call placed here that failed keeps "Call again" and
  "Close".
- A call no longer hangs in "Connecting" when the audio could not start
  after the wait for the relay's credentials.
- On phones whose proximity sensor reads "near" at once (the C2), the
  call page goes dark at the ear only after the sensor has said "far"
  once in that call.
- Only the invitee's answer and candidates count before a call is
  answered; the other side's SDP is capped at 64 KB, its candidates at
  200 a call, and only its first Opus audio stream is played.
- The log names the ICE candidate types and the pair in use, never an
  address.

Background and push:

- The background stand-in no longer starts without a saved login, and a
  tap on the icon while it leaves opens the app instead of nothing.
- Answer and Decline on a call notification work with Rustrx closed.
- Reply, emoji and Mark as read on a notification work with push on but
  no distributor installed.
- A ring the stand-in posted and the app took over ends with the call,
  ringtone included.
- A stand-in that finds Rustrx already running leaves at once instead of
  waiting 10 s.
- `systemctl --user stop` and the session's end run the normal quit, so
  the session is saved and the stores are closed.
- The stand-in's Quit is taken only while its background line is up.

Security, from our own audit (the record is in
[docs/audits](docs/audits/README.md), and the
[security review guide](security-review-guide.md) is updated from it):

- Notification actions (Reply, emoji, Mark as read, Answer, Decline) are
  taken only from a process of the same user and only for a notification
  Rustrx has up.
- Reply always goes to Rustrx's own name. Another program holding
  Rustrx's push name must prove it is Rustrx; if it cannot, push pauses,
  the background stand-in takes over, and Settings shows it in red.
- A second launch hands the stand-in over with a proof of a secret, not
  a plain call; a push-woken Rustrx that finds its name held by another
  program says "Rustrx could not start", once per boot.
- The push distributor is matched by its exact name, and a new one needs
  your yes once ("Use %1 for push?").
- Plain http servers are taken only on the phone itself and the home
  network, whether typed, found through `.well-known` or in a QR code.
- Link a new device opens the new device's consent page only on your
  account service's own host.
- A browser login (single sign-on, OAuth) that ends in another account
  than the one typed is logged out and refused.
- Another person's verification request comes as a notification first,
  naming their user ID, and opens on a tap.
- New installs keep the store key in a Sailfish Secrets collection with
  a name of their own; a refusal by Secrets has its own state on the
  Account tab.
- No new store key is made while Secrets' answers contradict each other;
  with an encrypted store and no key, Rustrx asks before starting over,
  and the old stores are moved aside, never deleted.
- `session.json` is removed only when the key really cannot open it.
- A sign-out that the server makes final wipes the messages and media on
  the phone; every other kind keeps them for a login again.
- Element Call gets only the capabilities a call needs, not everything it
  asks for.
- Pictures are decoded only as JPEG, PNG, GIF or WebP, by their bytes,
  each by its own decoder; anything else is a file.
- A picture larger than 40 megapixels is not decoded at all, and
  notification icons render at 256 px at most.
- Received audio and video that is a playlist fetches nothing.
- A message that would draw more than 200 000 characters (deeply nested
  lists did) shows "Message too long to show".
- Message HTML renders about twenty times faster on long input.
- Custom emoji: at most 64 per message, four downloads at a time, none
  above 256 KiB.
- A picture larger than 20 MB by its message shows "Large file, tap to
  load", and the media folder is swept again after every 50 MB written.
- Files open only when name and content agree on a safe kind; the rest is
  saved, with its name cleaned of bidi and zero-width characters.
- A link whose text names another address than it opens asks first.
- A room link from another app waits for "Look up".
- People who share a display name show their user ID beside it, in the
  chat, quotes, the room list and notifications.
- Forwarding a file from an encrypted room into an unencrypted one
  uploads a fresh copy, so the file's key stays out.
- Collected logs go to the share sheet from Rustrx's own cache, with no
  copy in Downloads.
- Key exports are written privately and copied without following a link;
  a second export on the same day gets a new name.
- Privacy settings (receipts, typing, presence, notification text,
  invitations from strangers, the last room, search history) moved out of
  dconf into Rustrx's own settings file; the debug switches act only on
  a test setup.
- URL queries, tokens, server error bodies and command values are cut
  from every log line, core and app.
- Shared files each go into a folder of their own, written new, under one
  size cap.
- The QR scanner no longer crashes the app on some noisy camera frames.
- Cache files are named by a hash of their ids, so two rooms or emoji can
  never share one.
- A file saved to Downloads cannot be redirected through a planted link.
- Sent voice messages and prepared uploads are swept from the cache.
- The password field is emptied after a login.
- `url` 2.5.9.

Chats:

- Quick reactions show only emoji and short text, and nothing runs over
  the buttons beside them (thanks dodoradio).
- Closing the pulled-up menu in a chat no longer makes the chat bounce,
  and reaching the bottom no longer loads older history (thanks
  projectmoon).
- Jumping to the first unread message shows the small loading indicator
  at the top of the chat, not a large one over the messages (thanks
  projectmoon).

## Older releases

0.8.3 and earlier are described on their
[GitHub release pages](https://github.com/moWerk/rustrx/releases).
