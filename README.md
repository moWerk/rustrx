# Rustrx

<img src="icons/rustrx-512.png" alt="Rustrx icon: a rainbow flag of connecting fibres on the dark Sailfish app shape" width="256" align="right">

A native Matrix client for Sailfish OS, with a Silica interface on top of
[matrix-rust-sdk](https://github.com/matrix-org/matrix-rust-sdk), the library
behind Element X.

The name is Rust and Matrix mushed together. The icon is a rainbow flag of
connecting fibres, because Rust.

<br clear="right">

![Rustrx 0.9 on the Jolla Phone 2026: the inbox row under the tabs with the live location pin, "1 mention, 1 invitation" and the yellow bell; the inbox rolled out with the mention and the invitation; search across all rooms with the matches lit and grouped by room; code in black boxes inside a chat message; the app lock's system prompt "Unlock Rustrx" over "Rustrx is locked"](screenshots/rustrx-0.9-new.jpg)

![Rustrx 0.9 on the Jolla Phone 2026: a group room with each sender's name and picture in their colour; the testing room with posted debug logs and a code test; a room's menu and info page; Settings > Privacy with "Lock Rustrx" and "Lock after 30 sec idle"; Settings > App with avatar corners and the chat text size](screenshots/rustrx-0.9-chat-settings.jpg)

**Contents:**
[Why Rustrx](#why-rustrx) ·
[What's new](#whats-new-in-094) ·
[Features](#features) ·
[Install](#install) ·
[Reporting problems](#reporting-problems) ·
[For developers](#for-developers) ·
[Credits](#credits) ·
[Changelog](CHANGELOG.md)

## Why Rustrx

- **Native Sailfish.** A Silica app that looks and behaves like the rest of
  the phone: pulley menus, pages, the cover, the events view.
- **A trusted core.** matrix-rust-sdk, the well maintained library behind
  Element X, does sync, end-to-end encryption, key backup and device
  verification. Rustrx is the Sailfish part around it.
- **End-to-end encryption.** Encrypted rooms, verification by emoji or QR
  code, the recovery key, and a local store that is encrypted too.
- **Calls.** 1:1 voice and video calls with Element and nheko, ringing full
  screen like the phone app, and group calls through Element Call.
- **Many accounts.** As many as you like, each notifying on its own, apart
  or all in one list.
- **Push without Google.** UnifiedPush through a Sailfish distributor, or a
  small background stand-in when there is none.

## What's new in 0.9.6

- **0.9.6.3: no more missing messages on the classic sync.** Messages that
  came while Rustrx was closed now show in their room (thanks to Tine).
- **0.9.6.2: security update.** matrix-rust-sdk 0.20.1 fixes six problems
  in device verification; logging out also takes that account's
  notifications along.
- **0.9.6.1: Send anyway.** A message held back because of an unverified
  device (often a bridge's, or an old session of your own) can go anyway
  from its menu (thanks to kempertom).
- **A seek bar** for voice messages, audio files and videos: the dot
  follows the playback, a tap or a drag jumps there.
- **Bubbles with one sharper corner**, where the message comes from:
  bottom right for your own, top left (the name) for others'.
- **Mute in the room list:** a room's long press offers Mute where Leave
  was; leaving is in Room info.
- **Notifications:** muting a room sticks, a muted room leaves "Hide
  muted" at once, and opening Rustrx after a push no longer announces the
  message a second time (thanks to Cahoots and sopvkore).

Every detail, and all earlier releases: [CHANGELOG.md](CHANGELOG.md).

## Features

Settings has four tabs: **Account** (called Accounts once there are
several), **Privacy**, **App** and **About**. The magnifying glass beside
the tabs searches every setting and takes you to it.

### Chats and messages

- **Markdown** text, replies that quote what they answer, and spoilers
  (`||text||`, covered until tapped).
- **Reactions** with any emoji or text. A long press on a reaction shows
  who reacted.
- **Message details:** a tap on a message shows the full date and time,
  the sender's Matrix ID, the encryption and who has read it. A second tap
  hides them.
- **A double tap** on a message replies, or adds ❤️ with Settings > App >
  Chat view > "Double tap reacts". A tap on a sender's name mentions them.
- **Read state** of your own messages: a clock while sending, one check,
  two checks, and two green checks with the readers once someone read it.
- **Readers** as names, small pictures or both: Settings > App >
  Chat view > "Read by markers".
- **Threads:** "Reply in thread" in a message's menu. A thread opens on its
  own page with its own text field. The room's threads are on its page.
- **Polls:** "Create a poll" on the room's page, with two to twenty
  answers, one or several choices, and votes shown live or only at the end.
  Your own poll can be edited until someone votes. "Polls" on the room's
  page lists the room's polls, open and ended, with their votes.
- **Pinned messages:** a pill under the header steps through them.
- **Failed messages** show in red; a tap sends them again.
- **Edit and remove** your own messages, captions included (add a caption
  to a picture or file that has none, or remove it). "Edit history"
  shows every version of an edited message.
- **Long-press menu:** reply, quote, copy, copy a picture, save, select
  text, select several messages, forward (to several rooms at once with
  "Choose several" in the room picker's pull-down menu), copy a link, view
  the source, pin, report, and cancel a running upload.
- **Your own menu order:** Settings > App > Chat view > "Longpress option
  order". Drag the entries and the More… line where you want them.
- **Senders told apart:** in group rooms the first message of a run shows
  the sender's name and picture. Every person's name has its own colour,
  the same everywhere it shows. Group chats show role badges, and a tap on
  a direct chat's header opens the person's page.
- **Code** shows in a black box in a monospace font, inline code too.
  Code blocks are in colour, for 24 languages.
- **Link previews** as a card with the page's title and picture:
  Settings > Privacy > "Link previews" (Off, Unencrypted rooms only, or
  Everywhere). Your server fetches the page, so it learns the link.
- **Slash commands:** "/" lists every matching command with a line on what
  it does, only those your role allows. Among them /me, /spoiler, /shrug,
  /notice, /invite, /kick, /ban, /op, /topic, /myroomnick, /whois, /knock,
  /startdm, /jumptodate, /myavatar, /disinvite, /delete, /verify, /acl and
  /md, /discardsession, /blockinvites and /allowinvites.
- **Completion:** "@" for people, ":" and a few letters for emoji (your
  custom emoji first), "#" for rooms.
- **Mention chips** over the message field: a tap removes the mention, and
  Backspace removes a mentioned name at once.
- **A countdown** before an @room message, /leave and /ignore, so you can
  still stop them.
- **Chat effects** as in Element: confetti, fireworks, rainfall, snowfall,
  space invaders and hearts. Off switch: Settings > App > Chat view >
  "Chat effects".
- **Drafts** are kept per room and per thread, unsaved edits too.
- **A room opens** at the first unread message, or at its end when nothing
  is unread.
- **Jump to a date** on the room's page, also back past the loaded history.
  "↓ Newest" brings the live room back.
- **Room changes read as words** ("Who can join changed"), and profile
  changes name the person ("Anna changed their picture").
- **Hide joins, leaves and changes:** Settings > App > Chat view, each
  kind on its own, and a room's own choice on its page. Removals and bans
  still show.
- **Export chat** on the room's page: the whole history, back to the first
  message, into a new folder in Documents as plain text, a web page and
  JSON. "Pictures and files too" adds them.
- **Delete my messages** on the room's page: your own messages there after
  1 day, 1 week or 1 month.
- **Hardware keyboard:** Settings > App > Chat view > "Send with a hardware
  keyboard" (Off, Enter, Shift+Enter or Ctrl+Enter). Up in an empty field
  edits your last message.
- **Message looks:** emoji-only messages are drawn big, long messages fold
  at 15 lines with "Show more", runs of removed messages show as one line,
  "N hours later" marks a long pause, and the day shows at the top while
  the chat scrolls. Settings > App > Chat view: "Send with markdown",
  "Show formatting", "Replace emoticons with emoji".
- **Emoji** as Twemoji pictures (or the phone's own emoji font: Settings >
  App > Chat view > "Twemoji"), with a picker in the keyboard's place and
  your five most used on top.
- **Custom emoji and stickers** from Matrix image packs. A custom emoji you
  see can be added to your own from the message's menu.
- **Create emoji from image:** from a picture in the chat, or Settings >
  Account > Custom emoji.
- **Emoji and sticker packs:** Settings > Account > Custom emoji. Edits
  your own pack and the room packs you may change.

![Rustrx 0.8.9 on the Jolla Phone 2026: a room with names, reply quotes and read-by names in each person's own colour and two checks on own messages; AsteroidOS with the sender's picture and coloured name at the start of each run, others' messages keeping space on the right; an own picture post at the right edge with its details open, read by many in their colours, and others' read-marker pictures with "+7"](screenshots/rustrx-0.8.9-chat.jpg)

### Rooms and spaces

- **Tabs:** Rooms, People, Favs and Spaces, paged like Jolla's Settings.
  Settings > App > Room / Channel list can merge Rooms and People into one
  Chats list and switch the Favs and Spaces tabs off.
- **Room rows** show the picture with the unread count, an "@" while a
  mention waits, one to three lines of the last message and its age.
- **Status icons** on the rows: a star for favourites, a stop sign for
  muted rooms, a lock for encrypted ones, a check when your last message
  was read, and a dot on a direct chat while the person is online or away.
- **Long press** a room to favourite it, mark it read or unread, or leave.
  "Mark all as read" is in the pulley.
- **The filter icon** at the tabs: sort by activity, unread or name;
  favourites on top, low priority at the bottom, hide muted; only Unread,
  only Mentions, only Invitations, only Low priority; "Filter by space";
  "Filter by tag"; and a search.
- **Hidden spaces and tags:** a space's or a tag's rooms can stay out of
  the lists. Settings > App > Room / Channel list > "Hidden spaces and
  tags" brings them back.
- **Add room or contact** (pulley): search people and public rooms, or type
  a #alias or @user. Your recent ones stay at hand.
- **QR codes:** "My QR code" there shows your Matrix ID as a QR code, and
  "Scan a QR code" reads someone else's to start a chat.
- **Public rooms on other servers:** browse or search another server's
  directory. The last five servers are remembered.
- **Join pages:** a room shows what it is before you join or ask to join.
  A request to join can be withdrawn.
- **Joining by part of a name** searches the public directories of your
  server and matrix.org, or another server you name.
- **Invitations** sit on top, with the reason where one was given. Their
  menu has Decline, "Decline and block", and with two or more "Accept all
  invitations" and "Decline all invitations".
- **New rooms and spaces:** who can join, an address, encryption, "Only
  people on" your server (no other server can ever join), or a call room.
- **The room's page:** picture, name, topic, address, encryption, members,
  invite, favourite, low priority, "Direct chat", its own notification
  level, ringtone and message sound, "Search in this room", "Jump to a
  date", "Media and files", "Export chat", "Polls", "Create a poll" and
  Tags.
- **A person's page:** their role, status, when they were last active,
  their local time where they share it, their devices and "Rooms you
  share".
- **My name in this room** and **My picture in this room**, for that room
  only.
- **Moderation** as the room's power levels allow: roles, muting, removing,
  banning (from a whole space too), revoking invitations, removing
  someone's recent messages, who may do what (taking part in calls too),
  history visibility, guests, the directory, server access lists and room
  upgrades. A role or a permission can be changed across all of a space's
  rooms at once.
- **Join notices** for moderators: Settings > App > Notifications >
  "Notify on joins to your rooms".
- **Spaces:** a tab with your spaces, their rooms and subspaces. Make
  spaces, add and remove rooms, leave a space alone or with its rooms.
- **Who can join:** invited only, ask to join, members of the spaces you
  list, or anyone. Requests to join notify and wait in a list to accept,
  decline or ban.
- **Left rooms:** Settings > Account > "Left rooms", left spaces too. Read
  their history where the server allows, Rejoin, Forget or "Forget all".
- **History for new members:** inviting someone to an encrypted room says
  whether they can read the earlier messages, and shares the keys where
  the room allows it.
- **Links:** `matrix:` and matrix.to links open in Rustrx.
- **Danger Zone:** what cannot be undone sits under its own header at the
  end of a page, such as leaving a room, logging out or resetting
  encryption.

### Inbox and search

- **The inbox** is a row under the tabs that shows only while something
  personal waits: mentions, invitations and requests to join.
- **A tap on the bell** rolls out the list. A tap on an item jumps to the
  message or opens the invitation. Read items leave by themselves. While
  you share your live location, a blinking pin in the row leads to the
  chat.
- **Mentions in encrypted rooms** are found on the phone.
- **Mentions off:** Settings > App > Room / Channel list > "Mentions in
  the inbox". Invitations and requests always stay.
- **Search all rooms:** "Search" in the main pulley. Results are grouped by
  room with the matches lit, and a tap opens the room at the message.
- **Older encrypted messages** are found too: Settings > App > Storage &
  bandwidth > "Index older encrypted messages" fills an encrypted index on
  the phone while it charges on Wi-Fi. The index finds whole words.
- **Search in this room** on the room's page: by text, sender name or user
  ID, encrypted rooms too, back to a date you pick. "Only mentions of you"
  narrows it to the messages that mention you.
- **The room list search** in the filter menu narrows the lists as you
  type.
- **The settings search:** the magnifying glass beside Settings' tabs. "Priv"
  finds all of Privacy; a tap lights the setting for a second.

### Calls

- **Direct Matrix call** in the pulley of a direct chat's page: 1:1 calls
  with Element Web, Element Android and nheko, end-to-end encrypted in an
  encrypted chat.
- **Like a phone call:** on the earpiece, the screen dark at your ear, and
  the speaker button for the loudspeaker.
- **Video** is a switch on the call page of any direct call, with the front
  or back camera. The sound moves to the loudspeaker while video shows.
- **Full-screen ringing** as in the phone app: with Rustrx closed, behind
  other apps and over the lock screen, answered without unlocking. Off
  switch: Settings > App > General appearance & behaviour > "Force Call UI
  in front on incoming calls".
- **Ring me in this room** on each room's page. On, a call rings; off, it is
  a quiet notification with Answer and Decline. On by default in rooms of
  two, off in groups.
- **Answer** with a swipe, from the notification or from the cover. A
  volume key silences a ring while the call page shows it.
- **Ringtone and message sound** of your choice: Settings > App >
  Notifications > "Ringtone" and "Message sound", and per room on the
  room's page. The phone's ringer volume and silent mode still rule.
- **Hold and a dial pad** in the call page's button row. The dial pad
  works between Rustrx phones too.
- **Missed calls** leave one "Missed call" notification. A second caller
  is told you are busy.
- **Privacy:** calls go through your server's relay by default, so the
  other side never sees your phone's address. Settings > Privacy > "Calls
  only through a relay". For servers without a relay, Settings > Privacy >
  "Fallback call assist (turn.matrix.org)", off by default; that server
  then learns your phone's address.
- **Music pauses** while a call rings or runs, and plays again after it:
  Settings > App > General appearance & behaviour > "Pause music during
  calls".
- **Element group call** in the pulley of a room's page: Element Call in a
  web view. Incoming calls ring, and a running call shows in the room and
  the list. Every call starts or joins with one tap, without Element
  Call's lobby.
- **Call rooms** (Element's video rooms): a camera mark in the room list,
  lit while a call runs, and a tap joins. "Call room" when creating a room
  makes one.
- **The chat during a group call:** swipe left to see the room's chat,
  swipe back to return to the call.
- **Encrypted group calls** need the community Gecko 153 web view (see
  [Install](#install)). Without it Rustrx says why and how to get it.
  Unencrypted rooms work with the system's web view.
- **Native Matrix calls:** "Direct Matrix call" also reaches
  people whose app speaks only MatrixRTC, such as Element X, without a web
  view.
- **Headsets:** USB-C, wired and Bluetooth headsets take the
  call. With one connected, the speaker button becomes a route button.
- **How calls work** on Sailfish OS, the earpiece included:
  [docs/CALLS.md](docs/CALLS.md).

![Rustrx 0.8.9: a video call between the Jolla Phone 2026 (front) and the Jolla C2 in its green case, each showing the other's camera full screen with its own picture small in a corner, mute, speaker, camera and hang-up below](screenshots/rustrx-0.8.9-video-call.jpg)

### Media and files

- **The push-up menu** in a chat: "Send media or file", "Take a photo or
  video" and "Record a voice message".
- **Send media or file:** pictures, videos, files (several at once), your location or live
  location, from one page.
- **The camera** takes photos and records video in the largest 16:9 size
  the phone offers, up to 10 minutes, with a preview before sending.
- **Voice messages** in Ogg/Opus, also as a reply. Recording starts at
  once, with Pause, Discard and Send. Playback at 1x, 1.25x, 1.5x or 2x,
  remembered.
- **Gallery messages:** several pictures or videos in one message, shown
  as a grid: "Send as one gallery" on the "Send media or file" page.
- **Spoilers:** "Send as spoiler" on the same page covers the pictures or
  videos chosen next. Received ones show as a white box until tapped.
- **Live location** for 15 minutes, 1 hour or 8 hours. A banner in the room
  stops it, and it ends by itself.
- **Pictures go out upright and scaled down**, with the message text as
  caption, and show in the room at once with their upload progress.
- **Smaller pictures and videos:** Settings > App > Storage & bandwidth >
  "Send smaller pictures" and "Send smaller videos" (WebM).
- **Location and camera data left out** when sending: Settings > Privacy >
  "Leave out when sending".
- **Media and files** on the room's page: pictures and videos in a grid,
  files in a list, to open and save.
- **The picture viewer** has pinch zoom, a swipe down to leave, and Save in
  its push-up menu.
- **Videos** play full screen; a tap pauses, a swipe up or down leaves.
- **Blurred previews** (blurhash) while pictures and videos load.
- **Load pictures and videos automatically:** Settings > App > Chat view
  (Always, In private rooms only, or Never).
- **GIFs** move while on screen: Settings > App > Chat view > "Play GIFs in
  the chat" and "Loop GIFs".
- **Save** puts a file where it belongs: Pictures, Videos, Music, Documents
  or Downloads.
- **Too large files:** a file the server refuses says so.
- **Clear pictures and files:** Settings > App > Storage & bandwidth. They
  are fetched again when needed.
- **Save received media**, opt in: Settings > App > Storage & bandwidth,
  or per room on the room's page. Files up to 20 MB from others.
- **Share what you just took:** a photo or video taken with the camera in
  the last minute shows as a pill above the message field; a tap opens it
  on the send page, the cross drops it.
- **Add more** on the send page picks more pictures or videos, sent as one
  gallery message.
- **The share sheet:** "Send to a room" from the gallery, the browser and
  other apps, with a look at what goes where before it goes.

![Rustrx 0.8.8 on the Jolla Phone 2026: the room list's filter menu with Unread, Mentions and Filter by space; ":sm" in the message field listing matching emoji; "#" listing rooms to mention; a room's page with Jump to a date and Media and files; the camera, which records videos too; a voice message being recorded](screenshots/rustrx-0.8.8-filters-composer-camera.jpg)

### Notifications and push

- **One notification per room,** updated in place, with the sender's
  picture. A tap opens the room.
- **Invitations and requests to join** get notifications of their own.
- **Reply and emoji** straight from a notification: Settings > App >
  Notifications.
- **While Rustrx is open,** every room but the one in front still
  notifies.
- **The account's rules** on the server, which every app of the account
  follows: Settings > Account > Notifications (direct chats, groups, @room
  mentions, mentions of you, your display name and user name, invitations,
  calls, messages from bots).
- **Keywords:** Settings > Account > Notifications > Keywords. Words that
  notify you like a mention.
- **Push rules** on the same page shows and edits every rule your server
  keeps for the account.
- **Check notifications** on the same page walks through every step from
  message to notification, says what is in the way and sends a test push.
- **Notifications on this phone,** per account, on the same page. Off,
  this phone shows nothing of that account, and your other apps notify as
  before.
- **With Rustrx closed:** Settings > App > Notifications > "When Rustrx is closed".
  - **Push notifications** through UnifiedPush, with
    [Foghorn](https://openrepos.net/content/projectmoon/foghorn) as the
    distributor. Nothing keeps running; calls ring too.
  - **Keep running in the background** without a distributor: a stand-in
    without a window notifies within seconds while the phone is awake,
    and checks every five minutes while it sleeps. It starts with the
    phone, and its line in the events view opens or quits it.
  - **No notifications:** notifications only while Rustrx is open.
- **The push pause:** with push, an open Rustrx out of front pauses its
  own connection after a minute and lets push bring the messages:
  Settings > App > Notifications > "Pause the connection while out of
  view", on by default.
- **The background line** in the events view shows the stand-in runs:
  Settings > App > Notifications > "Show the background line".
- **Notification privacy:** Settings > Privacy > "Message text in
  notifications" and "Chat names outside Rustrx".
- **A reminder line** under the tabs while notifications are off for the
  account on its server.

### Encryption and verification

- **Verify this phone** by emoji comparison or by QR code: Settings >
  Account > Encryption.
- **Every waiting step** says what it waits for and from whom, and when
  starting again is safe.
- **Recovery key:** restore encrypted history, turn on key backup (with
  an optional passphrase that opens it too), and export or import room
  keys.
- **Devices one by one:** a person's page lists their devices, each to
  verify or block. A blocked device gets no keys to your messages.
- **Careful key sharing:** a message to someone you verified who now has
  a new identity or an unverified device is held back with the reason,
  and that device can be blocked from the message.
- **New room key** on a room's page: your next message there goes with a
  new key.
- **Trust in others:** when someone's identity is reset, the room shows a
  banner, and their page offers Verify, Withdraw verification or Dismiss.
- **Unverified devices:** a person's page marks them, and a room's page
  says how many members have one.
- **The security ring** on the Account tab turns green once the store is
  encrypted, the phone verified, a recovery key set and the other devices
  verified. Each gap is named.
- **A reminder line** under the tabs while this phone is unverified or has
  no recovery key.
- **An encrypted local store,** with its key kept in Sailfish Secrets.
- **Reset encryption** and **New recovery key** under Danger Zone on
  Settings > Account > Encryption, for a lost recovery key or no other
  device left.

### Accounts and login

- **Browser login** on servers with an account service (OAuth 2.0 / MAS,
  matrix.org among them): your password never passes through Rustrx.
- **Password or single sign-on** everywhere else.
- **The homeserver** on the login page: the one in your Matrix ID, one
  from a short list of public servers, or another you type.
- **Create an account** from the login page.
- **Forgot your password?** on the login page sets a new one through a
  mail from your server, where the server offers that.
- **Log in with a QR code,** both ways: Settings > Account > "Link a new
  device", or scan a logged-in device's code on the login page. Works with
  Element on servers that offer it.
- **Several accounts:** "Log in to another account" in the pulley of
  Settings > Account. The account picture beside the tabs switches
  between them.
- **All accounts in one list:** Settings > App > Room / Channel list (off by
  default). Each account's rooms carry its colour.
- **Every account** syncs and notifies at once, through push too, and a tap
  opens the right one.
- **Starting a chat or room** says which account acts ("as …").
- **Status:** Settings > Account > Status (Automatic, Online, Away,
  Offline) and a status message.
- **Your local time:** Settings > Account > "Share my time zone" shows it
  on your page to others.
- **Devices:** Settings > Account > Devices. Rename them with a long press,
  remove the ones you no longer use, or "Remove all other devices".
- **Account management:** Change password and Manage account on the
  Account tab. Log out now, "Export keys and log out" and Deactivate
  account under Danger Zone. Export keys and log out writes the keys to
  your encrypted messages and a note to Documents first.
- **Sliding sync** where the server has it, classic sync otherwise:
  Settings > Account > "Classic sync" for servers that leave rooms out.
- **The session is kept:** Rustrx starts in about a second, and comes back
  by itself after a Wi-Fi drop. If a server ends the session, the keys and
  history stay on the phone for the next login.
- **Logging out without the recovery key** on the phone asks first and
  offers to set the key up.

![Rustrx 0.7.0 on the Pro¹-X: the account menu with three accounts above all accounts' rooms in one list, each row with its account's colour as a bar at its edge; Link a new device showing its QR code with "Valid for 56 s"; the account service's "Access granted" page in the browser after the new phone was let in](screenshots/rustrx-0.7.0-accounts-qr.jpg)

### Privacy and app lock

- **Lock Rustrx:** Settings > Privacy. Asks for the phone's security code or
  fingerprint when Rustrx starts. Calls still ring while it is locked.
- **Lock after 30 sec idle:** asks again after Rustrx was out of sight for
  30 seconds. Nothing of the chats shows, on the cover neither.
- **Read receipts:** Settings > Privacy > "Send read receipts", and "Mark
  messages as read only when they have been shown" and "Show who has read
  a message".
- **Typing:** "Show others that I am typing", and "Say so under the
  message field" for a reminder line.
- **Show me as online,** off by default.
- **Invitations from strangers** wait quietly, or with a banner.
- **Pictures in invitations** can be switched off, so they are not loaded.
- **Block all invitations:** your server turns every invitation away, where
  it supports that.
- **Ignored users** in Settings > Privacy.
- **Links from other apps:** a room link waits for "Look up" before the
  server is asked, and such a room sends no read receipt until you touch
  it.
- **Your own settings file:** the privacy settings live in Rustrx's own
  file, not in the system's settings store.

![Rustrx 0.8.5: Settings' Accounts tab ending in Debug log, and "Danger Zone" above "Log out now"; a room's page with "Ring me in this room", and "Danger Zone" above "Leave room"; a message's long-press menu with the reactions row, Reply, Reply in thread, Copy text, Select text, Copy link and More…; the "Longpress option order" page with Edit, Reply and Reply in thread above the More… line and the other entries below it; the menu after reordering, with Reply and Reply in thread above More…](screenshots/rustrx-0.8.5-danger-zone-menu-order.jpg)

### Appearance

- **Chat text size:** Settings > App > Chat view, nine steps from
  Microscopic to Gigantic. Large by default.
- **Avatar corners** from square to round.
- **Message preview** of one to three lines in the room list.
- **Show who is typing above the message field,** or in the room's header.
- **Highlight Favs with new messages** with a calm glow.
- **Tabs:** "Separate People tab", "Favs tab" and "Spaces tab".
- **Colour-coded accounts** with all accounts in one list.
- **Monochrome:** Settings > App > General appearance & behaviour. Names,
  accounts, checks and stars in shades of the ambience's colour.
- **Portrait and landscape,** or Settings > App > General appearance &
  behaviour > "Lock to portrait".
- **Reopen the last chat** when Rustrx starts: Settings > App > General
  appearance & behaviour.
- **The cover** shows unread counts and the connection state, with actions
  for search and the latest unread room. Low priority rooms count there
  only with their mentions. During a call, the call.

![Rustrx 0.8.8 on the Jolla Phone 2026: chat effects over a chat, hearts, then confetti, then snow, sent with /hearts, /confetti and /snowfall; Settings' Accounts tab with Left rooms, Connection and the new Custom emoji section holding Create emoji from image and Emoji and sticker packs, the magnifying glass beside the tabs; the settings search for "share" listing Share the debug log and others with their place; the Accounts tab's own picture, status "Automatic", a status message and the security ring](screenshots/rustrx-0.8.8-effects-settings.jpg)

### Debug log

- **On until 1.0,** with an off switch: Settings > Account > Debug log.
- **Send to the Rustrx testing room** posts it, anonymised, to
  [#rustrx-testing:matrix.org](https://matrix.to/#/#rustrx-testing:matrix.org).
- **Share another way** hands it to the share sheet.
- **What it holds:** room and user IDs. Never message texts, room or
  people's names, topics, passwords, tokens or positions.
- **How far back** it reaches is shown under the buttons.

## Install

- **Download** the RPM from the
  [GitHub releases](https://github.com/moWerk/rustrx/releases), or
  install it with [Harpoon](https://github.com/JuhaniLehtimaeki/Harpoon),
  which also keeps it updated.
- **Encrypted Element calls** need the community Gecko 153 web view,
  sailfish-browser-next153 by aviarus: in Storeman with aviarus's
  repository, or from its OpenRepos page, which Rustrx links to. About 75 MB to download, 260 MB on
  the phone. It installs beside the system's engine and changes nothing
  else.
- **Push** with Rustrx closed works best with
  [Foghorn](https://openrepos.net/content/projectmoon/foghorn) as the
  UnifiedPush distributor.

### Requirements

- Sailfish OS 5.1 or later, on aarch64.
- A Matrix account on any server.
- On the first start, Sailfish asks once for the permissions Rustrx uses:
  internet, pictures, videos, music, documents, downloads, removable media,
  media indexing, camera, audio, microphone, secrets, web view, UnifiedPush
  and location.
  - Secrets keeps the store key.
  - The web view is for Element Call.
  - UnifiedPush lets a distributor wake Rustrx.
  - Location is only for sending your location.
- An update asks once to confirm changed permissions. One installed while
  Rustrx runs restarts the background stand-in and asks an open Rustrx to
  be closed and opened again.

### Known limits

- **Not in the Jolla Store or Chum.** Rustrx bundles its own core library.
  Chum builds from source with Jolla's Rust 1.75, and matrix-rust-sdk 0.20
  needs 1.96.
- **No Sailfish OS 5.0 or 4.6:** the core needs glibc 2.34.
- **Encrypted Element Call** needs the Gecko 153 add-on until Sailfish OS
  ships a newer Gecko. Sailfish OS 5.2's Gecko 115 cannot encrypt a call.
- **Without sailfish-secrets** (some community ports), Rustrx runs with an
  unencrypted store and says so once, with the command that installs
  Secrets.
- **Online dots** show only where the server shares presence; matrix.org
  does not.
- **Smaller videos** go out as WebM, which iPhone apps show as a file.
- **English and German.** Other languages ship once a native reader has
  checked them. Want Rustrx in your language? Open an issue: you get a
  draft to read and correct, and it ships with your name in About.

## Reporting problems

- **From the app:** Settings > Account > Debug log > "Send to the Rustrx
  testing room". The log goes anonymised, so nobody has to make the
  problem happen again.
- **Talk to us** in
  [#rustrx-testing:matrix.org](https://matrix.to/#/#rustrx-testing:matrix.org).
- **File an issue** on [GitHub](https://github.com/moWerk/rustrx/issues).

## How it started

It started the evening a Jolla Phone 2026 was unboxed, and Matrix was the
first thing that did not work. Sailtrix could not show the rooms properly,
and its project does not take LLM-written contributions. Hydrogen is a web
wrapper, and Element in App Support is not what you want on a Sailfish
phone. So Rustrx was built that evening.

What the author did not find that evening was Xmatic, a native Matrix
client that already existed and does more. Had it turned up, Rustrx would
not have been started. That says something about how scattered the places
are where Sailfish apps live.

It also turned out to be lucky. Rustrx became a project worth finishing,
and its differences grew on their own, from following one person's needs
instead of looking at what other clients do:

- lean and text first, made for texting and sharing some pictures and
  files;
- rooms and people apart by default;
- short timestamps (5m, 3h, 2d);
- a room list to sort, filter and search;
- runs on community ports without sailfish-secrets.

## Status and roadmap

- **Now:** 0.9.6.3. Everything planned before 1.0 was done with 0.9.4, the
  audit release. From "let's build a client" to 0.2.0 in one evening, used daily
  on the Jolla Phone 2026 since, and developed and maintained for the
  long run.
- **Tested** with several accounts at once, on matrix.org, tchncs.de and a
  server of our own with an account service (OAuth 2.0 login, QR login and
  linking).
- **Push** through UnifiedPush works with Foghorn, calls included; the
  stand-in remains the fallback without a distributor.
- **Behind us:** the 0.8.x releases carried the audits (the first UI audit
  in 0.8.0, performance in 0.8.2, security in 0.8.4) and the fixes for
  what users reported. 0.8.9 brought Element Call to encrypted rooms and
  video to direct calls; 0.9 the inbox, search across rooms and the app
  lock; 0.9.1 native MatrixRTC calls and headsets (Paludan's pull
  requests); 0.9.2 and 0.9.3 the rest of the comparison with
  other clients; 0.9.4 the audit; 0.9.5 sharing the photo just taken
  and the push pause; 0.9.6 the seek bar and the bubbles' corners.
- **Next:** nothing new is planned before 1.0: reports from users and
  their fixes only (0.9.x).
- **1.0** comes after some quiet weeks.

## For developers

- **The core:** `core/` is a Rust crate that wraps matrix-rust-sdk behind
  eight C functions (`core/src/lib.rs`). Commands go in as JSON, events
  come back as JSON on one callback.
- **Its build:** cross-compiled for aarch64 with `cargo-zigbuild`
  (`core/build-aarch64.sh`), because the Rust in the Sailfish SDK is too
  old for the SDK. `core/Cargo.lock` is in the tree and the core is built
  with `--locked` (rustc 1.99.1, zig 0.17.1).
- **The app:** an ordinary Sailfish application (qmake, `rpm/`, `qml/`,
  `src/`), built with the Sailfish Platform SDK. The C++ in `src/` bridges
  the callback to the GUI thread and holds the list models. The core
  installs to `/usr/share/harbour-rustrx/lib`.
- **Background mode** is the same binary, started by a systemd user unit
  (`systemd/harbour-rustrx.service`) without a display. It loads only
  `qml/Service.qml`. Two systemd path units start the stand-in or the app,
  so the sandbox needs no permission to start services.
- **Read next:**
  - [review-and-architecture-hints.md](review-and-architecture-hints.md),
    the map for reviewers;
  - [security-review-guide.md](security-review-guide.md), where a security
    review starts;
  - [docs/audits](docs/audits/README.md), the audit records;
  - [docs/CALLS.md](docs/CALLS.md), [docs/PUSH.md](docs/PUSH.md),
    [docs/MULTI-ACCOUNT.md](docs/MULTI-ACCOUNT.md),
    [docs/EMOJI.md](docs/EMOJI.md) and
    [docs/PROTOCOL.md](docs/PROTOCOL.md), the core's commands and events.
- **Translations:** Rustrx ships in English and German. A language ships
  only after a native reader has checked it; no machine- or LLM-drafted
  `.ts` translation ships unread. See
  [Translations](review-and-architecture-hints.md#translations).

## Credits

Thanks for bug reports and ideas to Brill, Cahoots, davodego, doctorflynt, dodoradio,
dopi04, finceptum, Fuzzillogic, JimKnopfIoT, kempertom, Lowxorx, Luna-Terra-CG, Mephisto, MrHappy,
Paludan, poetaster, projectmoon, raketti, Sharks, sopvkore, Tealk and Tine. Some of them did more:

- **dodoradio** tested nearly every build and designed much of Rustrx with
  the author.
- **Tealk** asked for the voice recorder with Pause, Discard and Send.
- **doctorflynt** asked for the long press on links, saving by kind and
  saving received media.
- **Sharks** asked for the chat text size, for telling senders apart,
  and for a cover count that leaves low priority rooms out but for their
  mentions.
- **JimKnopfIoT**'s Xmatic made the classic WebRTC calls first and so
  brought them to Rustrx.
- **Lowxorx**'s questions led to the security review guide, and Lowxorx's
  pull request #5, the first outside code contribution, brought more slash
  commands, "Read by" without the sender and the typing indicator above
  the message field.
- **Paludan**'s pull request #6 brought native MatrixRTC calls, so Rustrx
  calls and answers Element X users, and #7 made calls follow USB-C,
  wired and Bluetooth headsets. His train-call find also halved the delay
  of every call on the Jolla Phone 2026, and he asked for clear names for
  the two kinds of call. #8 lets an open Rustrx rest while push brings
  the messages, and #9 keeps one's own messages out of notifications.

The same list is on Settings > About.

## Authorship

The program was written by an LLM (Claude). The author directed it, decided
the design and tested every build on the phone. Every commit carries an LLMGD disclosure line; the
grading scheme is described at [moWerk/llmgd-specs](https://github.com/moWerk/llmgd-specs).

## Licence

GPL-3.0-or-later. matrix-rust-sdk is Apache-2.0. Native Matrix calls use Element's
matrix-rust-rtc and a port of its SDK backend (`core/rtc-backend`), both AGPL-3.0-only, so the
library that includes them is distributed under the AGPL-3.0 terms for those parts. The bundled Source Sans 3 Semibold
(`qml/fonts/`, by Adobe, unmodified) is under the SIL Open Font License 1.1. The emoji list
(`qml/emoji-data.js`) is generated from Unicode's emoji-test.txt, under the
[Unicode licence](https://www.unicode.org/terms_of_use.html). The emoji pictures
(`qml/twemoji/`) are [Twemoji](https://github.com/jdecked/twemoji) 17.0.3, unmodified:
graphics copyright Twitter, Inc. and other contributors and Jason Sofonia & Justine De
Caires and other contributors, licensed under
[CC-BY 4.0](https://creativecommons.org/licenses/by/4.0/) (`qml/twemoji/LICENSE-GRAPHICS`).
