# Calls in Rustrx

Two kinds since 0.6: **classic calls** (1:1, `m.call.*`, the calls Element
Web and Android and nheko make, end-to-end encrypted in an encrypted
direct chat) and **Element Call** (MatrixRTC in a WebView; in an
encrypted room it needs the community Gecko 153 add-on until Sailfish OS
ships a newer Gecko, see "Element Call in encrypted rooms (0.8.9)"). The
first part is the classic calls; from "Element Call: plan and spike" on is
the history of the second.

A third kind: **native calls** (MatrixRTC in Rustrx itself, no WebView),
see "Native calls" below the classic calls. "Direct call" places one
where the other person's app speaks only MatrixRTC (Element X).

## Classic calls (0.6)

**Signalling.** Matrix VoIP version 1: `m.call.invite`, `answer`,
`candidates`, `select_answer`, `hangup`, `reject`, each with `party_id`,
`version "1"`, an invite with `lifetime` and `invitee`. The core only
carries them (`voip_send`, the `voip` event, `turn_server`; docs/PROTOCOL.md);
the state machine is `src/Voip.cpp`. In an encrypted room the events go
encrypted like messages. A ring needs a direct chat or the invite naming
us, and it rings only where the room's "Ring me in this room" is on
(0.8.5, the author's switch on the room's page; the core's `room_rings`
and the `voip` event's `ring`), and while the account's Calls switch is
on (Settings > App > Notifications, the server's `.m.rule.call`;
`calls_ring`, 0.8.6). Where either is off, a classic call is quiet,
its notification posted as a message's (no ringtone, normal urgency, no
call page) with Answer and Decline, and an Element Call ring becomes the
group call's quiet line ("Call in %1"). The switch is kept per account
and room on this device (the state store, `rustrx.ring.v1`), never on
the server. A room the user never set gets its value the first time
Rustrx sees it joined with a known count: on with at most two joined
members (0.8.4's fixed rule, audit NET-4, `ring_default`), off otherwise,
and it is stored then, so a third member joining later changes nothing.
The room list seeds every room it shows (on an install from before
0.8.5 at its first start, from the rooms' members then); a ring in a
room not seeded yet seeds it on the spot, in the stand-in and a
push-woken process alike. A call that rings takes the line from a quiet one,
which hears `user_busy` and leaves a missed call. A direct chat with a third member counts as a group for the first value,
unlike the rule for Rustrx's own calls (`call_start`). It rings for what
is left of its lifetime (the lifetime less the
event's age), at most two minutes whatever its sender says: the engine,
the notification and its Answer alike, in the app and the stand-in (an
Element Call ring the same, from the core's `expires_ms`); a call while
one runs is told `user_busy`; only the peer of the call can answer or end
it; candidates wait until the invite or answer is out (the core sends
each command on its own and a candidates event could overtake it).

**Media.** GStreamer as Sailfish OS 5 ships it (1.26): `webrtcbin` with
`bundle-policy=max-bundle`, libnice, DTLS-SRTP; the microphone
(`pulsesrc`, `media.role=phone`) through Opus at 32 kbit/s
(`rtpopuspay pt=111`); the far end through `rtpopusdepay ! opusdec !
level ! tee` to `pulsesink` and to the echo canceller's reference.
TURN credentials come from the homeserver (`turn_server`); its host
doubles as STUN.

**A late answer.** Over federation an answer can take 20 seconds and
more to reach the caller (tchncs.de to matrix.org, 23 s in the first
test). The answerer's ICE fails after some 8 s without the caller's
replies; Rustrx waits 30 s for it to come back (browsers wait about as
long) and libnice does recover once the caller has the answer.
Our invite says 60 s, but the caller waits 10 s more
(`Keys::kVoipAnswerGraceMs`, the call page showing "Calling…" up to
70 s) before it hangs up with `invite_timeout`: the far end rings for 60 s
from the invite's server time, and an answer sent just in time still
has its way to go (a C2 on tchncs.de answering a jp26 on matrix.org
came 134 ms after the caller had given up).

**ICE in the log.** The candidate types (host, srflx, prflx, relay), ours
as gathered and the far end's (trickled or in its SDP), when our
gathering ends and when ICE connects or fails; and the selected pair's
types from webrtcbin's stats (`voip: ICE pair relay/srflx`) when it
changes. Never an address: the stats' candidate ids hold them and are
only matched, not logged.

**Echo.** Speex's echo canceller (speexdsp) at 16 kHz, 10 ms frames, a
300 ms tail. The microphone leaves the pipeline at an appsink, is paired
frame by frame with the far end's audio (a queue of at most 120 ms) in
`speex_echo_cancellation`, and comes back through an appsrc. Speex's
noise suppression and gain control stay off: they took the far end's
voice down 15 dB and made it crackle.

**Timestamps.** What comes back through the appsrc carries the time it
was captured, counted on in samples from the first captured buffer
(`AecFrames::Clock`), not the time it was pushed. Stamped at push time
(`do-timestamp`, up to 0.8.2) every late run of the microphone's thread
became wobble in the Opus and RTP timestamps, backwards steps included,
which the far end's jitter buffer patches over: clicks. A captured buffer
more than a frame later than the count is a real gap (the source dropped
samples): the count starts again there and the buffer is marked
DISCONT. `opusenc` keeps `perfect-timestamp` off: with input that is
contiguous and marked DISCONT at every gap (ours, and the leaky queue's
after it drops) both modes give the same stream, one frame per packet
and a gap as long as what is missing, which the far end conceals; the
perfect mode would only add an error path of its own (a DISCONT buffer
earlier than what it still holds ends the pipeline).

**Awake during a call.** MCE lets the phone suspend 60 s into an active
call (it blocks late suspend only while ringing and right after a state
change); what kept it up so far was PulseAudio's module-keepalive, which
holds MCE's CPU keepalive while a stream runs, and which a port may not
load. So the call holds MCE's CPU keepalive itself
(`req_cpu_keepalive_start`, renewed every period MCE names, as
nemo-keepalive does) from ringing or calling until it ends, in the app
and in the stand-in (`CallState`, through `CallKeepAlive`); MCE drops it
when the process goes. Log: `call: cpu keepalive on` / `off`, and a
warning if MCE refuses.

**The log.** While connected, every 30 s, and at once when a count of
U, D, G or W moved or the far end's packets stopped or came back:
`voip: packets in N out M dropped up U down D mic gaps G warnings W far
end level L dB` (`stalled` at its end while no packet comes in; the
counts are taken every 2 s). "out" rises by about 50 a second (20 ms
packets); U and D count the times the leaky queues were
full and dropped (one or more buffers each) before the encoder and on
the way to the player (some at the start,
while the link comes up, are normal); G counts capture gaps; W counts
GStreamer warnings, logged as `voip: warning from <element>: ...` at
most one line per 2 s (pulsesrc's "Can't record audio fast enough" is
one).

**The earpiece.** Sailfish OS's audio policy (ohmd and pulseaudio's
xpolicy) keeps an app's streams in the "othermedia" group on the
loudspeaker and gives apps neither of its call classes: "ipcall" is
refused (EACCES), "call" is the cellular voice call mode, where the
microphone is silent and playback corked. And the sandbox has its own PID
namespace, so a resource set cannot be bound to the app's PID. What
works, as Android App Support does it:

1. A policy rule, installed with the RPM
   (`/etc/pulse/xpolicy.conf.d/harbour-rustrx-xpolicy.conf`): streams of
   `harbour-rustrx` with `media.role=phone` go into the group `aliencall`.
   PulseAudio reads it only when it starts, so the RPM restarts it once
   when the rule is new or changed.
2. During the call (`src/CallRoute.cpp`, libpulse): the card with a
   `communication` profile (`droid_card.primary`) switches to it, and
   the sink with an `output-earpiece` port (or a plugged headset's) gets
   the earpiece; the speaker button switches the port to
   `output-speaker`. Afterwards both go back; a port left on "parking"
   becomes the speaker.

Every call starts on the earpiece, like a phone call.

**Proximity.** During a call Rustrx tells MCE its state the way the
phone app does (`req_call_state_change`: "active" from placing or
answering, "none" at the end; `src/CallState.cpp`). Not "ringing": ngfd
plays the VoIP ringtone only while no call state is set, and otherwise
two short in-call tones. MCE then blanks the screen while the phone is at
the ear, so a cheek cannot mute or hang up. MCE ties the state to the
caller's bus connection and drops it when the process ends, a crash
included. The stand-in never does this; its ring is a notification.

**Relay only** (Settings > Privacy, on by default since 0.8.4, audit
NET-8; Element has it off; a switch the user flipped keeps its value). The
peer learns the phone's addresses from the ICE candidates. With the
switch on, `webrtcbin` gets `ice-transport-policy=relay`, no STUN server
is set, and any candidate that is not a relay one is left out of the
events and the SDP. The peer then sees only the server's relay. A server
without TURN cannot connect such a call: it ends at once, with its own
reason, instead of failing after a while.

**Answering.** The call page's lower half answers with a sideways swipe
and declines with a swipe up, reverse-designed from the phone app's
behaviour (our own code, `qml/components/IncomingCallSwipe.qml`). The
ring is also a notification with the VoIP ringtone, Answer and Decline,
with Rustrx closed too (background mode: the stand-in rings and hands
the call to the app). A classic call that rang unanswered (it expired,
the caller gave up, another device of ours declined) leaves a missed
call, as the phone app's: the caller's name, "Missed call", the category
`x-harbour-rustrx.missed` with the phone app's values (its missed-call
icon, `call_exists`, no ringtone), a tap that opens the room, one per
call, closed when the room is opened, and the only notification for
that call (the room's message line held during the ring is dropped);
while chat names stay inside Rustrx it says only "Missed call". An Element Call ring leaves none (an
answer on another device is not seen here). The cover shows the call: who (or only "Call" when
chat names stay inside Rustrx), its state or length, and Answer, Hang up
or Unmute.

**Video (0.8.9).** Every direct call starts as one call; video is a
switch on the call page (the author, 12-03: as the camera page's photo
or video switch, it shows the mode the call is in, the call's mark or
the camera page's video mode). Turned on in a call without video, it
adds a video m-line of ours and offers it in a renegotiation
(`m.call.negotiate`), as Element upgrades a call; the far end receives,
and its own switch then sends over the transceiver that came with it.
"Call again" places the call with the switch as it last was (then the
invite already has video and our front camera on). The offer is what
nheko and Element offer: Opus beside VP8 (payload type 96,
`rtcp-fb` nack pli and ccm fir), max-bundle; the answerer takes the
offer's payload types (Firefox's VP8 is 120, its Opus 109). A video
call is known by its offer's video m-line (as nheko and matrix-js-sdk
tell it); the ring page then says "Video call" and has a camera button
(lit: the answer takes our camera along, on at each ring). The
notification's Answer, the cover and a hand-over from the stand-in
answer without our camera: it is only ever turned on by a tap on the
call page. The far end's picture comes either way.

- *Camera.* `droidcamsrc` (gst-droid, what Jolla's camera uses on hybris
  phones; its viewfinder gives 640x480 NV21 on the C2 and the jp26),
  front or back by `camera-device`, the right one found by its
  `sensor-direction`, turned upright by `videoflip` from its
  `sensor-orientation`, at most 15 frames a second (`videorate`). Without
  droidcamsrc (mainline ports) `v4l2src` as it comes, no switching. Our
  own preview is the same picture through a second appsink, mirrored for
  the front camera as the camera page shows it.
- *Encoding.* `vp8enc` realtime (`deadline=1 cpu-used=8 lag-in-frames=0`,
  CBR 500 kbit/s, a key frame every 45 frames and on the far end's
  request) behind a leaky one-frame queue: a slow phone drops frames
  instead of falling behind. H.264 is not sent: the phones' hardware
  encoder (`droidvenc`) takes only the camera's own buffers
  (`video/x-raw(memory:DroidVideoMetaData)`), not a picture turned upright
  in memory (on the C2 `videoconvert` does not link to it), and nheko and
  Element offer VP8. A far end that sends H.264 is decoded where
  `avdec_h264` exists (untested).
- *Showing it.* Sailfish OS has no `qmlglsink`. The far end's VP8 is
  decoded (`vp8dec`, waiting for a key frame and asking for one after a
  loss) to I420 at an appsink; `VideoFrames` hands the newest frame to a
  QtMultimedia `VideoOutput` through its `videoSurface` (Qt 5.6 takes any
  object with that property), on the GUI thread; the surface's own YUV
  shader converts the colours on the GPU. A frame that comes while one
  waits replaces it. The appsinks added to a running call are
  `async=false`: one that wanted to preroll took the running pipeline
  back to paused (found by the tests).
- *Stream metadata.* Invite, answer and negotiate carry
  `sdp_stream_metadata` (and MSC3077's older key) naming our stream
  `m.usermedia` with `audio_muted` and `video_muted`. matrix-js-sdk looks
  each incoming stream's id up in that metadata
  (`remoteSDPStreamMetadata[stream.id].purpose`, matrix-js-sdk
  `call.ts`); a stream id it lacks fails there, so the key must be the
  stream id the far end's browser reads from our SDP. Both of our pads
  get one `msid`; each sender's caps carry its SSRC, so webrtcbin writes
  the `a=ssrc ... msid:` lines into an answer made before the first
  buffer too (without the SSRC it wrote none); and as webrtcbin writes the
  stream id only in those ssrc lines, each m-line we send gets the
  media-level `a=msid:` line browsers read (`withMediaMsid`). Metadata
  goes out only where every m-line we send on names that id. Not tested
  against a browser here.
- *Camera off and on* (the call page's camera button), as Element does
  it: off closes the camera and sends `m.call.sdp_stream_metadata_changed`
  with `video_muted`; the sender stays, so on again needs no new
  negotiation. Where we had no sender yet (answered without the camera)
  on adds one to the video transceiver and renegotiates: `m.call.negotiate`
  with an offer, answered by one with an answer, from either side. Two
  offers crossing: the caller's goes on, the callee rolls its own back
  (webrtcbin 1.26 can) and answers, matrix-js-sdk's polite and impolite
  sides. The button waits while our offer is out. The far end's camera
  off is read from its metadata (stable or `org.matrix.` event name; the
  core passes both since 0.8.9), and a picture with no frame for 2 s
  counts as stopped too (nheko says nothing when it stops): the page then
  shows the name and the clock as in an audio call.
- *Switching* front and back takes only the camera's part of the
  pipeline down and up again (webrtcbin and the encoder go on) and asks
  the encoder for a key frame. The camera's part is cut off before it
  closes (a probe drops all it still sends, then it is unlinked, then
  stopped): a closing droidcamsrc sent something downstream (an
  end-of-stream, likely also a flush) that stopped the encoder's part
  and, through the transport webrtcbin shares, our sound too, and kept
  the next camera dark, on both phones. An end-of-stream from the
  camera is also dropped at any time (tests/cpp/voip plants one; a
  planted flush did not reproduce on the host, so the phones' check is
  the proof for that part).
- *Sound and screen* (the author, 12-03). While video shows (our camera
  on, or the far end's picture came and it has not said its camera is
  off), the sound goes to the loudspeaker; when both cameras are off it
  goes back to where it was before, unless the user moved it meanwhile
  (`Voip::rethinkVideoRoute`). A call without video stays on the
  earpiece with the screen dark at the ear; during video the screen is
  never darkened (`CallState::setVideo`), and it stays on
  (`DisplayBlanking`). A far end that stops sending without saying so
  (nheko) still counts as showing until its camera-off event.
  The echo canceller (Speex, on in every call) starts afresh at each
  change of route, the video's own switch included: the loudspeaker's
  echo is far louder and longer than the earpiece's, and the filter
  learned for one would let the other through while it re-learns. The
  far end plays at the stream's unity volume (`pulsesink volume=1.0`,
  no boost; the phone's volume keys set the rest). Two phones on the
  loudspeaker in one room still howl (each one's microphone hears the
  other's loudspeaker, louder than a linear canceller follows): test
  with one on the earpiece or at low volume.

**Tests.** `tests/cpp/voip` runs two engines calling each other over a
wire with real WebRTC, a different tone on each side and the far end's
level measured, an answer that comes after the lifetime but within the
grace, the candidate type parser, plus the ringing rules (direct chats,
lifetime and what is left of it, busy,
others in the room), video both ways with a test picture (metadata,
stream ids in invite and answer), an answer without the camera and the
camera turned on after (negotiate both ways), the camera off and on
(metadata, frames stop and come back), the payload types taken from a
Firefox offer, the metadata and stream id parsers, the packing of a
frame for the surface, a call that cannot be sent, TURN addresses and the
relay-only filter; and that the outgoing RTP timestamps step by exactly
one 20 ms frame while the microphone's thread is held up now and then,
the capture clock's counting and gaps, and the CPU keepalive held and
let go around every kind of call end.

# Native calls (experimental, 0.9.0)

MatrixRTC calls without the WebView, with the people Element X and
Element Call call, in direct chats. There is no button and no setting of
their own (the author's ask, 2026-12-04: no third call button):
**"Direct call"** places whichever call the other person speaks ("Which
call" below), and in a direct chat an Element Call ring's Answer and the
room's "in a call" row join natively (`app.nativeIn`). A group room's
call keeps Element Call's page ("Group call (Element Call)"). The classic
calls stay as they are.

**Which call.** "Direct call" asks the core (`rtc_pick`,
docs/PROTOCOL.md), which looks, in this order, at: a MatrixRTC call
running in the room (joined, ringing nobody); a call membership of the
other person in the room's state, even an emptied one (they have been in
a MatrixRTC call there); their devices' names, as their keys list them
(Element X calls its devices "Element X iOS" and "Element X Android":
native; known devices and none of them Element X: classic). With nothing
known, as for another server's users, whose device names a server hides
by default, the call is native: Element X shows a classic call only as
"Unsupported call", while a client that speaks only classic calls was
never asked before 0.9.0 either way. One rule, `pick` in rtc.rs, tested
there.

**Why.** Element X 26.12 (2026-12-02/03) ships native MatrixRTC calls next
to the Element Call WebView, behind a developer toggle, and Element said
on 2026-10-22 that native MatrixRTC replaces Element Call. A WebView call
on the phone needs the Gecko 153 add-on for encryption (above), and an
older phone spends seconds starting the web page before the call; a
native call needs neither.

**How.** All in the core, the UI only shows it:

- Element's **matrix-rust-rtc** (v0.6.1, by its commit in Cargo.toml)
  keeps who is in the call (MSC4143), the per-participant media keys
  (sent as Olm-encrypted to-device messages, MSC4143/MSC4195), the dead
  man's switch (MSC4140 delayed events) and the ring and decline
  (MSC4075, MSC4310). Its crates do not depend on matrix-sdk except one,
  `matrix-rtc-matrix-sdk`, the `MatrixBackend` over a `matrix_sdk::Client`
  on the SDK's main branch. Two matrix-sdk versions cannot share a client,
  so that crate is ported to 0.20 as `core/src/core/rtc_backend.rs`
  (changes marked "Rustrx port"). 0.20 has the encrypted custom
  to-device send (through `experimental-widgets`) and the MSC4140 requests
  under their `msc4140` names; it cannot read **sticky events** (MSC4354,
  no `Room::sticky_events`), so the backend refuses them and the call
  joins in the **room-state format** (`org.matrix.msc3401.call.member`
  room state, the SFU token from `/sfu/get`, `{user}:{device}` SFU
  identities). That is Element X's default (element-call-android 0.1.2:
  "Room state until the user changes it in Developer options") and the
  only format Element Call on the web speaks. The newer format is a
  matter of a later SDK and the two refusing methods.
- **LiveKit's Rust client** (`livekit` 0.9.7, the versions in
  matrix-rust-rtc's own Cargo.lock) with LiveKit's prebuilt libwebrtc,
  linked statically: the SFU connection, the media and the frame
  encryption (libwebrtc's FrameCryptor, AES-GCM, HKDF keys per
  participant), exactly what Element X runs. The library grows from 58 to
  84 MB, the RPM from 21.3 to 28.2 MB.
- `rtc.rs`: `rtc_call` joins (in a direct chat as a one-to-one call that
  rings the other member, unless it answers their ring or joins their
  call; elsewhere a group call that rings nobody), follows the library's
  status into "rtc" events (docs/PROTOCOL.md), publishes the microphone,
  plays every remote voice. A call the library ended (declined,
  unanswered, the other side left) is kept a few seconds until the
  library's own leave is out: dropped at once, it closed the room under
  the leave, which then went out in the wrong (sticky) format and the
  membership stayed until the dead man's switch.
- The sound is WebRTC's own: LiveKit's `PlatformAudio` makes libwebrtc
  open PulseAudio itself (its Linux audio device), as a phone's WebRTC
  does: the microphone feeds the call and remote voices play from WebRTC's
  audio loop, echo cancelled there (AEC3 in software). An earlier own path
  (`rtc_audio.rs`: libpulse streams, a mix, the APM between them) took the
  voices off LiveKit's sink and queued them for PulseAudio; two clocks with
  a queue between them were heard as half a second and more of delay on
  the phone (2026-12-04), so it is now only the fallback when WebRTC's
  device does not open. WebRTC's streams carry no `media.role`; they are
  known by their PulseAudio client name, `WEBRTC VoiceEngine`, in the
  xpolicy rule (aliencall, as the classic calls' role "phone") and in
  CallRoute's choice of streams to move.
- **The fast output.** The policy routes the aliencall group as VoIP,
  and on the Jolla Phone VoIP's sink class is the media output
  (`/etc/pulse/xpolicy.conf`: `sink_class_voip = $output_media_latency`,
  `sink.deep_buffer`): 128 ms of the HAL's buffer and about as much
  queued in front of it, a quarter of a second before the other person is
  heard; App Support's calls pay the same. The droid card's low-latency
  output (`sink.fast`, `droid.output.low_latency`) has 10 ms. CallRoute
  moves a native call's streams there as PulseAudio reports them
  (subscribed during the call, since WebRTC opens its playback only when
  the far end's sound comes) and again after each port change; the
  policy leaves a moved stream where it is, and the earpiece and the
  loudspeaker reach it as before. Measured in a call, 2026-12-05: 10 ms
  sink and 28 to 60 ms queued, against 128 and 138 ms. A classic call
  stays on the policy's sink (its route is the author's, tested so).
- **X11.** WebRTC's Linux audio device opens an X display as it starts
  (typing detection), through LiveKit's lazy X11 stub, which aborts the
  process when it cannot load `libX11.so.6`: Rustrx was gone at a call's
  first sound (2026-12-04). SailfishOS has no X11. `src/x11-standin.c` is a
  stand-in built by the spec with the SDK's compiler and installed next to
  librustrx.so as `librustrx-x11-standin.so`, soname `libX11.so.6`; the core
  loads it by its path before the device starts (`load_x11_standin`), so
  glibc hands the stub this one ("no display": typing detection off). The
  linker's `--wrap` and `--defsym` would be cleaner but zig's linker takes
  neither. Shown in a Debian container with PulseAudio: the stub called the
  stand-in's `XOpenDisplay` and the device opened.
- The UI: `src/NativeCall.h` has Voip's properties and names (states
  outgoing, connecting, connected, idle; end reasons in Voip's words where
  VoipPage has a text), and Rustrx wires it as it wires Voip: CallRoute,
  CallState (dark at the ear, proximity), the CPU keepalive, the
  stand-in's stay. VoipPage shows either; `app.call` in harbour-rustrx.qml
  is whichever call runs.

**Licence.** matrix-rust-rtc is AGPL-3.0-only (or Element's commercial
licence); `rtc_backend.rs` is a modified copy of it under the same terms.
GPLv3 section 13 and AGPLv3 section 13 allow combining the two in one
library; Rustrx's own code stays GPL-3.0-or-later, while the combined
`librustrx.so` is conveyed under GPLv3 with AGPLv3's network clause for
those parts (Rustrx's source is public, so its offer is met). LiveKit's
crates are Apache-2.0, libwebrtc BSD-3-Clause. core/deny.toml lists
AGPL-3.0-only. Whether that is acceptable is the author's call.

**Building.** webrtc-sys compiles C++ against the Chromium libc++ shipped
with LiveKit's libwebrtc: clang 21 or newer, set as the target's C++
compiler (cargo-zigbuild would hand it zig's, whose libc++ clashes), and
glib's headers for the target (an SDK target's, glib's directories only:
the target's whole usr/include ahead of Chromium's libc++ breaks it).
core/build-aarch64.sh does both (CLANGXX, SAILFISH_SYSROOT); the link
stays zig's. The library then needs nothing but libc and libm, glibc
symbols up to 2.35. A clean build fetches LiveKit's libwebrtc for
linux-arm64 (about 65 MB static) from LiveKit's GitHub releases.

**Interop, 2026-12-04** (a standalone prototype of the same stack on a
Jolla Phone, SailfishOS 5.2.0.22, over SSH; a test homeserver with Synapse,
MAS and LiveKit 1.13; an encrypted room and an encrypted direct chat;
Element X 26.12 on an iPhone):

| test | Element X native calls on | native calls off (Element Call WebView) |
|---|---|---|
| both in a call, audio both ways, frames decrypted | yes (membership to SFU 0.77 s) | yes |
| voice instead of video (`m.call.intent` audio) | yes, Element X joined without camera | |
| we ring, they answer | yes, about 3 s | |
| we ring, they decline | yes, "declined" | |
| we ring, nobody answers | Element X declines by itself after about 61 s (seen as "declined") | |
| they ring, we answer / decline | yes / yes | yes / |
| hang up on either side | yes | yes |

Learned there: Element X sends a *ring* only in a direct chat (marked
`is_direct`); in a group room it offers video only and sends a
`notification`. Element Call's WebView sends 16-byte media keys
(matrix-rust-rtc warns, decryption works).

**In Rustrx, 2026-12-04/05** (the app on the same Jolla Phone, Element X
26.12 on an iPhone; native calls in a direct chat): placed, answered,
hung up on either side; earpiece, loudspeaker and back (CallRoute's
log). With the media output the delay was heard as clearly more than
the iPhone's; on the fast output as much better. Not tested in the app
yet: a classic call picked by "Direct call".

**Open.** Video; group calls natively (the core joins a group room's
call as it is, but the page shows a call as a one-to-one one and it was
tried with two people only, so the pulley's Group call keeps the
WebView); answering a native call from the stand-in or a
push-woken process without the app; the sticky format (a later SDK);
Jolla's own call screen through a Telepathy connection manager (above,
"The phone's own call screen") would suit native calls better than the
WebView ever did, since the media is Rustrx's.

# Element Call: plan and spike

Status: in Rustrx since 0.4.4 (the spike branch was merged). First call on 2026-11-15, 01:58, on the
Jolla Phone 2026: Element Call joined a room, camera and microphone working.

## How Matrix calls work today

Element X and current Element call through **Element Call**: MatrixRTC
(MSC4143) for who is in the call, a LiveKit server (SFU) for the media,
WebRTC in between. The older 1:1 VoIP (`m.call.*` events) is legacy and
not what the other side's Element X answers. Both servers we use advertise
a LiveKit service in `.well-known` (`org.matrix.msc4143.rtc_foci`):
matrix.org (`livekit-jwt.call.matrix.org`) and tchncs.de
(`rtc.matrix.tchncs.de/livekit/jwt`).

Element X does not implement the media itself: it shows Element Call, a
web app, in a WebView, and matrix-rust-sdk's **widget driver** answers
Element Call's Matrix requests over the widget postMessage API (MSC2762,
MSC3819 to-device, MSC4157 delayed events, MSC4515 transports).
matrix-sdk 0.19.1 has all of it behind the `experimental-widgets` feature:
`WidgetSettings::new_virtual_element_call_widget` builds the URL,
`WidgetDriver::run` answers the widget, `WidgetDriverHandle` carries the
strings.

## The Sailfish side

On the Jolla Phone 2026 (SFOS 5.2.0.22): Gecko ESR 115
(`xulrunner-qt5-115.40`), Sailfish WebView 1.7.4 with frame scripts
(`loadFrameScript`, `sendAsyncMessage`, `addMessageListener`), its own
WebRTC permission dialog (`embed:webrtcrequest` in its popups),
`gecko-camera` with the droid plugin, and the sailjail permissions
WebView, Camera, Microphone. There is no native WebRTC library to link, so
the WebView route is the realistic one.

## What the spike does

- **Core** (`core/src/core/call.rs`): `call_start {room_id, voice}` picks
  the intent (start or join, DM or room, voice in a DM), per-participant
  encryption in encrypted rooms, `controlled_audio_devices` so the phone
  keeps the audio routing, no screen sharing; builds the URL for the hosted
  Element Call (`https://call.element.io`), starts the driver (in the
  spike every capability Element Call asked for was granted; since 0.8.4
  only what a call needs, `CallCapabilities`, audit NET-1) and emits
  `call_url`.
  `call_message {data}` passes a page message to the driver; the driver's
  messages come back as `call_message` events. `call_end` stops it; logout
  stops it too.
- **UI**: "Call (test)" in the room page's pulley (swipe left from a chat);
  since 0.8.9 "Group call (Element Call)", above "Direct call (Matrix VoIP)".
  `qml/pages/CallPage.qml` is a `WebViewPage` with the URL;
  `qml/call-bridge.js` is a frame script that forwards the page's widget
  API requests and answers to the app and posts the driver's into the page
  (origin checked). Element Call's hang up (`io.element.close`,
  `im.vector.hangup`) closes the page; closing the page ends the call.
- **Packaging**: the WebView permission, `sailfish-components-webview-qt5`.
- The page sets `media.peerconnection.scripttransform.enabled`, see below.

## Open questions the spike answers, in this order

1. **Does Element Call load and connect?** Lobby shown, the widget
   handshake done (capabilities, `content_loaded`), the call joined in an
   unencrypted room first. Watch the journal for the driver's lines.
2. **Microphone and camera** in a sailjailed app's WebView: does the WebRTC
   permission dialog come up, does `getUserMedia` get the mic
   (Microphone permission) and the camera (gecko-camera, Camera)?
3. **Encryption.** Per-participant E2EE in LiveKit needs
   `RTCRtpScriptTransform` (Firefox shipped it in 117; ESR 115 may have it
   behind the pref the page sets) or insertable streams. Without it Element
   Call refuses encrypted rooms and DMs, which are most calls. If the pref
   does not exist in 115, this is the blocker until Jolla moves Gecko on;
   a shared-secret call would not interoperate with Element X.
4. **Audio routing.** Earpiece vs speaker, the proximity sensor, the call
   volume keys: Gecko's PulseAudio streams need the phone role
   (`media.role=phone`) for the droid modules to route like a call. Check
   with `pactl list sink-inputs` during a call.
5. **Lifecycle.** A call while the screen locks or the app goes to the
   cover; the stand-in (background mode) must not tear the window down
   during a call (see the lipstick crash notes).

## First run on the Jolla Phone 2026 (2026-11-15)

1. **Element Call loads and joins**, after three fixes:
   - Gecko 115 has no `Intl.Segmenter` (Firefox 125): Element Call died
     at start. The frame script defines a small one in the page before
     its scripts run (`call-bridge.js`).
   - The hosted Element Call must be opened at `/room`: at its bare
     address it shows its own start page ("Name of call").
   - `io.element.join`, `io.element.device_mute`, `set_always_on_screen`
     and the other client actions are answered by the page, not the
     SDK's driver (which answered them with an error), as Element X does.
   The handshake then runs through (versions, capabilities, OpenID, the
   call membership event, LiveKit, a WebRTC peer connection).
2. **Microphone and camera**: Jolla's WebRTC permission dialog comes up
   in the sandboxed app; the microphone is listed, the camera row is
   empty (no device name), but the camera works: the author saw himself
   in the call. "Remember for this site" spares the next prompts.
3. **Encryption: blocked by Gecko 115.** In an encrypted room Element
   Call stops with `E2EE_NOT_SUPPORTED` ("Your web browser does not
   support encrypted calls. Supported browsers include Chrome, Safari,
   and Firefox 117+"). The page's feature probe:
   `RTCRtpScriptTransform=undefined`, no `transform` on RTCRtpSender, no
   `createEncodedStreams`; the API came with Firefox 117, so the
   preference the page sets has nothing to turn on. Calls in unencrypted
   rooms work; encrypted rooms and most DMs wait for a newer Gecko in
   Sailfish OS, unless another media path is found (a native WebRTC
   stack outside the WebView, or LiveKit's E2EE in a worker without
   insertable streams, which does not exist).
4. Audio: autoplay was blocked ("AudioContext was prevented from
   starting"); the page now allows it (`media.autoplay.*`). Routing still
   open.
5. Lifecycle: still open. Seen at night: Rustrx started by D-Bus while
   the phone is locked closes itself right after its first page change
   ("cannot pop while transition is in progress") and the stand-in
   takes over; tests need the display on.

**A way past Gecko 115:** the community port sailfish-browser-next153
(OpenRepos, aviarus, 3.0.0-7 of 2026-08-29, tested on the Jolla Phone
2026) installs Gecko 153 beside the system's, with its own WebView
module `SailfishNext153.WebView` / `SailfishNext153.WebEngine`
(package `sailfish-components-webview-qt5-next153`). The package now
carries the call page twice: `CallPage.qml` on the system WebView and
`CallPageNext153.qml`, generated from it at build time with the two
imports swapped. Rustrx uses the second where that module is installed
(`app.callPage()`, logged as "calls: web engine"). Untested: install
the next153 WebView on a test phone, then an encrypted call.

Server notes: matrix.org's LiveKit service refuses one optional
cross-origin request (`delegate_delayed_leave`); Element Call goes on.

Test tooling: `Rustrx::dev()` over D-Bus (see `src/Rustrx.h`), enabled
by a file `dev-commands` in the data folder; `call_start` takes
`skip_lobby`. The page logs the widget API's flow (actions only) and
Element Call's errors to the debug log.

## After the spike, if 1-3 work

- A call button where it fits the text-first UI (room header or the room
  page), voice by default in DMs.
- Incoming calls: MatrixRTC notification events (`m.rtc.notification`,
  `org.matrix.msc4075.call.notify`) as a ringing notification with answer
  and decline, also from the stand-in.
- Ship the embedded Element Call package with the app instead of the hosted
  one (no remote code loaded at call time, works with any server), as
  Element X does; check its licence (AGPL-3.0) against bundling.
- Native call UI over the WebView where Element Call allows it
  (`header=none`, `controlledAudioDevices`), Sailfish-style hang up and
  mute.

## The phone's own call screen (research, 2026-11-15)

Goal: a Matrix call shows up like a phone call, in Jolla's call screen
(voicecall-ui-jolla) with its answer and decline, lock screen, ringtone,
call history, earpiece and proximity handling, while the media stays with
Element Call in Rustrx's WebView.

What the Jolla Phone 2026 (5.2.0.22) has: voicecall-qt5 0.9.0 with the
Telepathy provider plugin, telepathy-mission-control 5.16, telepathy-qt5
0.9.8 including `libtelepathy-qt5-service` (the library for writing a
connection manager), ring (cellular) and gabble as managers.

How voicecall takes calls (sailfishos/voicecall,
plugins/providers/telepathy/src):

- It registers as the Telepathy client handler `voicecall` for audio
  call channels (`ChannelClassSpec::audioCall()`, Call1, and the old
  StreamedMedia), `telepathyproviderplugin.cpp:74-86`.
- It makes a provider for every account whose protocol is `tel` or `sip`
  and ignores all others, `telepathyproviderplugin.cpp:293`. A provider
  counts while its account is enabled, online and connected,
  `telepathyprovider.cpp:241`.
- Dialing from the phone app on a `sip` account requests a Call1 audio
  channel for the address, `telepathyprovider.cpp:135`.
- For a Call1 channel it sets up Farstream media only if the channel asks
  the handler to stream (`handlerStreamingRequired()`, the inverse of the
  channel's `HardwareStreaming`), `callchannelhandler.cpp:308`. With
  `HardwareStreaming = true`, as ring does for cellular calls, voicecall
  only drives the call's state and the screen.

Checked on the phone: mission-control accepts an account for a
third-party manager. With a test manager file
(`/usr/share/telepathy/managers/<name>.manager`), `mc-tool add` made the
account in the default keyfile storage (`accounts.cfg`), no libaccounts
provider needed. Test account and file removed again.

So the route is a small Telepathy connection manager for Rustrx:

- A separate binary (telepathy-qt service classes), started by D-Bus
  activation, outside the app's sandbox: `rustrx.manager` with a `sip`
  protocol (voicecall takes no other name), a D-Bus service file, and one
  account made on first use.
- Incoming: when a call notification (`m.rtc.notification`) arrives for a
  DM, Rustrx (app or stand-in) tells the manager, which announces an
  incoming Call1 channel (`HardwareStreaming = true`, the caller as the
  target). voicecall shows its incoming call screen and rings.
- Answer in the call screen = `Accept` on our channel: the manager tells
  Rustrx, which joins the call in the WebView. Hang up or decline =
  `Hangup`: Rustrx leaves or declines. A hang up in Element Call closes
  the channel.
- Outgoing from Rustrx: the manager announces an outgoing channel, so
  the call screen shows the running call too.
- Call history: voicecall's commhistory plugin logs these calls like
  phone calls (the Matrix ID as the "number").

Open points to test, in this order:

1. Does the WebView keep sending and playing audio while voicecall's
   screen is in front and Rustrx is in the background?
2. Audio routing: voicecall and ohm switch the audio to the call route
   (earpiece) for the channel; does Gecko's stream follow, or does it
   need `media.role=phone`?
3. The `sip` name: the call screen and history show the address as a
   SIP one; can the address be the Matrix ID, or a display name?
4. A Harbour app could not ship this (own D-Bus service names, a
   Telepathy manager); Rustrx is an OpenRepos app, so it can.

## Incoming calls (queued for 0.4.4, 2026-11-15)

First two-phone test: the jp26 started a call in the plain room, the
Prawn showed nothing. Rustrx does not see calls it did not start; the
other side has to open the room and start the call too (Element Call
then joins the running one).

1. **A running call is visible.** Element Call announces each participant
   in the room's state (`m.call.member`, one per device, empty content
   when it leaves). The core watches these for the rooms in the list and
   reports "call in progress" per room; the room shows "Join call", the
   list a mark.
2. **Ringing.** Whoever starts a call sends a notification event
   (`m.rtc.notification`, MSC4075; `notification_type` "ring" in DMs,
   "notification" in groups; older clients `org.matrix.msc4075.call.notify`).
   Rustrx answers a ring with a notification that rings, with Answer
   (opens the call page and joins) and Decline (MSC4310 decline, or just
   dismissing it). Later the native call screen (above) takes it over.

Built 2026-11-15 (0.4.3-19, not yet tested): the core rings on
`org.matrix.msc4075.rtc.notification`, `m.rtc.notification` and the older
`org.matrix.msc4075.call.notify` while they are within their lifetime
(the server's `unsigned.age`); a notification with lipstick's
`voip_ringtone` feedback, Answer (opens the room and joins), Decline
(MSC4310 decline). A new call sends `sendNotificationType=ring` to
Element Call in a DM or a two-person room, `notification` in a group.
The room shows "Call in progress, tap to join" and the list a mark
while `m.call.member` says someone is in a call.

Limits: in background mode the stand-in's sync is frozen while the phone
sleeps (a short window every five minutes), so a ring in between is
missed; push (Foghorn, docs/PUSH.md) is the way out. Whether lipstick
plays `x-nemo-feedback` for an app's notification on a locked phone is
to be seen; the fallback is a notification category file of our own.

## First two-phone call (2026-11-15, 21:00, 0.4.3-30)

The jp26 started a call in the plain test room, the Prawn rang and
joined; both heard each other (on speakers in one room: feedback).
On the way: the room asked moderator level for call memberships
(fixed: an admin's call opens it to the members, new rooms allow it),
phantom "Call in progress" from memberships never emptied (fixed: the
core empties this device's on every end and start). Open: the Prawn's
camera stays off in the call (the mainline Pro1-X camera in the
WebView, a question for the memeline track); still unencrypted only
(Gecko 115).

## Element Call in encrypted rooms (0.8.9)

The author's decision (2026-12-03): encrypted Element Call relies on the
user installing Gecko ESR 153 (aviarus's sailfish-browser-next153 and its
WebView packages, OpenRepos), and Rustrx makes that easy; no native
MatrixRTC. Group calls and voice rooms come with it.

**The way in.** Every start from the UI goes through
`app.startElementCall` (`qml/call-gate.js`, `elementCallStep`):

- this room's call page is open: back to it (never a second
  `call_start`, which ends the running call first);
- an encrypted room while the call page runs on the system WebView
  (Gecko 115): `pages/CallAddonDialog.qml` says what is needed and why,
  the steps, and links the add-on's OpenRepos page
  (https://openrepos.net/content/aviarus/sailfish-browser-next153);
  accepting opens it in the browser. Nothing is started, so the room's
  permissions are not touched and nobody is rung;
- everything else: `call_start`. Unencrypted rooms keep the system
  WebView as before.

`onCallUrl` applies the same gate to a start that did not come through
the UI (the dev hook): `call_end`, then the same page. Which engine runs
is decided once per process (`app.callPage()`), so after installing the
add-on Rustrx is closed and opened again (step 2 on the page). On the
jp26 the add-on loaded in a Rustrx that was already running when it was
installed (2026-12-03), so the restart is needed only because of that
cache.

No Chum package exists for the add-on (searched 2026-12-03). Storeman has
a D-Bus `openPage` (`harbour.storeman.service`), but Rustrx's sandbox may
not call another app's bus name without a new permission, which was not
added; nor does Storeman take openrepos.net links. So the page opens the
OpenRepos page in the browser, where Storeman's own link is.

**The chat during a call.** Element Call has no chat of its own: its
widget asks for `m.room.message` only when an embedding app sets
`sendRoomEvents` (not the hosted Element Call), and its UI has no chat
panel (element-call, 2026-12-03). Granting message capabilities in
`CallCapabilities` would therefore add nothing and reopen NET-1. Instead
the call page attaches the room's own page (`pushAttached`, as the room
page attaches its info page): a swipe to the left shows the chat while the
call goes on, a swipe back is the call again, and the chat's "call in
progress" row then reads "In this room's call. Tap to return to it." and
returns to it. Element Call's minimise button calls the host's
`window.controls.onBackButtonPressed` (what Element X answers with its
picture-in-picture); `call-bridge.js` sets it on the object Element Call
assigns and the page shows the attached chat. On the phone that corner is
under Silica's back indicator, so a tap there goes back instead, which
ends the call (as before 0.8.9). A call that ends while the chat is in
front closes its page when it is shown again. The chat is a second page of
the same room; the one that goes first keeps the room open while the other
is in front (`RoomPage.otherPageOfRoomInFront`).

**Two-phone test, 2026-12-03** (Jolla C2 and Jolla Phone 2026, SFOS
5.2.0.22, Rustrx 0.8.8.2, both on Gecko 153.2.0 from the add-on, their
encrypted direct chat): both load the add-on (`calls: web engine Gecko 153
add-on`, the feature probe `RTCRtpScriptTransform=function`), Element Call
runs with per-participant keys, the keys go both ways as to-device
`io.element.call.encryption_keys`, and the C2's camera and microphone
reached the jp26 decrypted (the picture on screen, the sound measured on
its speaker's monitor). Memberships are the legacy room state
`org.matrix.msc3401.call.member` (a state key), not sticky `m.rtc.member`
events. Open: the jp26 never showed the microphone and camera dialogs, so
it sent nothing (below); the add-on's WebView often draws nothing on the
jp26 and garbage on the C2 while it is not in front; the sound plays on
the loudspeaker (role `x-maemo`), not the earpiece. About 480 to 530 MB
PSS for Rustrx in the call, 1.6 to 1.8 cores.

**Microphone and camera off at the start (seen 2026-12-03).** The hosted
Element Call joined with both off and greyed out on the add-on, without
Jolla's dialog. Why is not known: Element Call enables a device button
only when it may use that device, but on the C2 the devices were listed
with their ids and the buttons stayed grey all the same. What helped: a
`getUserMedia({audio})` from the frame script as the page starts (a test
only, not in Rustrx); the C2 then showed Jolla's dialogs and Element Call
published both. On the jp26 that request stayed pending and no dialog
showed, also in the unencrypted control room (where Element Call shows its
lobby). Not checked on the system WebView. Not fixed in Rustrx yet.

