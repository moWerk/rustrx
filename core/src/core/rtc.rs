// SPDX-License-Identifier: GPL-3.0-or-later
//! Native calls: MatrixRTC without the WebView (docs/CALLS.md "Native
//! calls"). Element's matrix-rust-rtc keeps who is in the call, the media
//! keys and the ring; rtc_backend.rs is its Matrix side on this SDK; LiveKit's
//! client carries the media, encrypted per participant; rtc_audio.rs is the
//! sound. The UI sees one call at a time through "rtc" events.
//!
//! The call joins in the room-state format (`org.matrix.msc3401.call.member`),
//! the one Element X and Element Call use by default (2026-12); the newer
//! sticky format needs a later SDK than 0.20 (rtc_backend.rs).

use super::*;
use std::borrow::Cow;

use futures_util::StreamExt;
use livekit::options::TrackPublishOptions;
use livekit::prelude::{LocalAudioTrack, LocalTrack, RemoteTrack, RtcAudioSource, TrackSource};
use livekit::webrtc::audio_source::native::NativeAudioSource;
use livekit::webrtc::audio_source::AudioSourceOptions;
use livekit::webrtc::audio_stream::native::NativeAudioStream;
use livekit::webrtc::prelude::AudioFrame;
use livekit::RoomEvent;
use matrix_rtc_call::{CallEnd, CallIntent, CallJoinOptions, CallKind, CallStatus, JoinOptions, JoinTransport, RingConfig, RtcClient};
use matrix_rtc_call_sdk::{attach_livekit, LiveKitAttachOptions, LiveKitAttachment, MediaAttachment};
use matrix_rtc_core::compat::MembershipFormat;
use matrix_rtc_core::{MatrixBackend, RoomOptions};
use matrix_sdk::deserialized_responses::RawAnySyncOrStrippedState;
use matrix_sdk::ruma::events::StateEventType;
use tokio::sync::mpsc;

use super::rtc_audio::{CallAudio, Voices, FRAME, RATE};
use super::rtc_backend::SdkMatrixBackend;

/// How long a call the library ended is kept, so that its own leave goes
/// out before the room closes (a leave after that has lost the room's format
/// and would go out as a sticky event; seen 2026-12-04, a declined ring).
const LIBRARY_LEAVE_MS: u64 = 3_000;
/// How long a hang up waits for the call to be over before it lets go.
const HANGUP_WAIT_MS: u64 = 10_000;
/// How long PulseAudio may take to open the call's streams.
const AUDIO_OPEN_MS: u64 = 5_000;

enum Ctl {
    Hangup,
    Mute(bool),
}

pub(crate) struct NativeCall {
    room_id: String,
    ctl: mpsc::UnboundedSender<Ctl>,
    task: JoinHandle<()>,
    /// set at the hang up: the UI has its "ended" then, and hears nothing
    /// more of this call while it leaves
    quiet: Arc<std::sync::atomic::AtomicBool>,
}

/// The "rtc" event's name for a call's state.
fn state_name(status: &CallStatus) -> &'static str {
    match status {
        CallStatus::Connecting => "connecting",
        CallStatus::Calling { .. } => "calling",
        CallStatus::Connected { .. } => "connected",
        CallStatus::Ended { .. } => "ended",
    }
}

/// Why a call ended, as the "rtc" event says it.
fn end_name(reason: &CallEnd) -> String {
    // the library's names (Declined, NoAnswer, OthersLeft, ...) in snake case
    let debug = format!("{reason:?}");
    let name = debug.split(['(', ' ', '{']).next().unwrap_or("");
    let mut out = String::new();
    for (i, c) in name.chars().enumerate() {
        if c.is_ascii_uppercase() {
            if i > 0 {
                out.push('_');
            }
            out.push(c.to_ascii_lowercase());
        } else {
            out.push(c);
        }
    }
    out
}

/// How the join goes: in a direct chat a one-to-one call (ringing the
/// other member, unless `answer`ing their ring or joining their call),
/// elsewhere a group call that rings nobody.
fn call_kind(answer: bool, direct: bool, intent: CallIntent) -> CallKind {
    match (direct, answer) {
        (true, true) => CallKind::Direct { ring: None },
        (true, false) => CallKind::Direct {
            ring: Some(RingConfig { lifetime_ms: None, intent: Some(intent.as_str().to_owned()) }),
        },
        (false, _) => CallKind::default(),
    }
}

/// What a direct chat's call speaks, and why: "Direct call" picks it
/// (docs/CALLS.md "Which call"), so there is no button per protocol.
#[derive(Debug, PartialEq)]
enum Pick {
    /// a MatrixRTC call runs in the room: joined, not rung
    Running,
    /// the other member has been in a MatrixRTC call here (their membership
    /// stays in the room's state, emptied once they left)
    Member,
    /// one of their devices is Element X ("Element X iOS", "Element X
    /// Android"), which cannot answer a classic call
    ElementX,
    /// their devices are known, and none is Element X: a classic call
    Other,
    /// nothing known (no devices, or their names hidden, as a server does
    /// for another server's users by default): MatrixRTC, where Element X is
    Unknown,
}

impl Pick {
    fn native(&self) -> bool {
        !matches!(self, Pick::Other)
    }
    fn as_str(&self) -> &'static str {
        match self {
            Pick::Running => "running",
            Pick::Member => "member",
            Pick::ElementX => "element_x",
            Pick::Other => "other",
            Pick::Unknown => "unknown",
        }
    }
}

/// The pick from what the room and the other member's devices say, in this
/// order; `names` are their devices' display names, None where hidden.
fn pick(running: bool, member: bool, names: &[Option<String>]) -> Pick {
    if running {
        Pick::Running
    } else if member {
        Pick::Member
    } else if names.iter().flatten().any(|n| n.starts_with("Element X")) {
        Pick::ElementX
    } else if names.iter().any(Option::is_some) {
        Pick::Other
    } else {
        Pick::Unknown
    }
}

impl Core {
    /// Which call "Direct call" places in this direct chat: answered by
    /// "rtc_pick" with `native` (a native call; `join` when one runs) or not
    /// (a classic call), and `why`.
    pub(crate) async fn rtc_pick(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let running = room.has_active_room_call();
        let peer = rtc_peer(&room).await;
        let mut member = false;
        let mut names = Vec::new();
        if let Some(peer) = &peer {
            for kind in super::call::CALL_MEMBER_TYPES {
                let Ok(events) = room.get_state_events(StateEventType::from(kind)).await else { continue };
                member |= events.iter().any(|ev| match ev {
                    RawAnySyncOrStrippedState::Sync(raw) => raw_value(raw).get("sender").and_then(Value::as_str) == Some(peer.as_str()),
                    _ => false,
                });
            }
            if let Ok(devices) = room.client().encryption().get_user_devices(peer).await {
                names = devices.devices().map(|d| d.display_name().map(str::to_owned)).collect();
            }
        }
        let p = pick(running, member, &names);
        tracing::info!(why = p.as_str(), devices = names.len(), "rtc: direct call picked");
        self.emit(json!({"ev": "rtc_pick", "room_id": room_id, "native": p.native(), "join": p == Pick::Running, "why": p.as_str()}));
        Ok(())
    }

    pub(crate) async fn rtc_call(&'static self, room_id: &str, answer: bool, video: bool) -> Result<()> {
        self.rtc_hangup().await;
        let room = self.room(room_id).await?;
        let (ctl, rx) = mpsc::unbounded_channel();
        if video {
            tracing::info!("rtc: video asked; native calls are voice only so far");
        }
        let quiet = Arc::new(std::sync::atomic::AtomicBool::new(false));
        let task = self.rt.spawn(self.rtc_run(room, answer, rx, quiet.clone()));
        *self.rtc.lock().await = Some(NativeCall { room_id: room_id.to_owned(), ctl, task, quiet });
        Ok(())
    }

    /// Ends the native call, if any: the UI hears "ended" at once, the leave
    /// goes on behind it, waited for a while (a new call waits for it).
    pub(crate) async fn rtc_hangup(&self) {
        let Some(call) = self.rtc.lock().await.take() else { return };
        tracing::info!("rtc: hang up");
        call.quiet.store(true, std::sync::atomic::Ordering::Release);
        let _ = call.ctl.send(Ctl::Hangup);
        self.emit(json!({"ev": "rtc", "room_id": call.room_id, "state": "ended", "reason": "hangup"}));
        let mut task = call.task;
        if tokio::time::timeout(Duration::from_millis(HANGUP_WAIT_MS), &mut task).await.is_err() {
            tracing::warn!("rtc: the call did not end in time; stopped");
            task.abort();
        }
    }

    pub(crate) async fn rtc_mute(&self, on: bool) -> Result<()> {
        let st = self.rtc.lock().await;
        let call = st.as_ref().context("no native call")?;
        call.ctl.send(Ctl::Mute(on)).ok().context("the native call is over")
    }

    async fn rtc_run(&'static self, room: Room, answer: bool, ctl: mpsc::UnboundedReceiver<Ctl>, quiet: Arc<std::sync::atomic::AtomicBool>) {
        let room_id = room.room_id().to_string();
        if let Err(e) = self.rtc_drive(&room, answer, ctl, &quiet).await {
            tracing::warn!("rtc: call failed: {e:#}");
            if !quiet.load(std::sync::atomic::Ordering::Acquire) {
                self.emit(json!({"ev": "rtc", "room_id": room_id, "state": "ended", "reason": "failed"}));
            }
        }
        // the slot is free again, unless a new call took it meanwhile
        let mut slot = self.rtc.lock().await;
        if slot.as_ref().is_some_and(|c| c.room_id == room_id && c.task.is_finished()) {
            *slot = None;
        }
    }

    async fn rtc_drive(
        &'static self,
        room: &Room,
        answer: bool,
        mut ctl: mpsc::UnboundedReceiver<Ctl>,
        quiet: &std::sync::atomic::AtomicBool,
    ) -> Result<()> {
        let t0 = std::time::Instant::now();
        let ms = || t0.elapsed().as_millis() as u64;
        let room_id = room.room_id().to_string();
        let client = room.client();
        let direct = room.is_direct().await.unwrap_or(false) && room.joined_members_count() <= 2;
        let peer = rtc_peer(room).await;
        let peer_name = match &peer {
            Some(u) => member_name(room, u).await,
            None => room_name(room),
        };
        let peer = peer.map(|u| u.to_string()).unwrap_or_default();
        let muted = std::sync::atomic::AtomicBool::new(false);
        let emit = |state: &str, extra: Value| {
            if quiet.load(std::sync::atomic::Ordering::Acquire) {
                return;
            }
            let mut ev = json!({
                "ev": "rtc", "room_id": room_id, "state": state, "peer": peer, "peer_name": peer_name,
                "direct": direct, "muted": muted.load(std::sync::atomic::Ordering::Relaxed),
            });
            if let (Some(o), Some(e)) = (ev.as_object_mut(), extra.as_object()) {
                o.extend(e.clone());
            }
            self.emit(ev);
        };
        emit(if direct && !answer { "calling" } else { "connecting" }, json!({}));
        tracing::info!(direct, answer, "rtc: joining");

        // joining: the membership, then the SFU's token and connection. A
        // hang up meanwhile stops here; a membership already sent then ends
        // by the library's delayed leave
        let backend = Arc::new(SdkMatrixBackend::new(client));
        let join = async {
            let rtc = RtcClient::new(backend.clone());
            let rtc_room = rtc
                .room(room_id.clone(), RoomOptions { format: MembershipFormat::RoomState })
                .await
                .map_err(|e| anyhow::anyhow!("rtc room: {e}"))?;
            rtc_room.seeded().await;
            tracing::info!(ms = ms(), "rtc: room read");
            let mut join = JoinOptions { slot_id: "m.call#room".to_owned(), ..JoinOptions::application("m.call".to_owned()) };
            join.transport = JoinTransport::Advertised;
            let intent = CallIntent::Audio;
            let call = Arc::new(
                rtc_room
                    .join_call(CallJoinOptions { join, kind: call_kind(answer, direct, intent), reactions: None, intent: Some(intent) })
                    .await
                    .map_err(|e| anyhow::anyhow!("join: {e}"))?,
            );
            tracing::info!(ms = ms(), "rtc: membership sent");
            let backend: Arc<dyn MatrixBackend> = backend.clone();
            let options = LiveKitAttachOptions {
                http: None,
                auto_subscribe: true,
                stability: Default::default(),
                own_reconnect_budget: None,
                sfu_fallback: false,
                allow_livekit_get_token: false,
            };
            match attach_livekit(&call, backend, options).await {
                // the attachment lives as long as the call: its engine runs
                // the connections (dropped, nothing connects to the SFU) and
                // its key bridge installs the media keys
                Ok(mut a @ LiveKitAttachment { media: MediaAttachment { own_connection: Some(_), .. }, .. }) => {
                    let c = a.media.own_connection.take().expect("matched above");
                    Ok((rtc, rtc_room, call, c, a))
                }
                other => {
                    let why = match other {
                        Err(e) => format!("attach: {e}"),
                        Ok(_) => "the call publishes on no LiveKit focus".to_owned(),
                    };
                    if let Ok(c) = Arc::try_unwrap(call) {
                        let _ = c.leave(Default::default()).await;
                    }
                    Err(anyhow::anyhow!(why))
                }
            }
        };
        let (_rtc, _rtc_room, call, connection, _attachment) = tokio::select! {
            joined = join => joined?,
            _ = wait_hangup(&mut ctl) => {
                tracing::info!(ms = ms(), "rtc: hung up while joining");
                return Ok(());
            }
        };
        tracing::info!(ms = ms(), "rtc: media attached");

        // the media on its own task: the SFU connection, our microphone, the
        // others' voices, the sound. The status below goes to the UI from now
        // on, whatever the media does
        let voices = Voices::default();
        let track: Arc<std::sync::Mutex<Option<LocalAudioTrack>>> = Default::default();
        let media = self.rt.spawn(self.rtc_media(connection, voices, track.clone(), t0));

        let mut status = call.subscribe_status();
        let mut last = String::new();
        let mut hung_up = false;
        loop {
            let now = call.status();
            let name = state_name(&now);
            if name != last {
                last = name.to_owned();
                match &now {
                    CallStatus::Connected { since_ms, .. } => emit(name, json!({"since_ms": since_ms})),
                    CallStatus::Ended { .. } => {}
                    _ => emit(name, json!({})),
                }
                tracing::info!(ms = ms(), "rtc: {now:?}");
            }
            if matches!(now, CallStatus::Ended { .. }) {
                break;
            }
            tokio::select! {
                c = ctl.recv() => match c {
                    Some(Ctl::Mute(on)) => {
                        if let Some(t) = track.lock().unwrap().as_ref() {
                            if on { t.mute() } else { t.unmute() }
                        }
                        muted.store(on, std::sync::atomic::Ordering::Relaxed);
                        emit(&last, json!({}));
                    }
                    Some(Ctl::Hangup) | None => { hung_up = true; break }
                },
                _ = status.changed() => {}
            }
        }

        // the sound and the SFU first, so the end is heard at once
        media.abort();
        let reason = match call.status() {
            CallStatus::Ended { reason } => end_name(&reason),
            _ => "hangup".to_owned(),
        };
        if hung_up && !matches!(call.status(), CallStatus::Ended { .. }) {
            match Arc::try_unwrap(call) {
                Ok(c) => {
                    if let Err(e) = c.leave(Default::default()).await {
                        tracing::warn!("rtc: leave failed: {e}");
                    }
                }
                Err(c) => drop(c),
            }
        } else {
            // the library leaves by itself; the call stays until that is out
            tokio::time::sleep(Duration::from_millis(LIBRARY_LEAVE_MS)).await;
            drop(call);
        }
        tracing::info!(ms = ms(), reason, "rtc: ended");
        emit("ended", json!({"reason": reason}));
        Ok(())
    }

    /// The call's media until it is aborted: waits for the SFU, publishes the
    /// microphone, plays every remote voice, runs the sound. PulseAudio is
    /// opened on a blocking thread, never on the core's two workers.
    async fn rtc_media(
        &'static self,
        connection: matrix_rtc_livekit::LiveKitTransportConnection,
        voices: Voices,
        track_slot: Arc<std::sync::Mutex<Option<LocalAudioTrack>>>,
        t0: std::time::Instant,
    ) {
        let ms = || t0.elapsed().as_millis() as u64;
        let session = connection.wait_connected().await;
        tracing::info!(ms = ms(), "rtc: SFU connected");
        // WebRTC's own PulseAudio device, as on a phone: the microphone feeds
        // the call and remote voices play from WebRTC's audio loop, echo
        // cancelled there, with no queue of ours between them (ours, below,
        // added half a second and more, 2026-12-04). Its streams are told
        // apart by their client name (CallRoute, the xpolicy rule)
        let platform = tokio::time::timeout(
            Duration::from_millis(AUDIO_OPEN_MS),
            tokio::task::spawn_blocking(|| {
                // before the device's first XOpenDisplay (rtc_audio.rs)
                super::rtc_audio::load_x11_standin();
                livekit::PlatformAudio::new()
            }),
        )
        .await;
        match platform {
            Ok(Ok(Ok(platform))) => {
                let track = LocalAudioTrack::create_audio_track("microphone", platform.rtc_source());
                let published = session
                    .room()
                    .local_participant()
                    .publish_track(LocalTrack::Audio(track.clone()), TrackPublishOptions { source: TrackSource::Microphone, ..Default::default() })
                    .await;
                match published {
                    Err(e) => tracing::warn!("rtc: publishing the microphone failed: {e}"),
                    Ok(_) => tracing::info!(ms = ms(), "rtc: microphone published, sound through WebRTC's PulseAudio device"),
                }
                *track_slot.lock().unwrap() = Some(track);
                // held until this task is aborted at the call's end
                let _platform = platform;
                std::future::pending::<()>().await;
                return;
            }
            Ok(Ok(Err(e))) => tracing::warn!("rtc: WebRTC's audio device failed ({e}); the call's own sound instead"),
            Ok(Err(e)) => tracing::warn!("rtc: WebRTC's audio device failed ({e}); the call's own sound instead"),
            Err(_) => tracing::warn!("rtc: WebRTC's audio device did not answer in time; the call's own sound instead"),
        }
        // no queue in LiveKit's source (0): our 10 ms frames go straight to
        // WebRTC, as they come; a queue there only added delay (1 s at most)
        let source = NativeAudioSource::new(AudioSourceOptions::default(), RATE, 1, 0);
        let track = LocalAudioTrack::create_audio_track("microphone", RtcAudioSource::Native(source.clone()));
        let published = session
            .room()
            .local_participant()
            .publish_track(LocalTrack::Audio(track.clone()), TrackPublishOptions { source: TrackSource::Microphone, ..Default::default() })
            .await;
        if let Err(e) = published {
            tracing::warn!("rtc: publishing the microphone failed: {e}");
        } else {
            tracing::info!(ms = ms(), "rtc: microphone published");
        }
        *track_slot.lock().unwrap() = Some(track);
        // at most 30 ms waiting for LiveKit; more is dropped (rtc_audio counts it)
        let (mic_tx, mut mic_rx) = mpsc::channel::<Vec<i16>>(3);
        // stops with this task (an aborted task drops it)
        struct Abort(JoinHandle<()>);
        impl Drop for Abort {
            fn drop(&mut self) {
                self.0.abort();
            }
        }
        let _feed = Abort(self.rt.spawn(async move {
            while let Some(pcm) = mic_rx.recv().await {
                let frame = AudioFrame { data: Cow::Owned(pcm), sample_rate: RATE, num_channels: 1, samples_per_channel: FRAME as u32 };
                if source.capture_frame(&frame).await.is_err() {
                    break;
                }
            }
        }));
        let mut events = session.room().subscribe();
        for p in session.room().remote_participants().values() {
            for publication in p.track_publications().values() {
                if let Some(RemoteTrack::Audio(t)) = publication.track() {
                    self.rtc_play(&voices, t);
                }
            }
        }
        let opened = tokio::time::timeout(
            Duration::from_millis(AUDIO_OPEN_MS),
            tokio::task::spawn_blocking({
                let voices = voices.clone();
                move || CallAudio::start(voices, mic_tx)
            }),
        )
        .await;
        let _audio = match opened {
            Ok(Ok(Ok(a))) => {
                tracing::info!(ms = ms(), "rtc: sound on");
                Some(a)
            }
            Ok(Ok(Err(e))) => {
                tracing::warn!("rtc: no call sound: {e:#}");
                None
            }
            Ok(Err(e)) => {
                tracing::warn!("rtc: no call sound: {e}");
                None
            }
            Err(_) => {
                tracing::warn!("rtc: no call sound: PulseAudio did not answer in time");
                None
            }
        };
        while let Some(ev) = events.recv().await {
            match ev {
                RoomEvent::TrackSubscribed { track: RemoteTrack::Audio(t), .. } => self.rtc_play(&voices, t),
                RoomEvent::TrackUnsubscribed { track: RemoteTrack::Audio(t), .. } => voices.remove(&t.sid().to_string()),
                _ => {}
            }
        }
    }
}

/// Waits for a hang up (or the call's handle gone); a mute meanwhile is
/// dropped, there is nothing to mute yet.
async fn wait_hangup(ctl: &mut mpsc::UnboundedReceiver<Ctl>) {
    while let Some(c) = ctl.recv().await {
        if matches!(c, Ctl::Hangup) {
            return;
        }
    }
}

impl Core {
    /// Plays a remote audio track: its 10 ms frames go to the mix.
    fn rtc_play(&self, voices: &Voices, track: livekit::prelude::RemoteAudioTrack) {
        let sid = track.sid().to_string();
        let voices = voices.clone();
        tracing::info!("rtc: playing a remote voice");
        // on a thread of its own: on the core's two workers, busy with sync
        // and timelines, the frames came in clumps (choppy, 2026-12-04)
        let spawned = std::thread::Builder::new().name("rtc-voice".into()).spawn(move || {
            let Ok(rt) = tokio::runtime::Builder::new_current_thread().enable_all().build() else { return };
            rt.block_on(async {
                let mut stream = NativeAudioStream::new(track.rtc_track(), RATE as i32, 1);
                while let Some(frame) = stream.next().await {
                    voices.push(&sid, &frame.data);
                }
            });
            voices.remove(&sid);
        });
        if let Err(e) = spawned {
            tracing::warn!("rtc: no thread for a remote voice: {e}");
        }
    }
}

/// The other member of a direct chat (joined, else invited), whose name the
/// call page shows.
async fn rtc_peer(room: &Room) -> Option<OwnedUserId> {
    let own = room.own_user_id().to_owned();
    for which in [RoomMemberships::JOIN, RoomMemberships::INVITE] {
        if let Ok(members) = room.members(which).await {
            if let Some(m) = members.into_iter().find(|m| m.user_id() != own) {
                return Some(m.user_id().to_owned());
            }
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_ring_only_where_we_start_a_direct_call() {
        assert!(matches!(call_kind(false, true, CallIntent::Audio), CallKind::Direct { ring: Some(_) }));
        assert!(matches!(call_kind(true, true, CallIntent::Audio), CallKind::Direct { ring: None }));
        assert!(matches!(call_kind(true, false, CallIntent::Audio), CallKind::Group { .. }), "a group call never takes a DM's lifecycle");
        assert!(matches!(call_kind(false, false, CallIntent::Audio), CallKind::Group { .. }));
        let CallKind::Direct { ring: Some(r) } = call_kind(false, true, CallIntent::Audio) else { unreachable!() };
        assert_eq!(r.intent.as_deref(), Some("audio"), "a voice call says so");
    }

    #[test]
    fn a_direct_call_speaks_what_the_other_side_does() {
        let n = |s: &str| Some(s.to_owned());
        assert_eq!(pick(true, false, &[n("nheko")]), Pick::Running, "a running call is joined");
        assert_eq!(pick(false, true, &[n("nheko")]), Pick::Member, "a MatrixRTC caller before");
        assert_eq!(pick(false, false, &[n("nheko"), n("Element X iOS")]), Pick::ElementX);
        assert_eq!(pick(false, false, &[n("Element X Android"), None]), Pick::ElementX);
        assert_eq!(pick(false, false, &[n("app.element.io: Firefox on Linux"), None]), Pick::Other);
        assert_eq!(pick(false, false, &[None, None]), Pick::Unknown, "hidden names say nothing");
        assert_eq!(pick(false, false, &[]), Pick::Unknown);
        assert!(!Pick::Other.native() && Pick::Unknown.native() && Pick::ElementX.native());
    }

    #[test]
    fn end_reasons_read_in_snake_case() {
        assert_eq!(end_name(&CallEnd::Declined), "declined");
        assert_eq!(end_name(&CallEnd::OthersLeft), "others_left");
    }
}
