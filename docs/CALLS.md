# Calls in Rustrx

Two kinds since 0.6: **classic calls** (1:1, `m.call.*`, the calls Element
Web and Android and nheko make, end-to-end encrypted in an encrypted
direct chat) and **Element Call** (MatrixRTC in a WebView; in an
encrypted room it needs the community Gecko 153 add-on until Sailfish OS
ships a newer Gecko, see "Element Call in encrypted rooms (0.8.9)"). The
first part is the classic calls; from "Element Call: plan and spike" on is
the history of the second.

A third kind: **native calls** (MatrixRTC in Rustrx itself, no WebView),
see "Native calls" below the classic calls. "Direct Matrix call" places one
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
on (Settings > Account > Notifications, the server's `.m.rule.call`;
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
When the call plays through a low-latency output (see "The earpiece",
3), `pulsesink` holds 120 ms (`buffer-time`, `Keys::kVoipPlayBufferMs`)
and does not sync to the pipeline's clock (`sync=false`): the jitter
buffer in front of it already paces the sound. Synced there, it kept
blocking the stream (the clock is the microphone's) and the leaky queue
in front of it dropped some 25 buffers a second on the Jolla Phone, more
the shorter its buffer; unsynced, almost none. 40 ms ran dry about ten
times a minute on both phones (PulseAudio's underruns), 80 ms up to nine
times; 120 ms with the 80 ms queue below 7 (Jolla Phone) and 10 (C2)
times in 3 minutes, against 13 and 0 for the old player (one call each,
and the counts vary a lot from call to call). On
the policy's media output the player stays as it always was (200 ms,
synced): PulseAudio holds the same there whatever it asks, and the short
unsynced player ran dry on the Jolla Phone's deep_buffer (154 underruns
in 40 s). Unsynced, nothing drains what a stall (the call's start, a
switch of route) piles up in front of the player: the leaky queue there
holds at most 80 ms (`Keys::kVoipPlayQueueMs`) instead of 200 ms, so a
stall's excess is dropped once instead of being heard late for the rest
of the call (with 200 ms the Jolla Phone kept 100 to 220 ms there; with
40 ms it dropped and ran dry two to three times as often as the old
player). CallRoute tells Voip which it is (`lowLatencyChanged`) before
the far end's audio comes.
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
end level L dB player queue Q ms` (Q: what waits in front of the player
right then; `stalled` at its end while no packet comes in; the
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
   `harbour-rustrx` with `media.role=phone` (the microphone, the native
   call's streams) or the mark `rustrx.call=far` (the classic call's
   player, which plays in the media role: see "Volume keys" below) go
   into the group `aliencall`.
   PulseAudio reads it only when it starts, so the RPM restarts it once
   when the rule is new or changed. The rule holds only until the app
   makes a Qt Multimedia sound object (a SoundEffect, an Audio, a
   MediaPlayer or a Video; made is enough, played or not): Qt's
   resourcepolicy plugin keeps one resource set of the class "player" for
   the whole process until it quits, ohmd registers the app's id for it
   with a catch-all match, and that id wins over the stream rules
   (pulseaudio-policy-enforcement, classify.c `find_group_for_client`;
   the id is libpulse's `policy.application.id`, the process's start
   time), so every stream of the app, a call's too, plays in "player".
   Seen 2026-12-06 on the C2: called right after a start, aliencall;
   after one call placed (the ringback, a SoundEffect through 0.9.3),
   player, calls received included; a renamed pacat with role phone,
   aliencall. What "player" does to a call, 2026-12-11 on the C2 (0.9.3-9404,
   pactl every 0.4 s, in "aliencall" after a fresh start and the Jolla
   Phone calling, in "player" after the C2 placed the call): a resource
   set of the class "alarm" or "ringtone" held for 6 s by another app (a
   clock alarm, a cellular call's ringing) muted the far end's stream for
   the whole hold in "player" (12 of 22 samples each) and never in
   "aliencall" (the ringtone hold moved the stream to the media output
   for one sample in both groups, CallRoute moved it back); the
   microphone was muted in neither; another app's Qt Multimedia player
   and a pacat in the media role corked or muted nothing in either. So
   the ringback is no longer a SoundEffect (0.9.4: `CallTone`, below,
   "What the call page says"), and a call placed or received stays in
   "aliencall" as long as no voice message was played, no video and no
   ringtone picker opened before in that run of the app. In 0.9.4 and 0.9.5
   (the author's B4) those made their resource set of the class
   "aliencall" (`NEMO_RESOURCE_CLASS_OVERRIDE`, set in main.cpp before the
   application object; the plugin takes it from a fixed list that has
   it, and ohmd grants it, as it does every class but "call"), so the app
   stayed in "aliencall" all along. That made a voice message a VoIP
   call to the policy: while an "aliencall" set owns the audio, the
   policy's call state is `voip` (policy-settings-common,
   `basic/policy/context.pl`: `call_state(voip) :-
   audio_resource_has_owner(aliencall)`), so its media state is
   `inactive`, and the volume keys set the call or ringtone volume, not
   the one the message plays at (dopi04, 2026-12-20). Seen on the Jolla
   Phone (5.2, a QML Audio looping a ringtone, MainVolume2 stepped over
   its peer bus): in "player" MediaState `active`, 12 steps, the stream
   at 36 and 79 % for steps 3 and 8; with the class "aliencall"
   `inactive`, 10 steps, the stream at a fixed 38 %.
   Since 0.9.5.1 Qt's set keeps the class "player" again (the volume
   keys reach a voice message: MediaState `active`, the stream from 0 to
   100 % over the steps, 2026-12-20 on the Jolla Phone, test build
   0.9.5-9511), and Service.qml registers an "aliencall" set with
   AudioPlayback that it never acquires (Nemo.Policy `Permissions`,
   `enabled: false`). That set holds the app's group only until Qt's set
   registers, which it does again whenever it plays: the policy module of
   5.2.0.22 (pulseaudio-policy-enforcement 14.2.50, classify.c
   `app_id_map_insert`) keeps one stream match per app; a registration
   with the same match (Qt's and Nemo.Policy's are both `media.name` "*")
   takes its group over, the last one wins, and one with another match
   is dropped while the first is there. So a call after a played sound
   is in "player", as through 0.9.3. Tried and dropped: sets matching
   only the call's streams (`media.role` `phone`, `rustrx.call` `far`,
   through libresourceqt, test build 0.9.5-9512): on 14.2.50 they came
   first and Qt's catch-all was dropped, so a voice message went to
   "othermedia" and was muted. 14.2.52 (commit 43ed27f, "Keep every
   stream match an app_id registers") keeps every match and prefers one
   on a property value over a catch-all, so there such sets would keep a
   call in "aliencall" whatever plays; not in 5.2.0.22. Note also the
   volume rules (policy-settings-common `audio_volume_rules.pl`, the
   active group and the group it limits): an alarm limits "aliencall"
   to 0 as well as "player"; the 0.9.4 measurement above read the mute
   flag, not the volume. Acquiring an "aliencall" set turned MediaState
   `inactive` with 10 steps and the fixed 38 % (2026-12-20). Seen 2026-12-14 on the C2 (5.2.0.22,
   pactl every 0.6 s, the tone picker's preview playing, sinks muted, a
   6 s hold of the class "alarm" by another process): 0.9.3-9413 in
   "player", muted and corked for the hold (10 of the 11 samples with the
   probe playing, the first taken before the hold began);
   0.9.4 in "aliencall", muted and corked in none, the preview playing
   from the start; a classic and a native call placed afterwards (ringing,
   not answered) had
   their streams in "aliencall" on sink.fast and the microphone in
   "aliencall", as before (the camera's own resource set, class
   "camera", was not checked). Both groups are routed
   to the media output; with Bluetooth hands-free on the call is parked
   on the null sink (step 3 pulls it back). CallRoute moves the streams
   in either group, so the route is the same.
2. During the call (`src/CallRoute.cpp`, libpulse): the card with a
   `communication` profile (`droid_card.primary`) switches to it. Each
   pass (`CallRoute::decide`) reads the cards, the phone's output and
   input, and puts the call on what is connected besides the phone
   (`CallRoutePlan::accessories`: a USB-C or wired headset, Bluetooth
   hands-free, or Bluetooth music mode on the device's own sink), else on
   the earpiece; the loudspeaker button goes over all of them. A device
   that comes during the call takes it, one that goes gives it back to
   the earpiece, and the route button (`CallRoute::choose`) moves it.
   Passes run at the start, on the buttons, and on PulseAudio's card
   events and sink new/remove events: no polling. A pass PulseAudio does
   not finish in time is given up; during a call one more pass follows at
   once, so the call is watched again (once until a pass gets through).

   A USB device's microphone is used only once chosen for it: a USB-C
   dongle reports one whatever is plugged into it. The call page asks
   once per device ("First call with <name>"); the answer is kept in the
   private setting `callMics` by the USB id from
   `/proc/asound/cardN/usbid` (readable inside sailjail), `usb` where that
   is unknown. A wired jack and hands-free bring their own and are not
   asked about.

   After the call the output goes back to what it was if that is still
   there (the earpiece always is, though droid lists it as not
   available); "parking" goes to a headset still plugged in, else to the
   loudspeaker; the input goes back to what it was, else to the built-in
   microphone; Bluetooth cards go back to the profile they had.

   Mainline (ALSA UCM, the Pro¹-X) has no communication mode: the call
   switches the card to its HiFi earpiece profile (the loudspeaker's on
   the button), the variant with the phone's own microphone ("Mic") where
   the card also lists one with the headset microphone ("Headset", listed
   first: with nothing plugged in, the far end heard nothing, 2026-12-06).
   Headphones on before the call keep their profile. Bluetooth is not
   followed there yet.
3. The call's own streams play through the card's low-latency output
   (`sink.fast`, property `droid.output.low_latency`), not the media
   output the policy gives the group (`sink_class_voip =
   $output_media_latency`: the Jolla Phone's `sink.deep_buffer`, the C2's
   `sink.primary_output`). `CallRoute::follow` moves them when they
   appear, after each switch of ours, and whenever PulseAudio reports
   that one of them moved away (the group has `route_audio`: a route
   change of the policy's own, a headset plugged in, moves it back to the
   media output); at most `Keys::kCallRouteMaxMoves` times a call. Only
   from another output of the call's card, from a Bluetooth device's sink
   while the call is elsewhere, and from the null sink
   (`CallRoutePlan::pullBack`): with Bluetooth hands-free on (a SIM ready)
   the policy parks the call there, where it is heard nowhere, and the
   card's low-latency output plays it on `output-bluetooth_sco` (2026-12-06,
   Jolla Phone and Moondrop earbuds: a test tone was heard only after the
   move). A sink of another card stays. The
   sinks share the card's route, so the earpiece and the loudspeaker port
   set on the primary output hold there too. Nothing needs moving back:
   the streams end with the call, and `module-stream-restore-nemo` runs
   with `restore_device=no`, so the move is not remembered for the role.
   There is no low-latency source; the microphone stays on
   `source.primary_input`, where PulseAudio reports no buffer.

   Playback during a classic call: PulseAudio's buffer plus its sink
   (pactl, the median of 10 readings), plus what waits in the player's
   queue (the stats line's "player queue", typical values), 12-05. The
   sink part is the sink's configured latency; no acoustic end-to-end
   figure was taken.

   | | before | now |
   |---|---|---|
   | Jolla Phone | 242 to 263 ms (deep_buffer; up to 470 seen) + 0 to 40 ms queue | about 75 ms (sink.fast) + 35 to 60 ms queue |
   | Jolla C2 | about 191 to 200 ms (primary_output) + 0 to 60 ms queue | 84 to 92 ms (sink.fast) + 20 to 60 ms queue |

   Of the old figure, the policy's part was the media output's: on
   deep_buffer and primary_output PulseAudio holds 90 to 145 ms in front
   of the sink whatever the player asks, plus the sink's 128 (106 on the
   loudspeaker) or 80 ms. Ours was the player's 200 ms buffer, which left
   about 100 ms in PulseAudio once on sink.fast. A phone without a
   low-latency output (or with the test switch) keeps the policy's sink;
   mainline moves the streams to the card's sink as before.

Every call starts on the earpiece, like a phone call, or on what is connected.

**Hold (0.9.3).** The call page's pause button holds a connected call
and takes it back, as the phone app's "Hold call". A classic call holds
the way matrix-js-sdk does (MSC2746): every transceiver of ours that
sends goes to sendonly (one that only received, inactive) in a
renegotiation (`m.call.negotiate`), the far end answers recvonly and shows
the hold; taken back, each goes back. Meanwhile our microphone is muted
and the far end's sound too (`volume name=farvol` in front of its
player). A far end's offer that receives nothing from us (sendonly or
inactive on its audio) puts us on hold: the page says "On hold by %1"
and our microphone is off until a later offer takes it back. The mute
button keeps its own state through a hold. Not in a video call (what the
camera does during a hold is not built), and not while a renegotiation of
ours waits (the button waits, as the camera's). Tested in tests/cpp/voip
(`holdAndTakeBack`, `theCalleeHolds`). On the phones, 2026-12-08: the
C2 (this build) held a call with the Jolla Phone (0.9.2, no hold of its
own): silence both ways (both level meters at their floor), the call
still connected 40 s into the hold (past ICE's 30 s); 10 s after taking
it back the C2 read -33 dB and the Jolla Phone -14 dB of the other's
test tone (before the hold: -14 and -51 dB). A native call has no hold in MatrixRTC: `rtc_hold`
mutes both directions here, our microphone (the others see it muted)
and the others' voices (`Voices::set_held`: silence, nothing kept, so the
call goes on with what comes after).

**Dial pad (0.9.3).** Where the far end takes key presses (RFC 4733
`telephone-event` at 48 kHz in both descriptions: an answer takes the
offer's; Rustrx's own offers carry it, payload type 101, on every call
it places, as Element's do (0.9.3, the author: so the pad works between
two Rustrx phones; `setOfferDtmf(false)` only in tests); a
renegotiation's answer names it only where that offer does), the call page has
the phone app's dial pad switch (`icon-m-dialpad`) and Silica's `Keypad`
above the buttons; each key goes out as a telephone-event of 160 ms
(`Keys::kVoipDtmfMs`) from an `rtpdtmfsrc` beside the Opus payloader
(`rtpdtmfmux`, which drops the voice for that moment, as a phone does).
webrtcbin writes only the payloads of the pad's caps (Opus) into its
descriptions, so `withTelephoneEvent` adds the line to ours, the one sent
and the one set as our local description (rtpbin's payload map is read
from it: without, the far end's keys were dropped here). A browser offers
telephone-event at 8 kHz too; only the 48 kHz one is taken. The far end's
keys are counted, not played. `rtpdtmfsrc` sends its caps
(telephone-event) to webrtcbin's audio pad as the pipeline starts, before
the microphone's first Opus, and webrtcbin answers with the codecs of that
pad's last caps: an answer made in that moment named telephone-event only,
and the call had no sound either way (0.9.3; on this machine a few calls
in each run of tests/cpp/voip; on a busy machine its caps also came
after Opus). So only Opus caps reach that pad (a probe drops the others;
a key's packets need none there), and an answer waits until they have,
at most 3 s (`Keys::kVoipAnswerCapsWaitMs`, then as before; 0.9.4). Tested in tests/cpp/voip (`offersKeysByDefault`,
`keysReachTheFarEnd`, `noKeysWhereTheFarEndHasNone`,
`anAnswerWaitsForTheMicrophone`). Transfer
(MSC2747, `m.call.replaces`) is not built: it needs a third person, a
second call beside the first, and nothing in Rustrx keeps two calls.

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
the call to the app). The ringtone is lipstick's (the category
`x-harbour-rustrx.call`, ngfd's `voip_ringtone`): it plays at the
ringer volume of Settings > Sounds (the stream restore entry
`x-ringtone-volume`, the phone app's) and not in the silent profile;
measured on the Jolla Phone 2026-12-06, the stream follows the ringer
volume while it rings. **Other sounds (0.9.3):** Settings > App >
Notifications has "Ringtone" and "Message sound", and a room's page its
own (the ringtone only where it rings), chosen from the phone's tones
(Sailfish.Ambience's ToneModel, the list the phone's Sounds page shows,
made at run time so a refused module costs only the names; where it
gives nothing, as inside sailjail on the C2 on 2026-12-08, the tones'
folder by file name, `Rustrx::systemTones`) in a dialog after the
phone's own (TonePickerDialog). Unchosen, nothing
changes. Chosen, the notification takes a category without a sound
(`x-harbour-rustrx.ringtone`; for messages `x-harbour-rustrx.messagetone`,
feedback `chat,communication_led`) and Rustrx plays the same ngfd event
itself with only `sound.filename` set (Nemo.Ngf): `voip_ringtone` with
`play.timeout` the ring's lifetime, `chat_exists` with its LED off (the
category's `communication_led` keeps the light). ngfd's profile plugin
fills `sound.filename` only where the request has none, so the stream
restore id (the ringer volume), the profile's `voip.alert.enabled` /
`im.alert.enabled` (silent profile) and the in-call rules stay ngfd's
(ngfd's source, plugins/profile; seen on the C2 on 2026-12-08 with a
Nemo.Ngf probe playing `voip_ringtone` with only `sound.filename`: in
the silent profile the event ended at once, no file opened, no stream;
in the general profile at ringer volume 0 ngfd opened the chosen .ogg
and played it on a stream with restore id `x-ringtone-volume`; and when
the probe's process quit while it rang, the stream and the file went
within 2 s). The app's own ring with a chosen tone was not rung on a
phone: on the C2 every room's ring was off (`ring=false`).
Not lipstick's `sound-file` hint: lipstick plays that through its
`default` event with `sound.enabled` forced true, which would ring in
the silent profile. As lipstick, nothing sounds in Do not disturb
(`/lipstick/do_not_disturb`). The ring stops with the notification
(closed, silenced by a volume key, answered), at the `play.timeout`,
and when the process goes (seen, above). Only files under
/usr/share/sounds/ are played (tones.js `usable`). A volume key, which otherwise sets the media
volume, silences the ring while the call page shows it, as the phone
app's IncomingCallView does: the page takes the keys through Nemo.Policy
(class "call", `ScaleButton`, only while it rings), and
`Service.silenceRing` closes the notification (lipstick stops a
feedback only when it goes) and posts it again, without a banner, in
the category `x-harbour-rustrx.silenced`, which has no feedback; the
call rings on silently with Answer and Decline. A classic call that rang unanswered (it expired,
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
  on adds one to the video transceiver (its pad requested by that
  transceiver's m-line, `sink_<mline>`: GStreamer 1.24 matched by caps
  the wrong way round and added a third m-line that named no stream, so
  the offer carried no metadata) and renegotiates: `m.call.negotiate`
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
  far end plays at the media volume, which the phone's volume keys and
  volume bar set (no boost: the top step is unity; see "Volume keys"
  below). Two phones on the
  loudspeaker in one room still howl (each one's microphone hears the
  other's loudspeaker, louder than a linear canceller follows): test
  with one on the earpiece or at low volume.

**Volume keys (prototype, 2026-12-09).** lipstick's volume bar sets the
  media volume (MainVolume2's steps) while MainVolume2 reports a call or
  a media state (`active`, `foreground`, `background`), else the ringtone
  volume of the profile. The call state comes only from the policy's
  `call` context, a cellular call or the class "ipcall"; "ipcall" is
  not given to an app: inside sailjail it was refused ("Permission
  denied", 2026-11-19), and outside it a QML Permissions probe on the C2
  got no answer in 9 s (2026-12-09; the same probe with "player" was
  granted at once). What sets the context to `voip` was not found (the
  policy's rules ship compiled). The media steps go to the stream restore entry of the role
  `x-maemo` only. Through 0.9.3 the far end played with `media.role=phone`
  at `volume=1.0`, so no key ever reached it: with a media state of
  `foreground` or `active` (seen in calls on both phones) the keys set the
  media volume, with `inactive` the ringtone volume (the report on the
  Xperia 10 III; seen on the C2 in a connected call, the bar's ringtone
  icon, 2026-12-09; which condition makes it `inactive` was not pinned
  down: a stream in "aliencall" with no Qt Multimedia sound played leaves
  it so). The player
  now plays in `x-maemo` with no volume of its own: a playing x-maemo
  stream makes MainVolume2 report `background` at least, so the keys set
  the media volume, and stream restore gives it to the call (on
  `sink.fast` too: a silent pacat on the Jolla Phone followed steps 0, 2,
  6, 11 at 0, 29, 60 and 100 %; in a call on the C2 with test build
  0.9.3-9395 the player went to `sink.fast` and the keys took it from
  79 % to 70 and 60 % and back, with the call page in front and over the
  lock screen, the bar showing "Volume", the profile untouched; a
  pacat renamed harbour-rustrx with the mark went into "aliencall" and
  followed the steps, without the mark into "othermedia"). The call's
  volume is the media volume:
  at media step 0 the far end is not heard until a key raises it; a
  notification sound ducks it by 12 dB (module-role-ducking ducks
  x-maemo); on headphones the safe-volume limit and the listening-time
  note apply; the bar says "Volume". The mark `rustrx.call=far` keeps it
  the call's stream for CallRoute (`callStream`) and the policy rule.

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

# Native calls (experimental, 0.9.1)

MatrixRTC calls without the WebView, with the people Element X and
Element Call call, in direct chats. There is no button and no setting of
their own (the author's ask, 2026-12-04: no third call button):
**"Direct Matrix call"** places whichever call the other person speaks ("Which
call" below), and in a direct chat an Element Call ring's Answer and the
room's "in a call" row join natively (`app.nativeIn`). A group room's
call keeps Element Call's page ("Element group call"). The classic
calls stay as they are.

**Which call.** "Direct Matrix call" asks the core (`rtc_pick`,
docs/PROTOCOL.md), which decides by the maintainer's rule (2026-12-05),
in this order:

1. A MatrixRTC call runs in the room, our own membership left behind not
   counted: it is joined, ringing nobody.
2. The other person has a call membership in the room's state, of any
   age, an emptied one too: they have been in a MatrixRTC call there, so
   the call is native.
3. They placed or answered a classic call there (`m.call.invite`,
   `m.call.answer`) in the last 30 days (`CLASSIC_HISTORY_DAYS`): classic.
   Only the history the phone holds counts (the event cache in memory);
   nothing is paged from the server to decide.
4. Anything else, a person on another server whose device names their
   server hides and with no history here too: native.

Before this change the same entry, then called "Direct call (Matrix VoIP)",
always placed a classic call, so a
client that speaks only classic calls was always reached; under this
rule it still is, as long as its user called or answered here within 30
days. Element X shows a classic call only as "Unsupported call". The pick
reads only what the phone has, within 2 s (on a weak connection the tap
did nothing while it asked the server for the member list, 2026-12-05).
One rule, `pick`, `classic_call_by` and `running_call` in rtc.rs, tested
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
  so that crate is ported to 0.20 as `core/rtc-backend/` (a crate of its
  own under AGPL-3.0-only, its README lists the port changes)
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
  unanswered, the other side left) is kept until the library's own leave
  is out, at most 3 s: dropped at once, it closed the room under
  the leave, which then went out in the wrong (sticky) format and the
  membership stayed until the dead man's switch. The leave is waited for,
  not slept: the library sends it while it holds the call's state, and
  asking for that state waits behind the send. One native call at a
  time: the slot holds it with a serial number, a new call takes the
  slot and the old call out of it in one step and joins once the old one
  has left, and a call that ended by itself frees only its own slot (no
  stray "ended" for an old room). Each call says "ended" once: whoever
  says it first, the call's own end or a hang up, claims it, so a call
  placed again while the old one's leave goes out ("Call again" after a
  decline) neither ends the old one a second time nor waits a fixed 3 s
  (review B1). Every end reaches the page at once:
  a hang up, the other side's end, a failure before the join (`failed`).
  A hang up while joining leaves as soon as the membership is out, so the
  other side stops ringing; a mute meanwhile is kept, and the microphone
  is published muted. A quit leaves a running call within 2 s; a crash
  leaves it by the dead man's switch. One call at all: a classic invite
  during a native call is answered busy (`user_busy`, as a second classic
  call is), and a native call is not started while a classic one runs or
  a native one runs in another room or on another account. Over the lock
  screen, Answer on an Element Call ring in a direct chat keeps the call
  window and shows the native call in it (`CallWindow.call`); the app's
  own call page waits behind the lock.
- The sound is the call's own (`rtc_audio.rs`): libpulse, linked through
  libpulse-binding, on one thread of the call's that runs a plain
  PulseAudio mainloop (waiting at most 20 ms at a time) and both streams,
  no `unsafe` of ours; a playback stream that mixes every remote voice through a short
  adaptive queue and a microphone stream, both `media.role=phone` (the
  xpolicy rule's aliencall group, as the classic calls; CallRoute's
  callStream), named `Rustrx native call` in PulseAudio's lists; WebRTC's
  audio processing module
  (echo canceller with the played sound as reference and the delay hint
  given before every microphone frame, noise suppression, gain control)
  between them. At the call's end the sound is closed on a thread of its
  own (`DropOffThread` in rtc.rs): closing joins the audio thread, which
  the core's two workers must not wait for.
- **The fast output.** The policy routes the aliencall group as VoIP,
  and on the Jolla Phone VoIP's sink class is the media output
  (`/etc/pulse/xpolicy.conf`: `sink_class_voip = $output_media_latency`,
  `sink.deep_buffer`): 128 ms of the HAL's buffer and about as much
  queued in front of it, a quarter of a second before the other person is
  heard; App Support's calls pay the same. The droid card's low-latency
  output (`sink.fast`, `droid.output.low_latency`) has 10 ms. CallRoute's
  follow() moves a call's streams there, a native call's as a classic
  call's, as PulseAudio reports them and after each port change; the
  earpiece and the loudspeaker reach them as before. Measured in a call,
  2026-12-05: 10 ms sink and 28 to 60 ms queued, against 128 and 138 ms.
- **Headsets and Bluetooth hands-free.** A native call goes where a
  classic call goes: its two streams carry the call role, so CallRoute
  (above, "The earpiece") puts them on what is connected, a USB-C or
  wired headset, Bluetooth hands-free (with a SIM that oFono sees), else
  Bluetooth music mode, else the earpiece, and the route button moves
  them. With hands-free on droid the policy parks the call on the null
  sink; `pullBack` moves the streams to the card's low-latency output,
  which plays on `output-bluetooth_sco`, and the earbuds' microphone
  comes in on `input-bluetooth_sco_headset` (2026-12-06, Jolla Phone and
  Moondrop Ultra 2: a test tone from the other side heard in the earbuds,
  the far end hearing the earbuds' microphone). In music mode the streams
  go to the device's own A2DP sink and the phone's microphone stays on.
  Mainline (the Pro¹-X) follows no Bluetooth yet: the call stays on the
  earpiece profile (a 0.9.3 attempt was dropped by the author, 12-09).
- **WebRTC's own audio device, tried and left (2026-12-04/05).** On
  2026-12-04 the own path was heard with half a second of delay, and
  WebRTC's Linux audio device (LiveKit's `PlatformAudio`: libwebrtc opens
  PulseAudio itself) replaced it. That device opens an X display as it
  starts (typing detection) through LiveKit's lazy X11 stub, which aborts
  the process without `libX11.so.6`, as on SailfishOS: a stand-in library
  with that soname next to librustrx.so answered "no display". The delay
  turned out to be the media output (above), which both paths paid; on
  the fast output a call through each, back to back on 2026-12-05, was
  not told apart by ear, measured 55 ms (WebRTC's device: 10 ms sink, 28
  to 60 ms queued) and 45 to 70 ms (own path: 10 ms sink, 22 to 29 ms
  queued, its own queue at most 30 ms); heard again on the phone through
  2026-12-06, about 20 ms more than the device and not told apart by ear.
  So the own path stays, and with it no stand-in libX11 (review item 7).
  The device and the stand-in are in this PR's first commit, if the own
  path's echo cancelling ever falls short.
- **The call server's token.** Joining asks the focus's JWT service
  (LiveKit's `/sfu/get`) for an SFU token with an OpenID token of ours,
  which proves who we are to that server. The focus URL is taken from the
  call's membership events, which the other members write: a member could
  name a server of theirs and receive that OpenID token. So the request
  goes only over HTTPS and gives up after 15 s (`livekit_http` in rtc.rs),
  and the token proves only our Matrix ID, nothing else (OpenID tokens open
  no other API). The homeserver's own transports come from the SDK's
  discovery (`/rtc/transports`, else the well-known `rtc_foci`).
- The UI: `src/NativeCall.h` has Voip's properties and names (states
  outgoing, connecting, connected, idle; end reasons in Voip's words where
  VoipPage has a text), and Rustrx wires it as it wires Voip: CallRoute,
  CallState (dark at the ear, proximity), the CPU keepalive, the
  stand-in's stay. VoipPage shows either; `app.call` in harbour-rustrx.qml
  is whichever call runs.

**Licence.** matrix-rust-rtc is AGPL-3.0-only (or Element's commercial
licence); `core/rtc-backend/` is a modified copy of it under AGPL-3.0-only, a crate
of its own; core/deny.toml allows AGPL for these crates only.
GPLv3 section 13 and AGPLv3 section 13 allow combining the two in one
library; Rustrx's own code stays GPL-3.0-or-later, while the combined
`librustrx.so` is conveyed under GPLv3 with AGPLv3's network clause for
those parts (Rustrx's source is public, so its offer is met). LiveKit's
crates are Apache-2.0, libwebrtc BSD-3-Clause. core/deny.toml allows
AGPL-3.0-only for the matrix-rtc-* crates and rustrx-rtc-backend only. Whether that is acceptable is the author's call.

**Building.** core/build-aarch64.sh: every C++ file of the build
(webrtc-sys's, the cxx crate's) compiles against the Chromium libc++
shipped with LiveKit's libwebrtc (`-nostdinc++` and its include folders
first, the defines of its webrtc.ninja), with clang 21 or newer as the
target's C++ compiler (CLANGXX; cargo-zigbuild would hand it zig's, whose
libc++ clashes) and an SDK target as sysroot (SAILFISH_SYSROOT: its whole
usr/include, glib's lib folder and libpulse.so; the script's header says
how to copy them out of the SDK's build engine). libwebrtc itself is
pinned: tag webrtc-a545de4, linux-arm64, downloaded once into
RUSTRX_CACHE, checked against its sha256 and handed on as
LK_CUSTOM_WEBRTC, so the build checks what it links and runs offline
after the first time. The link stays zig's; the library then needs libc,
libm and libpulse, glibc symbols up to 2.35. The nightly workflow does the
same for the tests on x86_64 (clang 21 from apt.llvm.org, the x64
archive by its own sha256).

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

**What the call page says** (2026-12-05, after calls over a hotspot):
"Calling…" with a ringback tone while it rings at the other end
(classic calls too): `qml/sounds/ringback.wav`, 425 Hz for 1 s every 5 s
(the European ringing tone), played as call sound on the call's route:
since 0.9.4 by `CallTone` (src/CallTone.h), the file through GStreamer's
pulsesink with `media.role=phone` and no volume of its own, made by a
Loader only while it rings, each cycle from the start on the same open
stream, paused (corked) at the file's end until the next, as the
SoundEffect's was; through 0.9.3 a QML `SoundEffect` of category "phone", whose Qt
Multimedia resource set put the app's streams in the policy's "player"
group (see "The earpiece", step 1; since 0.9.4 that set is of the class
"aliencall"). Not ngfd's tone generator
(`indicator`, pattern `ring`): the audio policy mutes that tone stream
("indtone", group cstone), seen with Do not disturb on (2026-12-05); "Connecting…" from the answer
until the handshake is done, their voice reaching us
(`CallEvent::StreamStarted`, microphone) and decrypting
(`FrameEncryptionState::Ok`), or 5 s of their voice with no word on its
encryption (an unencrypted room); only then the time. Before, the page
said "connected" as their membership appeared, two seconds before
anything could be heard. A dropout (`Interruptions`: our media or theirs
reconnecting) shows "Reconnecting…" instead of the time. Every 5 s the
log has one line of what arrived from them (`receive_stats`: packets,
lost, KB, jitter, ms played, ms concealed, gaps; numbers only), which
tells "nothing arrives" from "arrives but does not play". "Direct Matrix call"
picks from what the phone has (no member list from the server: on a bad
connection the tap did nothing, and three taps later the app was
closed), at most 2 s; the call's SFU connection is closed at its end (a
dropped one stayed up and reconnected 8 minutes later).

**In Rustrx, 2026-12-04/05** (the app on the same Jolla Phone, Element X
26.12 on an iPhone; native calls in a direct chat): placed, answered,
hung up on either side; earpiece, loudspeaker and back (CallRoute's
log). With the media output the delay was heard as clearly more than
the iPhone's; on the fast output as much better. Not tested in the app
yet: a classic call picked by "Direct Matrix call".

**Call rooms (0.9.3).** A room whose type is MSC3417's
`org.matrix.msc3417.call` (Element's video rooms; `call_room` in the room
row, the SDK's `Room::is_call`) has the camera mark in the room list (lit
while its call runs), opens as a chat like any room, and its page has the
call row always: "Call room, tap to start the call" while no call runs
there, "Call in progress, tap to join" while one does. The tap opens
Element Call (`call_start`) with intent
join_existing whether or not anyone is in it, Rustrx asking for no ring
or notification (no `sendNotificationType`), as Element's video rooms
(models/Call.ts), and joins at once (the lobby is skipped, below).
Joining shows camera and microphone on, as Element Call's defaults; in a
call room the call page lifts its cover as soon as our own membership is
sent (`CallGate.ownJoinedIn`: the driver's answer to Element Call's
send_event of the membership, with its event id), so the first one in
sees Element Call's own view while waiting; other calls keep the cover
until someone else is in the call. Element Call's own preset sends a
notification (`sendNotificationType` "notification",
UrlConfiguration.ts; the URL can only ask for ring or notification, not
none) when the first person joins: the other phone showed it as an
incoming call notification and a "Call" row (0.9.3 test, 12-09). Since
0.9.3 the receiving side ignores a call room's call notifications
(`call_room_notice` in call.rs: the sync's ring handler and both push
paths drop it, `row_filter` in timeline.rs leaves the "Call" row out
of a call room's timeline, and `seen` in unread.rs counts it neither
unread nor notifying, since in an encrypted room the server's rules
mark it to notify and the room's line came up with "1" on the first
test of the fix): no notification, no call page, no ring.

**The lobby (0.9.3).** Every call Rustrx opens skips Element Call's lobby
(`skipLobby`, `call_widget_config` in call.rs): each start is a tap that
already means start or join. Element Call's presets keep the lobby for
the group intents (start_call, join_existing), and it stayed under the
call page's cover: tested 12-09 in a private room of the two phones
(not direct, not a call room), the C2's start (intent StartCall) sat
under "Call is being established" for over a minute, sent no membership
and rang nobody; started with the lobby skipped, the jp26 rang at once,
and its answer (intent JoinExisting) showed the lobby with "Join call"
to press again (the cover lifted, since the C2 was in the call). Call
rooms had the same bug first (nobody ever joined). A tap in the room list only opens the chat, so
nothing goes live from the list. The create page's "Call
room" makes one (the creation's `type`, call memberships open to members
as in every room Rustrx makes, widgets to admins: Element's
createRoom.ts). Element's older Jitsi video rooms (`io.element.video`)
are not marked: Rustrx has no Jitsi.

**Open.** Video; group calls natively (the core joins a group room's
call as it is, but the page shows a call as a one-to-one one and it was
tried with two people only, so the pulley's "Element group call" keeps
the WebView); answering a native call from the stand-in or a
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
(`app.callPage()`, logged as "calls: web engine"). Tested with the
next153 WebView on both test phones in an encrypted room (0.9, see
"Element Call glitches" below).

Server notes: matrix.org's LiveKit service refuses one optional
cross-origin request (`delegate_delayed_leave`); Element Call goes on.

Test tooling: `Rustrx::dev()` over D-Bus (see `src/Rustrx.h`), enabled
by a file `dev-commands` in the data folder; `call_start` takes
`skip_lobby` (ignored since 0.9.3, every call skips the lobby). Native calls: `{"rtc": "direct"|"answer"|"mute"|"hangup"|"status",
"room_id", "on"}` (src/DevHook.h), "direct" as the "Direct Matrix call" entry
places it. The page logs the widget API's flow (actions only) and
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
(fixed: an admin's call opens it to the members, new rooms allow it;
since 0.9.2 the admin is asked first, "calls_closed": Allow opens them,
Back calls as it is; and
"Roles and permissions" has the row "Take part in calls"),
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


## Element Call glitches (0.9, 2026-12-05)

The author's report: on the C2 a white screen and garbled screens while
the call waits for the other side, an error about pictures that did not
load, and no way to turn on the camera or the microphone; on the jp26 it
works better. Both phones: SFOS 5.2.0.22, the same add-on (xulrunner-qt5-next153
153.2.0-12, sailfish-components-webview-qt5-next153 1.7.0-3,
embedlite-components-qt5-next153 2.0.0-9) and Mali GPUs (C2: Unisoc T606,
720x1600 at pixel ratio 1.0, Gecko devPixelsPerPx 1.5; jp26: MT6858, ratio
1.5, devPixelsPerPx 2). Measured with temporary logging in the installed
call page (not in Rustrx).

**The picture error was Rustrx's.** "Loading the picture did not work"
came from the chat attached to the call page: a row reused for the call
event still had `msgType` "image" when `onEventIdChanged` asked for its
picture, and the core answered "no media in this event". Two errors at
every call start, on both phones. `MessageDelegate` now asks by the row's
current `model.type` (`mediaRowNow`, tests/test_gif_rows.py).

**Camera and microphone (the C2).** The jp26's profile has had both
allowed for call.element.io since 2026-11-15 (a "Remember"), the C2's
had none. Element Call keeps its microphone and camera buttons disabled
(`aria-disabled`, measured on the C2; greyed in the jp26's screenshots too)
while it rings, and asks for the
devices only later; on the C2 every request (here set off by a test
`getUserMedia` from the frame script) then put the engine's dialog
over the call page, one per request (the microphone twice, then the
camera), and nothing was kept without "Remember". While a dialog is up the
call page is not active and the web view stops. The call page now gives
the origin both permissions through `PermissionManager.add` once the view
is up (called in `Component.onCompleted` the grant was lost: the engine
was not there yet). With it a `getUserMedia({audio})` resolves in 24 ms
without a dialog on the C2.

**A ring over the joining call.** On the jp26 the ring of the C2's call
came a few seconds after its own join (the sync brings it late), and the
ring page went over the call page: the page left the front, the web view
was hidden (`visibilityState` hidden) and the jp26 was in the call
without showing it. A ring for the room whose call page is open on the
shown account now ends as answered (`ringForOpenCall` in call-gate.js);
joining from the room while it rings ends its ring too.

**The white and empty screens at the start (the hand-over).** From the
push of the call page: the add-on's view paints white (`backgroundColor`
#ffffff) before it has a page, then transparent (the ambience and the
view's own busy indicator show through), then Element Call's
"Loading...". C2: white about 1.7 s, the page loaded after about 6 s;
jp26: white about 1.8 s, loaded after 2.7 s. Not changed (a cover is a
look choice; proposed to the author).

**The cover (the author's choice, 12-05).** From the push until someone
else is in the call the web view is hidden (opacity 0, so it goes on
rendering) and the page shows its own background (the ambience) and a
large busy indicator in the middle, as the add-on itself shows in its
transparent phase. The signal is the driver's: a call membership state
event (`org.matrix.msc3401.call.member` or `m.rtc.member`) with content,
from another user, in a toWidget `update_state` (the room's state, so a
join to a running call shows it at once) or `send_event`
(`memberJoinedIn` in call-gate.js). Own memberships do not count (a stale
one of this device would lift the cover at once), nor emptied ones (a
leave) or ones past their `expires`. Element Call sends the host no
"connected" message (its client actions are join, device_mute,
set_always_on_screen, tile_layout, spotlight, close), so there is no
second signal; with nobody joining the cover stays until the user goes
back, which hangs up as before. Element Call's controls are under the
cover and still take taps there.

**A fatal error lifts the cover (the author, 12-05).** When Element Call
stops on its own error screen before anyone joined, the cover goes, so the
user reads that screen instead of an endless spinner. Every fatal error
ends in Element Call's error boundary, which replaces the call with the
error screen and logs it (`GroupCallErrorBoundary.tsx` in v0.29: "Error
boundary caught:" and the error; the page of 11-18 logged the error object
with its `category` and `code`, `E2EE_NOT_SUPPORTED` on Gecko 115). Those
console lines come through call-bridge.js; `fatalError` in call-gate.js
tells them from the rest, and CallPage's `coverLifted` is `peerJoined ||
fatalError`. Errors Element Call recovers from or only notes do not count:
a LiveKit line such as `ServerUnreachable` on its own, `MissingKey`
before a key arrives. A LiveKit connect that fails does count: Element
Call turns it into `LivekitConnectionError` (`SFU_ERROR`, the reason
`ServerUnreachable` named on the screen; its own test
`GroupCallErrorBoundary.test.tsx`), which ends in the boundary; measured
on the C2 with the token service unreachable: `OPEN_ID_ERROR`, the cover
lifted on Element Call's "Something went wrong" screen. Element Call sends the host no message of its own
for an error: on an error it stays open "until the user reads it" and asks
to be closed (`io.element.close`) only from the error screen's Close.

**Update, evening 12-05: the one frame a second found.** The engine
treats the call page's document as an in-process frame out of view and
throttles it (`layout.throttle_in_process_iframes`, true by default): one
`requestAnimationFrame` a second for any https page in the view
(example.org too), 60 a second for data: and file: pages. With the pref
off (Rustrx's own engine profile, set by the call page) Element Call runs
at 60 a second on the C2 and 90 on the jp26. The undrawn frames are a
second matter: on the C2 the pref together with an opaque page background
gave clean frames in three runs of three; on the jp26 the view stayed
empty while it rang in every run with the pref, but drew in the runs where
a camera or microphone was taken (the media then drives the drawing).
Element Call framed inside a file: page of the app draws cleanly on both
phones at the display's rate, but there the camera fails ("NotReadableError:
Failed to allocate videosource", both phones; the microphone works) and its
widget messages need a stand-in `window.parent`.

**The garbled and empty screens while it rings: the add-on's renderer.**
While Element Call waits for the other side its page gets one
`requestAnimationFrame` a second on both phones (Gecko's rate for a
throttled document), with the event loop idle, the document visible
(`hidden` false, the browsing context active) and the view active. The
frames the view shows alternate between Element Call's page and frames
that were never drawn: transparent on the jp26 (the ambience shows), random
blocks on the C2. The same view with a plain page runs at 60 frames a
second and draws cleanly, so the call page, the attached chat and the page
stack are not the cause. Tried without effect: an opaque page background,
no CSS animations, transitions or `will-change`, focus on the view, a
running QML animation, a 1 px resize after load, `layout.frame_rate` 60.
`layout.throttled_frame_rate` 60 brought the rate to about 40 a second
but the frames still dropped (and it is an engine-wide pref; not kept).
The add-on carries its own compositor and vsync code (its log markers
`EL-AS no dispatcher on thread, sleep-fallback active`, `EL-W4 buffer
busy - retry`, `EL-VETO publish skipped`, `EL-synthFP`); that is where it
has to be fixed. The author sees it only until the other side is in; a
connected call on both phones with this build was not measured (open), nor
why in one test run both pages closed ten seconds after the jp26 joined.
The order in the logs: an error from Element Call on the C2 (its text is
not logged), then on the jp26 the driver's `update_state` (a membership
change) and right after it Element Call's own `set_always_on_screen` and
`io.element.close`, its normal end of a call; the C2 closed a second
later. Most likely the C2's Element Call failed and left, and the jp26's
ended the direct call because the other side had gone. What failed on
the C2 needs its console text, which only a diagnosis build logs.
Not yet checked either: the call page with its new
`Sailfish.WebView.Controls` import on the system WebView (unencrypted
rooms without the add-on), and whether the C2 publishes picture and sound
once connected with the grant.

**What 0.9 does (built and tested 12-05 night, 922.ecall6).** The call page
sets `layout.throttle_in_process_iframes` false; the bridge puts Element
Call's own dark colour (#101317) under its page (the author's yes); the
view is covered (opacity 0, the page's ambience and a large busy
indicator) until another user's call membership comes (`memberJoinedIn`);
camera and microphone are granted to the origin (`PermissionManager`).
Element Call turns devices on only once it has listed them by name, and
the engine names them only after a capture: when Element Call joins, the
bridge takes the microphone once and stops it at once (`rustrx:probed`),
and the call page takes the view out of view for 300 ms and back, after
which the engine tells the page and Element Call lists the devices and
turns on microphone and camera (a "devicechange" or "visibilitychange"
sent from the page did not do it, measured on the C2). A call started
while its room's ring page is in front takes that page's place (pushed
above it, the ring page showed "is calling you" after the hang-up).

Tested on both phones (C2 and jp26, SFOS 5.2.0.22, add-on 153.2.0), five
calls in the test DM, three placed from the jp26 and two from the C2: the
cover while it rings, then both sides' cameras on both screens (each the
other's picture large and its own small), microphone and camera buttons
on, a sink input and a source output of the engine on both phones
(PulseAudio, uncorked), hang-up on one side ends the other's page within
2 s, and a second call right after works. The C2's system media volume
(role x-maemo) stood at 0 %: a setting of that phone, not Rustrx. Element
Call on the C2 logs a "MissingKey ... at index 0" for the other side as
the call starts (its keys come a moment later) and a ResizeObserver note.
The C2's LiveKit (tchncs.de) failed once in the afternoon
("ServerUnreachable"), not in these calls.

Open: with nobody joining the cover stays, also over an error page of
Element Call (seen on the system WebView, where an encrypted room ends in
E2EE_NOT_SUPPORTED behind it); back hangs up.
