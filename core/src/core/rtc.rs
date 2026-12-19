// SPDX-License-Identifier: GPL-3.0-or-later
//! Native calls: MatrixRTC without the WebView (docs/CALLS.md "Native
//! calls"). Element's matrix-rust-rtc keeps who is in the call, the media
//! keys and the ring; core/rtc-backend is its Matrix side on this SDK; LiveKit's
//! client carries the media, encrypted per participant; rtc_audio.rs is the
//! sound. The UI sees one call at a time through "rtc" events.
//!
//! The call joins in the room-state format (`org.matrix.msc3401.call.member`),
//! the one Element X and Element Call use by default (2026-12); the newer
//! sticky format needs a later SDK than 0.20 (core/rtc-backend).

use super::*;
use std::borrow::Cow;

use futures_util::StreamExt;
use livekit::options::TrackPublishOptions;
use livekit::prelude::{LocalAudioTrack, LocalTrack, RemoteAudioTrack, RemoteTrack, RtcAudioSource, TrackSource};
use livekit::webrtc::audio_source::native::NativeAudioSource;
use livekit::webrtc::audio_source::AudioSourceOptions;
use livekit::webrtc::audio_stream::native::NativeAudioStream;
use livekit::webrtc::prelude::AudioFrame;
use livekit::RoomEvent;
use matrix_rtc_call::{CallEnd, CallIntent, CallJoinOptions, CallKind, CallStatus, JoinOptions, JoinTransport, RingConfig, RtcClient};
use matrix_rtc_call_sdk::{attach_livekit, CallEvent, ConnectionState, LiveKitAttachOptions, LiveKitAttachment, MediaAttachment};
use matrix_rtc_transport::{FrameEncryptionState, MediaStreamKind, ReceiveStats};
use matrix_rtc_core::compat::MembershipFormat;
use matrix_rtc_core::{MatrixBackend, RoomOptions};
use matrix_rtc_transport::connection::TransportConnection;
use matrix_sdk::deserialized_responses::RawAnySyncOrStrippedState;
use matrix_sdk::ruma::events::StateEventType;
use matrix_sdk::ruma::UserId;
use tokio::sync::mpsc;

use super::rtc_audio::{CallAudio, Voices, FRAME, RATE};
use rustrx_rtc_backend::SdkMatrixBackend;

/// How long a call the library ended is kept at most while its own leave
/// goes out, so that it goes out before the room closes (a leave after that
/// has lost the room's format and would go out as a sticky event; seen
/// 2026-12-04, a declined ring). It is waited for, not slept: a call placed
/// again meanwhile starts as soon as the leave is out (review B1).
const LIBRARY_LEAVE_MS: u64 = 3_000;
/// How long a hang up while joining waits for the membership to get out,
/// to leave it at once; past that the library's delayed leave ends it.
const JOIN_LEAVE_MS: u64 = 5_000;
/// The longest a request to the call server's token service may take.
const LIVEKIT_HTTP_TIMEOUT_S: u64 = 15;
/// How long a hang up waits for the call to be over before it lets go.
const HANGUP_WAIT_MS: u64 = 10_000;
/// How long PulseAudio may take to open the call's streams.
const AUDIO_OPEN_MS: u64 = 5_000;
/// How long "Direct call" may take to pick (rtc_pick); all it reads is on the
/// phone, so this only guards against a lookup that hangs.
const PICK_MS: u64 = 2_000;
/// How long closing the call's SFU connection may take at its end.
const CLOSE_MS: u64 = 3_000;
/// How long the other side's voice may arrive without a word on its frames'
/// encryption before the call counts as connected anyway (an unencrypted
/// room says none).
const HEARD_GRACE_MS: u64 = 5_000;
/// How often a running call logs what arrives from the other side.
const STATS_MS: u64 = 5_000;

/// What the other side's media has done so far: the call is connected for
/// the UI only once it is heard, their voice reaching us and decrypting (the
/// handshake), not when their membership appears; until then it says
/// "connecting" (2026-12-05: two seconds of "connected" in silence, as her
/// key and stream were still on their way).
#[derive(Default)]
struct Heard {
    /// members whose voice (microphone stream) reached us
    audio: Vec<String>,
    /// members whose frames decrypt
    decrypts: Vec<String>,
    /// when the first voice reached us
    since: Option<std::time::Instant>,
}

impl Heard {
    /// The engine's event; `own` are our own member ids, whose frames are
    /// ours and never count.
    fn event(&mut self, own: &[String], ev: &CallEvent) {
        match ev {
            CallEvent::StreamStarted { member_id, kind: MediaStreamKind::Microphone } if !own.contains(member_id) => {
                if !self.audio.contains(member_id) {
                    self.audio.push(member_id.clone());
                }
                self.since.get_or_insert_with(std::time::Instant::now);
            }
            CallEvent::StreamStopped { member_id, kind: MediaStreamKind::Microphone } => self.audio.retain(|m| m != member_id),
            CallEvent::FrameEncryptionState { member_id, state, .. } if !own.contains(member_id) => {
                self.decrypts.retain(|m| m != member_id);
                if *state == FrameEncryptionState::Ok {
                    self.decrypts.push(member_id.clone());
                }
            }
            CallEvent::ParticipantLeft { member_id, .. } => {
                self.audio.retain(|m| m != member_id);
                self.decrypts.retain(|m| m != member_id);
            }
            _ => {}
        }
    }
    /// Someone's voice reached us and decrypts, or has for HEARD_GRACE_MS
    /// with no word on its encryption.
    fn done(&self) -> bool {
        self.audio.iter().any(|m| self.decrypts.contains(m))
            || self.since.is_some_and(|t| t.elapsed() >= Duration::from_millis(HEARD_GRACE_MS))
    }
    /// The member whose voice the stats follow.
    fn peer(&self) -> Option<&String> {
        self.audio.first()
    }
}

/// The UI's state: the library's, but "connected" only once heard.
fn ui_state(library: &'static str, heard: bool) -> &'static str {
    if library == "connected" && !heard {
        "connecting"
    } else {
        library
    }
}

/// One status line for the log: what arrived from the other side since the
/// last one (numbers only).
fn stats_line(now: &ReceiveStats, before: &ReceiveStats) -> String {
    let samples = now.total_samples_received.saturating_sub(before.total_samples_received);
    let concealed = now.concealed_samples.saturating_sub(before.concealed_samples);
    format!(
        "packets={} lost={} kb={} jitter_ms={} played_ms={} concealed_ms={} gaps={}",
        now.packets_received.saturating_sub(before.packets_received),
        now.packets_lost - before.packets_lost,
        now.bytes_received.saturating_sub(before.bytes_received) / 1024,
        (now.jitter * 1000.0).round() as i64,
        samples / (RATE as u64 / 1000),
        concealed / (RATE as u64 / 1000),
        now.concealment_events.saturating_sub(before.concealment_events),
    )
}

enum Ctl {
    Hangup,
    Mute(bool),
    Hold(bool),
}

pub(crate) struct NativeCall {
    room_id: String,
    ctl: mpsc::UnboundedSender<Ctl>,
    task: JoinHandle<()>,
    /// set at the hang up: the UI has its "ended" then, and hears nothing
    /// more of this call while it leaves
    quiet: Arc<std::sync::atomic::AtomicBool>,
    /// "ended" (or "failed") was said for this call: claimed by whichever
    /// side says it, the call's own end or a hang up, so the UI hears it
    /// once (review B1: a call placed again while the library's leave went
    /// out ended the old one a second time, and the page went from
    /// "Calling…" to idle and back)
    said_ended: Arc<std::sync::atomic::AtomicBool>,
}

/// Claims the call's one "ended": true for the first caller only.
fn claim_end(said_ended: &std::sync::atomic::AtomicBool) -> bool {
    !said_ended.swap(true, std::sync::atomic::Ordering::AcqRel)
}

/// The one native call there is, with its serial number: a call's own task
/// frees the slot at its end only while the slot still holds that call, so
/// a call that ended by itself never clears a newer one, and a later hang
/// up finds nothing to end (review 2: the task looked at its own
/// `is_finished()`, which is false from inside it, and the next hang up
/// sent a stray "ended" for the old room).
pub(crate) struct CallSlot<C> {
    serial: u64,
    call: Option<(u64, C)>,
}

impl<C> Default for CallSlot<C> {
    fn default() -> Self {
        Self { serial: 0, call: None }
    }
}

impl<C> CallSlot<C> {
    /// Stores the call `make` builds for the next serial, in the same step
    /// as taking the one it replaces, which the caller ends: two calls
    /// started at once cannot both find the slot empty and lose one.
    fn put(&mut self, make: impl FnOnce(u64) -> C) -> Option<C> {
        self.serial += 1;
        let serial = self.serial;
        self.call.replace((serial, make(serial))).map(|(_, c)| c)
    }
    /// Takes the call there is, to end it.
    fn take(&mut self) -> Option<C> {
        self.call.take().map(|(_, c)| c)
    }
    /// The call `serial` is over: the slot is free, if it still holds it.
    fn release(&mut self, serial: u64) -> bool {
        if self.call.as_ref().is_some_and(|(s, _)| *s == serial) {
            self.call = None;
            return true;
        }
        false
    }
    fn get(&self) -> Option<&C> {
        self.call.as_ref().map(|(_, c)| c)
    }
    /// A call is there (ringing, connecting or running).
    pub(crate) fn occupied(&self) -> bool {
        self.call.is_some()
    }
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

/// How far back a classic call of the other member's makes "Direct call"
/// classic (review 1).
const CLASSIC_HISTORY_DAYS: u64 = 30;

/// What a direct chat's call speaks, and why: "Direct call" picks it
/// (docs/CALLS.md "Which call"), so there is no button per protocol.
/// MatrixRTC unless the other member only ever spoke classic here lately
/// (the maintainer's rule, 2026-12-05).
#[derive(Debug, PartialEq)]
enum Pick {
    /// a MatrixRTC call runs in the room (not counting our own stale
    /// membership): joined, not rung
    Running,
    /// the other member has been in a MatrixRTC call here, at any time
    /// (their membership stays in the room's state, emptied once they
    /// left): they speak it
    Member,
    /// no MatrixRTC membership of theirs, and they placed or answered a
    /// classic call here in the last CLASSIC_HISTORY_DAYS
    Classic,
    /// anything else, a federated peer with hidden device names and no
    /// history too: MatrixRTC
    Default,
}

impl Pick {
    fn native(&self) -> bool {
        !matches!(self, Pick::Classic)
    }
    fn as_str(&self) -> &'static str {
        match self {
            Pick::Running => "running",
            Pick::Member => "member",
            Pick::Classic => "classic",
            Pick::Default => "default",
        }
    }
}

/// The pick, in this order.
fn pick(running: bool, member: bool, classic_lately: bool) -> Pick {
    if running {
        Pick::Running
    } else if member {
        Pick::Member
    } else if classic_lately {
        Pick::Classic
    } else {
        Pick::Default
    }
}

/// Whether a MatrixRTC call runs, from the room's call participants: our
/// own membership left behind (a crash, a dropped leave) is no call to join.
fn running_call(participants: &[OwnedUserId], own: &UserId) -> bool {
    participants.iter().any(|u| u != own)
}

/// One event of the room's history, newest first, for the pick: Some(true)
/// a classic call `peer` placed or answered since `since_ms` (found),
/// Some(false) an event older than that (no need to look further), None
/// look on. A redacted call event still says a call was there.
fn classic_call_by(v: &Value, peer: &str, since_ms: u64) -> Option<bool> {
    let ts = v.get("origin_server_ts").and_then(Value::as_u64).unwrap_or(u64::MAX);
    if ts < since_ms {
        return Some(false);
    }
    let call = matches!(v.get("type").and_then(Value::as_str), Some("m.call.invite" | "m.call.answer"));
    (call && v.get("sender").and_then(Value::as_str) == Some(peer)).then_some(true)
}

impl Core {
    /// Which call "Direct call" places in this direct chat: answered by
    /// "rtc_pick" with `native` (a native call; `join` when one runs) or not
    /// (a classic call), and `why`.
    pub(crate) async fn rtc_pick(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        // never longer than a moment: a tap on "Direct call" always calls
        let p = match tokio::time::timeout(Duration::from_millis(PICK_MS), Self::rtc_pick_in(&room)).await {
            Ok(p) => p,
            Err(_) => {
                tracing::warn!("rtc: picking took too long; MatrixRTC");
                Pick::Default
            }
        };
        self.emit(json!({"ev": "rtc_pick", "room_id": room_id, "native": p.native(), "join": p == Pick::Running, "why": p.as_str()}));
        Ok(())
    }

    async fn rtc_pick_in(room: &Room) -> Pick {
        let own = room.own_user_id().to_owned();
        // our own membership left behind (a crash, a dropped leave) is no
        // call to join
        let running = running_call(&room.active_room_call_participants(), &own);
        let peer = rtc_peer(room).await;
        let mut member = false;
        let mut classic = false;
        if let Some(peer) = &peer {
            for kind in super::call::CALL_MEMBER_TYPES {
                let Ok(events) = room.get_state_events(StateEventType::from(kind)).await else { continue };
                member |= events.iter().any(|ev| match ev {
                    RawAnySyncOrStrippedState::Sync(raw) => raw_value(raw).get("sender").and_then(Value::as_str) == Some(peer.as_str()),
                    _ => false,
                });
            }
            // only the history the phone holds (the event cache in memory),
            // never paged from the server to decide
            if !member {
                let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis() as u64).unwrap_or(0);
                let since = now.saturating_sub(CLASSIC_HISTORY_DAYS * 24 * 3600 * 1000);
                if let Some(cache) = room.client().event_cache() {
                    if let Ok((room_cache, _)) = cache.room(room.room_id()).await {
                        classic = room_cache
                            .rfind_map_event_in_memory_by(|ev| classic_call_by(&raw_value(ev.raw()), peer.as_str(), since))
                            .await
                            .ok()
                            .flatten()
                            .unwrap_or(false);
                    }
                }
            }
        }
        let p = pick(running, member, classic);
        tracing::info!(why = p.as_str(), "rtc: direct call picked");
        p
    }

    pub(crate) async fn rtc_call(&'static self, room_id: &str, answer: bool) -> Result<()> {
        // every early failure ends the page's call too (review 4): it says
        // "Calling…" from the tap on
        let room = match self.room(room_id).await {
            Ok(room) => room,
            Err(e) => {
                self.emit(json!({"ev": "rtc", "room_id": room_id, "state": "ended", "reason": "failed"}));
                return Err(e);
            }
        };
        let (ctl, rx) = mpsc::unbounded_channel();
        let quiet = Arc::new(std::sync::atomic::AtomicBool::new(false));
        let said_ended = Arc::new(std::sync::atomic::AtomicBool::new(false));
        // the new call takes the slot and the old one out of it in one step;
        // it joins once the old one has ended (its leave first)
        let (go, ready) = tokio::sync::oneshot::channel();
        let old = {
            let mut slot = self.rtc.lock().await;
            let room_id = room_id.to_owned();
            slot.put(|serial| {
                let task = self.rt.spawn(self.rtc_run(serial, room, answer, rx, quiet.clone(), said_ended.clone(), ready));
                NativeCall { room_id, ctl, task, quiet, said_ended }
            })
        };
        if let Some(old) = old {
            self.rtc_end(old).await;
        }
        let _ = go.send(());
        Ok(())
    }

    /// Ends the native call, if any: the UI hears "ended" at once, the leave
    /// goes on behind it, waited for a while.
    pub(crate) async fn rtc_hangup(&self) {
        let call = self.rtc.lock().await.take();
        if let Some(call) = call {
            self.rtc_end(call).await;
        }
    }

    /// Ends a call taken from the slot. One whose task is over has said
    /// "ended" itself (review 2: never a second, stray one); so has one that
    /// ended by itself and is still waiting for its leave to go out (review
    /// B1), which is waited for all the same: its leave goes out before a
    /// new call's join.
    async fn rtc_end(&self, call: NativeCall) {
        if call.task.is_finished() {
            return;
        }
        call.quiet.store(true, std::sync::atomic::Ordering::Release);
        let _ = call.ctl.send(Ctl::Hangup);
        if claim_end(&call.said_ended) {
            tracing::info!("rtc: hang up");
            self.emit(json!({"ev": "rtc", "room_id": call.room_id, "state": "ended", "reason": "hangup"}));
        }
        let mut task = call.task;
        if tokio::time::timeout(Duration::from_millis(HANGUP_WAIT_MS), &mut task).await.is_err() {
            tracing::warn!("rtc: the call did not end in time; stopped");
            task.abort();
        }
    }

    pub(crate) async fn rtc_mute(&self, on: bool) -> Result<()> {
        let st = self.rtc.lock().await;
        let call = st.get().context("no native call")?;
        call.ctl.send(Ctl::Mute(on)).ok().context("the native call is over")
    }

    /// Hold, MatrixRTC's way, which has no hold of its own: both
    /// directions muted here (our microphone and the others' voices); the
    /// others see our microphone muted. Taken back, the microphone is as
    /// the mute button has it.
    pub(crate) async fn rtc_hold(&self, on: bool) -> Result<()> {
        let st = self.rtc.lock().await;
        let call = st.get().context("no native call")?;
        call.ctl.send(Ctl::Hold(on)).ok().context("the native call is over")
    }

    async fn rtc_run(
        &'static self,
        serial: u64,
        room: Room,
        answer: bool,
        ctl: mpsc::UnboundedReceiver<Ctl>,
        quiet: Arc<std::sync::atomic::AtomicBool>,
        said_ended: Arc<std::sync::atomic::AtomicBool>,
        ready: tokio::sync::oneshot::Receiver<()>,
    ) {
        let room_id = room.room_id().to_string();
        // the call it replaced is over (or its starter gone)
        let _ = ready.await;
        if let Err(e) = self.rtc_drive(&room, answer, ctl, &quiet, &said_ended).await {
            tracing::warn!("rtc: call failed: {e:#}");
            if claim_end(&said_ended) {
                self.emit(json!({"ev": "rtc", "room_id": room_id, "state": "ended", "reason": "failed"}));
            }
        }
        // the slot is free again, unless a newer call holds it
        self.rtc.lock().await.release(serial);
    }

    async fn rtc_drive(
        &'static self,
        room: &Room,
        answer: bool,
        mut ctl: mpsc::UnboundedReceiver<Ctl>,
        quiet: &std::sync::atomic::AtomicBool,
        said_ended: &std::sync::atomic::AtomicBool,
    ) -> Result<()> {
        let t0 = std::time::Instant::now();
        let ms = || t0.elapsed().as_millis() as u64;
        let room_id = room.room_id().to_string();
        let client = room.client();
        let direct = crate::serialize::direct_call_room(room).await;
        let peer = rtc_peer(room).await;
        let peer_name = match &peer {
            Some(u) => member_name(room, u).await,
            None => room_name(room),
        };
        let peer = peer.map(|u| u.to_string()).unwrap_or_default();
        let muted = Arc::new(std::sync::atomic::AtomicBool::new(false));
        let held = Arc::new(std::sync::atomic::AtomicBool::new(false));
        // the "ended" goes out by its claim alone (claim_end), every other
        // state only while the call is not hung up
        let say = |state: &str, extra: Value| {
            let mut ev = json!({
                "ev": "rtc", "room_id": room_id, "state": state, "peer": peer, "peer_name": peer_name,
                "direct": direct, "muted": muted.load(std::sync::atomic::Ordering::Relaxed),
                "held": held.load(std::sync::atomic::Ordering::Relaxed),
            });
            if let (Some(o), Some(e)) = (ev.as_object_mut(), extra.as_object()) {
                o.extend(e.clone());
            }
            self.emit(ev);
        };
        let emit = |state: &str, extra: Value| {
            if !quiet.load(std::sync::atomic::Ordering::Acquire) {
                say(state, extra);
            }
        };
        emit(if direct && !answer { "calling" } else { "connecting" }, json!({}));
        tracing::info!(direct, answer, "rtc: joining");

        // joining: the membership, then the SFU's token and connection. A
        // hang up meanwhile leaves as soon as the membership is out, so the
        // other side stops ringing at once (review 4; before, it rang until
        // the library's delayed leave); one that never gets out ends by
        // that delayed leave
        let backend = Arc::new(SdkMatrixBackend::new(client));
        // the call server's OpenID token goes to a URL taken from other
        // people's membership events: HTTPS only, and never longer than 15 s
        // (review 9; docs/CALLS.md). Made before anything is sent, so a
        // failure here leaves nothing to leave
        let http = livekit_http()?;
        let enter = async {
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
            let call = rtc_room
                .join_call(CallJoinOptions { join, kind: call_kind(answer, direct, intent), reactions: None, intent: Some(intent) })
                .await
                .map_err(|e| anyhow::anyhow!("join: {e}"))?;
            tracing::info!(ms = ms(), "rtc: membership sent");
            anyhow::Ok((rtc, rtc_room, call))
        };
        tokio::pin!(enter);
        let (_rtc, _rtc_room, call) = tokio::select! {
            entered = &mut enter => entered?,
            _ = wait_hangup(&mut ctl, &muted, &held) => {
                tracing::info!(ms = ms(), "rtc: hung up while joining");
                if let Ok(Ok((_rtc, _rtc_room, call))) = tokio::time::timeout(Duration::from_millis(JOIN_LEAVE_MS), enter).await {
                    leave_now(&call).await;
                }
                return Ok(());
            }
        };
        let options = LiveKitAttachOptions {
            http: Some(http),
            auto_subscribe: true,
            stability: Default::default(),
            own_reconnect_budget: None,
            sfu_fallback: false,
            allow_livekit_get_token: false,
        };
        let backend_dyn: Arc<dyn MatrixBackend> = backend.clone();
        let attached = tokio::select! {
            a = attach_livekit(&call, backend_dyn, options) => Some(a),
            _ = wait_hangup(&mut ctl, &muted, &held) => None,
        };
        let (connection, mut attachment) = match attached {
            None => {
                tracing::info!(ms = ms(), "rtc: hung up while joining");
                leave_now(&call).await;
                return Ok(());
            }
            // the attachment lives as long as the call: its engine runs the
            // connections (dropped, nothing connects to the SFU) and its key
            // bridge installs the media keys
            Some(Ok(mut a @ LiveKitAttachment { media: MediaAttachment { own_connection: Some(_), .. }, .. })) => {
                let c = a.media.own_connection.take().expect("matched above");
                (c, a)
            }
            Some(other) => {
                let why = match other {
                    Err(e) => format!("attach: {e}"),
                    Ok(_) => "the call publishes on no LiveKit focus".to_owned(),
                };
                leave_now(&call).await;
                return Err(anyhow::anyhow!(why));
            }
        };
        tracing::info!(ms = ms(), "rtc: media attached");

        // the media on its own task: the SFU connection, our microphone, the
        // others' voices, the sound. The status below goes to the UI from now
        // on, whatever the media does
        let voices = Voices::default();
        let track: Arc<std::sync::Mutex<Option<LocalAudioTrack>>> = Default::default();
        // ours to close at the end: the library closes only the connections it
        // pooled, and a dropped one stays up and reconnects (seen 8 minutes
        // after a call, 2026-12-05)
        let own_connection = connection.clone();
        voices.set_held(held.load(std::sync::atomic::Ordering::Acquire));
        let media = self.rt.spawn(self.rtc_media(connection, voices.clone(), track.clone(), muted.clone(), held.clone(), t0));

        let mut status = call.subscribe_status();
        // the engine's events from the start (the attachment's receiver holds
        // those from before), its interruptions, and a clock for the stats
        let engine_events = attachment.media.engine.subscribe_events();
        let mut events = std::mem::replace(&mut attachment.media.events, engine_events);
        let mut interruptions = attachment.media.engine.subscribe_interruptions();
        let mut stats_clock = tokio::time::interval(Duration::from_millis(STATS_MS));
        let mut stats_before: Option<ReceiveStats> = None;
        let mut heard = Heard::default();
        let mut last = String::new();
        let mut last_reconnecting = false;
        let mut logged = "";
        let mut hung_up = false;
        let mut last_interruptions = String::new();
        loop {
            let now = call.status();
            let library = state_name(&now);
            if library != logged {
                logged = library;
                // its name only: the status carries the callee's id (review 12)
                tracing::info!(ms = ms(), status = library, "rtc: library status");
            }
            if matches!(now, CallStatus::Ended { .. }) {
                break;
            }
            let i = interruptions.borrow().clone();
            // what the call libraries no longer log at info (review 12): our
            // server, our membership, the media connections, in numbers only
            let line = interruption_line(&i);
            if line != last_interruptions {
                tracing::info!(ms = ms(), "rtc: {line}");
                last_interruptions = line;
            }
            let reconnecting = i.own_media == ConnectionState::Reconnecting || !i.members_reconnecting.is_empty();
            let name = ui_state(library, heard.done());
            if name != last || reconnecting != last_reconnecting {
                if name != last && name == "connected" {
                    tracing::info!(ms = ms(), "rtc: heard, the call starts");
                }
                if reconnecting != last_reconnecting {
                    tracing::info!(ms = ms(), reconnecting, "rtc: media connection");
                }
                let since_ms = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis() as u64).unwrap_or(0);
                let extra = if name == "connected" && last != "connected" { json!({"since_ms": since_ms}) } else { json!({}) };
                last = name.to_owned();
                last_reconnecting = reconnecting;
                let mut extra = extra;
                extra["reconnecting"] = json!(reconnecting);
                emit(name, extra);
            }
            // heard by the grace alone: looked at again once it has passed
            let grace = match heard.since {
                Some(t) if !heard.done() => Duration::from_millis(HEARD_GRACE_MS).saturating_sub(t.elapsed()),
                _ => Duration::from_secs(3600),
            };
            tokio::select! {
                ev = events.recv() => match ev {
                    Ok(ev) => {
                        match &ev {
                            CallEvent::ParticipantJoined { participant_count, .. } => tracing::info!(ms = ms(), participants = participant_count, "rtc: a member joined"),
                            CallEvent::ParticipantLeft { participant_count, .. } => tracing::info!(ms = ms(), participants = participant_count, "rtc: a member left"),
                            _ => {}
                        }
                        let own: Vec<String> = attachment.media.engine.participants().into_iter().filter(|p| p.is_local).map(|p| p.member_id).collect();
                        heard.event(&own, &ev);
                    }
                    Err(tokio::sync::broadcast::error::RecvError::Lagged(_)) => {}
                    Err(tokio::sync::broadcast::error::RecvError::Closed) => events = attachment.media.engine.subscribe_events(),
                },
                _ = interruptions.changed() => {}
                _ = tokio::time::sleep(grace) => {}
                _ = stats_clock.tick() => {
                    if let Some(peer) = heard.peer().cloned() {
                        if let Some(now) = attachment.media.engine.receive_stats(&peer, MediaStreamKind::Microphone).await {
                            let before = stats_before.take().unwrap_or_default();
                            tracing::info!("rtc: {} s in: {}", STATS_MS / 1000, stats_line(&now, &before));
                            stats_before = Some(now);
                        }
                    }
                }
                c = ctl.recv() => match c {
                    Some(Ctl::Mute(on)) => {
                        // the flag first: a microphone published meanwhile
                        // reads it (rtc_media)
                        muted.store(on, std::sync::atomic::Ordering::Release);
                        let silent = on || held.load(std::sync::atomic::Ordering::Acquire);
                        if let Some(t) = track.lock().unwrap().as_ref() {
                            if silent { t.mute() } else { t.unmute() }
                        }
                        emit(&last, json!({"reconnecting": last_reconnecting}));
                    }
                    Some(Ctl::Hold(on)) => {
                        held.store(on, std::sync::atomic::Ordering::Release);
                        voices.set_held(on);
                        let silent = on || muted.load(std::sync::atomic::Ordering::Acquire);
                        if let Some(t) = track.lock().unwrap().as_ref() {
                            if silent { t.mute() } else { t.unmute() }
                        }
                        tracing::info!(ms = ms(), on, "rtc: hold");
                        emit(&last, json!({"reconnecting": last_reconnecting}));
                    }
                    Some(Ctl::Hangup) | None => { hung_up = true; break }
                },
                _ = status.changed() => {}
            }
        }

        // the sound and the SFU first, so the end is heard at once: the engine
        // stops first, as its pool reopens our connection when that closes
        // under it (it did, and the next call's join pushed the stray one off
        // as a duplicate identity, 2026-12-05)
        media.abort();
        if tokio::time::timeout(Duration::from_millis(CLOSE_MS), attachment.media.engine.shutdown()).await.is_err() {
            tracing::warn!("rtc: the call engine did not stop in time");
        }
        match tokio::time::timeout(Duration::from_millis(CLOSE_MS), TransportConnection::close(&own_connection)).await {
            Ok(Ok(())) => tracing::info!(ms = ms(), "rtc: SFU connection closed"),
            Ok(Err(e)) => tracing::warn!("rtc: closing the SFU connection: {e}"),
            Err(_) => tracing::warn!("rtc: the SFU connection did not close in time"),
        }
        let reason = match call.status() {
            CallStatus::Ended { reason } => end_name(&reason),
            _ => "hangup".to_owned(),
        };
        // the page hears the end at once; the leave goes on behind it
        // (2026-12-05: the other side's hang up showed 3 s late); a hang up
        // has said it already
        if claim_end(said_ended) {
            say("ended", json!({"reason": reason}));
        }
        if hung_up && !matches!(call.status(), CallStatus::Ended { .. }) {
            // by reference: a second holder of the call skipped the leave
            // when it had to be taken out of an Arc first
            leave_now(&call).await;
        } else {
            // the library leaves by itself; the call stays until that is out
            // (dropped, it aborts the leave), at most LIBRARY_LEAVE_MS. The
            // library ends the session (subscribe_ended) and then sends the
            // leave while it holds the call's state; asking for that state
            // waits behind the send. Before, a fixed 3 s sleep: a call
            // placed again after a decline started 3 s late (review B1)
            let left = async {
                let _ = call.subscribe_ended().wait_for(Option::is_some).await;
                let _ = call.subscribe_memberships().await;
            };
            if tokio::time::timeout(Duration::from_millis(LIBRARY_LEAVE_MS), left).await.is_err() {
                tracing::info!(ms = ms(), "rtc: the library's leave took long; let go");
            }
            drop(call);
        }
        tracing::info!(ms = ms(), reason, "rtc: ended");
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
        muted: Arc<std::sync::atomic::AtomicBool>,
        held: Arc<std::sync::atomic::AtomicBool>,
        t0: std::time::Instant,
    ) {
        let ms = || t0.elapsed().as_millis() as u64;
        let session = connection.wait_connected().await;
        tracing::info!(ms = ms(), "rtc: SFU connected");
        // the call's own sound (rtc_audio.rs): PulseAudio's streams and
        // WebRTC's echo canceller in our hands. WebRTC's own Linux audio
        // device served before: its X11 typing detection aborted the process
        // without libX11, which a stand-in libX11 next to librustrx.so had to
        // answer (docs/CALLS.md); once both ran on the low-latency output a
        // call heard the same, measured 55 against 45-70 ms (2026-12-05)
        // no queue in LiveKit's source (0): our 10 ms frames go straight to
        // WebRTC, as they come; a queue there only added delay (1 s at most)
        let source = NativeAudioSource::new(AudioSourceOptions::default(), RATE, 1, 0);
        let track = LocalAudioTrack::create_audio_track("microphone", RtcAudioSource::Native(source.clone()));
        // a mute tapped before the microphone was in the call (while it rang
        // or joined) holds before it is published, so no frame goes out
        // live (review 3; 2026-12-05: the page said muted, the microphone
        // was live): the slot first, then the flag, as the mute's side does
        // the other way round
        *track_slot.lock().unwrap() = Some(track.clone());
        let muted_now = muted.load(std::sync::atomic::Ordering::Acquire) || held.load(std::sync::atomic::Ordering::Acquire);
        if muted_now {
            track.mute();
        }
        let published = session
            .room()
            .local_participant()
            .publish_track(LocalTrack::Audio(track.clone()), TrackPublishOptions { source: TrackSource::Microphone, ..Default::default() })
            .await;
        if let Err(e) = published {
            tracing::warn!("rtc: publishing the microphone failed: {e}");
        } else {
            tracing::info!(ms = ms(), muted = muted_now, "rtc: microphone published");
        }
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
        // dropped with this task: the voices' thread ends with it
        let play = voice_thread(voices.clone());
        for p in session.room().remote_participants().values() {
            for publication in p.track_publications().values() {
                if let Some(RemoteTrack::Audio(t)) = publication.track() {
                    play_voice(&play, t);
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
        // closed off the core's workers when this task ends (review B6)
        let _audio = DropOffThread(match opened {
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
        });
        while let Some(ev) = events.recv().await {
            match ev {
                RoomEvent::TrackSubscribed { track: RemoteTrack::Audio(t), .. } => play_voice(&play, t),
                RoomEvent::TrackUnsubscribed { track: RemoteTrack::Audio(t), .. } => voices.remove(&t.sid().to_string()),
                _ => {}
            }
        }
    }
}

/// Drops what it holds on a thread of its own. The call's sound
/// (CallAudio) joins its audio thread when dropped, the 20 ms poll and
/// PulseAudio's disconnect; the media task that holds it is aborted on one
/// of the core's two workers, which must not wait for that (review B6).
struct DropOffThread<T: Send + 'static>(Option<T>);

impl<T: Send + 'static> Drop for DropOffThread<T> {
    fn drop(&mut self) {
        if let Some(held) = self.0.take() {
            // if no thread can be made, the closure and `held` drop here
            let _ = std::thread::Builder::new().name("rtc-audio-close".to_owned()).spawn(move || drop(held));
        }
    }
}

/// Waits for a hang up (or the call's handle gone); a mute or a hold
/// meanwhile is kept in `muted` and `held`.
async fn wait_hangup(ctl: &mut mpsc::UnboundedReceiver<Ctl>, muted: &std::sync::atomic::AtomicBool, held: &std::sync::atomic::AtomicBool) {
    while let Some(c) = ctl.recv().await {
        match c {
            Ctl::Hangup => return,
            // kept for the microphone, which is published muted then (review 3)
            Ctl::Mute(on) => muted.store(on, std::sync::atomic::Ordering::Release),
            Ctl::Hold(on) => held.store(on, std::sync::atomic::Ordering::Release),
        }
    }
}

/// The HTTP client for the call server's token (LiveKit's JWT service): the
/// focus URL comes from other people's membership events, so it may only be
/// HTTPS, and a request never waits longer than LIVEKIT_HTTP_TIMEOUT.
fn livekit_http() -> Result<reqwest::Client> {
    reqwest::Client::builder()
        .https_only(true)
        .timeout(Duration::from_secs(LIVEKIT_HTTP_TIMEOUT_S))
        .build()
        .context("the call server's HTTP client")
}

/// Leaves a call now, so the other side stops ringing at once.
async fn leave_now<B: MatrixBackend + 'static>(call: &matrix_rtc_call::RtcCall<B>) {
    match call.leave(Default::default()).await {
        Ok(()) => tracing::info!("rtc: left"),
        Err(e) => tracing::warn!("rtc: leave failed: {e}"),
    }
}

/// The call's interruptions as one log line, without ids: whether our
/// server answers, whether our membership lapsed (its dead man's switch
/// fired: 2026-12-06, a dropout while it rang), our media connection, and
/// how many members are reconnecting, unreachable, undecryptable or not
/// mapped to a membership.
fn interruption_line(i: &matrix_rtc_call_sdk::Interruptions) -> String {
    let server = match i.signalling {
        matrix_rtc_core::SignallingHealth::Reachable => "reachable",
        _ => "unreachable",
    };
    format!(
        "server {server}, membership {}, own media {:?}, members reconnecting {} unreachable {} undecryptable {} unmapped {}",
        if i.own_membership_lapsed { "lapsed" } else { "held" },
        i.own_media,
        i.members_reconnecting.len(),
        i.members_unreachable.len(),
        i.unable_to_decrypt.len(),
        i.unmappable.len(),
    )
}

/// The other side's voices, decoded into the mix on one thread of the
/// call's: on the core's two workers, busy with sync and timelines, the
/// frames came in clumps (choppy, 2026-12-04). One runtime there, a task per
/// voice; it all ends when the returned sender is dropped (the call's media
/// task ends), or None without a thread.
fn voice_thread(voices: Voices) -> Option<mpsc::UnboundedSender<RemoteAudioTrack>> {
    let (tx, mut rx) = mpsc::unbounded_channel::<RemoteAudioTrack>();
    let spawned = std::thread::Builder::new().name("rtc-voices".into()).spawn(move || {
        let Ok(rt) = tokio::runtime::Builder::new_current_thread().enable_all().build() else { return };
        rt.block_on(async move {
            // dropped at the end: the voices still playing are aborted
            let mut playing = tokio::task::JoinSet::new();
            while let Some(track) = rx.recv().await {
                let voices = voices.clone();
                playing.spawn(async move {
                    let sid = track.sid().to_string();
                    let mut stream = NativeAudioStream::new(track.rtc_track(), RATE as i32, 1);
                    while let Some(frame) = stream.next().await {
                        voices.push(&sid, &frame.data);
                    }
                    voices.remove(&sid);
                });
                // the ones that ended, so the set holds only what plays
                while playing.try_join_next().is_some() {}
            }
        });
    });
    match spawned {
        Ok(_) => Some(tx),
        Err(e) => {
            tracing::warn!("rtc: no thread for the voices: {e}");
            None
        }
    }
}

/// Plays a remote audio track: its 10 ms frames go to the mix.
fn play_voice(play: &Option<mpsc::UnboundedSender<RemoteAudioTrack>>, track: RemoteAudioTrack) {
    tracing::info!("rtc: playing a remote voice");
    if let Some(tx) = play {
        let _ = tx.send(track);
    }
}

/// The other member of a direct chat, whose name the call page shows: the
/// chat's direct target, else a joined (then invited) member. Only what the
/// phone has: `members()` asks the server for a member list not loaded yet,
/// and on a bad connection "Direct call" waited on it with nothing shown
/// (a hotspot, 2026-12-05).
async fn rtc_peer(room: &Room) -> Option<OwnedUserId> {
    let own = room.own_user_id().to_owned();
    if let Some(u) = room.direct_targets().iter().find_map(|t| t.as_user_id().filter(|u| *u != own).map(ToOwned::to_owned)) {
        return Some(u);
    }
    for which in [RoomMemberships::JOIN, RoomMemberships::INVITE] {
        if let Ok(members) = room.members_no_sync(which).await {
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
    use matrix_rtc_call_sdk::FrameEncryptionDiagnostic;

    /// A call that ended by itself frees its slot, so a later hang up finds
    /// nothing and says nothing. Planted-bug: release ignores the serial
    /// (then the next test fails); planted-bug: the task never releases (a
    /// stray "ended" for the old room).
    #[test]
    fn a_call_that_ended_by_itself_leaves_nothing_to_hang_up() {
        let mut slot = CallSlot::default();
        assert!(slot.put(|_| "first").is_none());
        assert!(slot.release(1));
        assert!(slot.take().is_none(), "a hang up now ends nothing");
    }

    /// An old call's task ending late never frees a newer call's slot.
    /// Planted-bug: release by room instead of serial (the same room
    /// called again).
    #[test]
    fn an_old_call_never_frees_a_newer_ones_slot() {
        let mut slot = CallSlot::default();
        slot.put(|_| "old");
        let replaced = slot.put(|_| "new");
        assert_eq!(replaced, Some("old"), "the starter ends the one it replaced");
        assert!(!slot.release(1), "the old task's end is not the new call's");
        assert_eq!(slot.get(), Some(&"new"));
        assert!(slot.release(2));
    }

    /// A call that ended by itself has said "ended" and waits for the
    /// library's leave; a hang up meanwhile (a call placed again, "Call
    /// again" after a decline) says nothing more, but still waits for the
    /// leave to go out. One that has not said it is ended once, by the hang
    /// up. Planted-bug: rtc_end not claiming the end (review B1, the stray
    /// "ended"); planted-bug: rtc_end returning before the call's task.
    #[test]
    fn a_hang_up_after_the_calls_own_end_says_nothing_more() {
        type Sink = std::sync::Mutex<Vec<String>>;
        extern "C" fn collect(ctx: *mut std::ffi::c_void, json: *const std::ffi::c_char) {
            let sink = unsafe { &*(ctx as *const Sink) };
            if let Ok(mut events) = sink.lock() {
                events.push(unsafe { std::ffi::CStr::from_ptr(json) }.to_string_lossy().into_owned());
            }
        }
        let rt = tokio::runtime::Builder::new_multi_thread().worker_threads(1).enable_all().build().unwrap();
        let sink: &'static Sink = Box::leak(Box::new(std::sync::Mutex::new(Vec::new())));
        let emitter = crate::Emitter { cb: collect, ctx: crate::Ctx(sink as *const Sink as *mut std::ffi::c_void) };
        let dir = std::env::temp_dir().join("rustrx-tests-never-written");
        let core: &'static Core = Box::leak(Box::new(Core::new(rt.handle().clone(), None, dir, emitter)));
        for said in [true, false] {
            sink.lock().unwrap().clear();
            let (ctl, mut rx) = mpsc::unbounded_channel();
            let said_ended = Arc::new(std::sync::atomic::AtomicBool::new(said));
            // the call's task: its leave still going out, over 100 ms after the hang up
            let task = rt.spawn(async move {
                let _ = rx.recv().await;
                tokio::time::sleep(Duration::from_millis(100)).await;
            });
            let call = NativeCall { room_id: "!r:example.org".to_owned(), ctl, task, quiet: Default::default(), said_ended: said_ended.clone() };
            let t0 = std::time::Instant::now();
            rt.block_on(core.rtc_end(call));
            assert!(t0.elapsed() >= Duration::from_millis(100), "the old call's leave goes out first");
            let ended: Vec<String> = sink.lock().unwrap().iter().filter(|e| e.contains(r#""state":"ended""#)).cloned().collect();
            assert_eq!(ended.len(), if said { 0 } else { 1 }, "said before: {said}; {ended:?}");
            assert!(said_ended.load(std::sync::atomic::Ordering::Acquire));
        }
        let flag = std::sync::atomic::AtomicBool::new(false);
        assert!(claim_end(&flag), "the first one says it");
        assert!(!claim_end(&flag), "a second never");
    }

    /// The call's sound is closed on a thread of its own, never on the
    /// thread (a core worker) that drops its holder. Planted-bug: drop the
    /// held value in place.
    #[test]
    fn the_sound_closes_off_the_workers() {
        struct Where(std::sync::mpsc::Sender<std::thread::ThreadId>);
        impl Drop for Where {
            fn drop(&mut self) {
                let _ = self.0.send(std::thread::current().id());
            }
        }
        let (tx, rx) = std::sync::mpsc::channel();
        drop(DropOffThread(Some(Where(tx))));
        let closed_on = rx.recv_timeout(Duration::from_secs(5)).expect("closed");
        assert_ne!(closed_on, std::thread::current().id());
        drop(DropOffThread::<Where>(None));
    }

    /// Two calls started together: each takes what was there in the same
    /// step as storing itself, so none is lost unended. Planted-bug: take
    /// and store in two steps (both take None, the first is orphaned).
    #[test]
    fn two_calls_started_together_orphan_none() {
        let slot = std::sync::Mutex::new(CallSlot::default());
        let replaced: Vec<Option<u64>> = std::thread::scope(|s| {
            let a = s.spawn(|| slot.lock().unwrap().put(|serial| serial));
            let b = s.spawn(|| slot.lock().unwrap().put(|serial| serial));
            vec![a.join().unwrap(), b.join().unwrap()]
        });
        let kept = slot.lock().unwrap().take();
        let mut all: Vec<u64> = replaced.into_iter().flatten().chain(kept).collect();
        all.sort();
        assert_eq!(all, vec![1, 2], "one runs, the other was handed back to be ended");
    }

    #[test]
    fn a_ring_only_where_we_start_a_direct_call() {
        assert!(matches!(call_kind(false, true, CallIntent::Audio), CallKind::Direct { ring: Some(_) }));
        assert!(matches!(call_kind(true, true, CallIntent::Audio), CallKind::Direct { ring: None }));
        assert!(matches!(call_kind(true, false, CallIntent::Audio), CallKind::Group { .. }), "a group call never takes a DM's lifecycle");
        assert!(matches!(call_kind(false, false, CallIntent::Audio), CallKind::Group { .. }));
        let CallKind::Direct { ring: Some(r) } = call_kind(false, true, CallIntent::Audio) else { unreachable!() };
        assert_eq!(r.intent.as_deref(), Some("audio"), "a voice call says so");
    }

    /// The maintainer's rule (review 1), in its order. Planted-bug: history
    /// before membership (a peer with both called classic); planted-bug:
    /// nothing known taken as classic.
    #[test]
    fn a_direct_call_speaks_what_the_other_side_does() {
        assert_eq!(pick(true, true, true), Pick::Running, "a running call is joined");
        assert_eq!(pick(false, true, false), Pick::Member, "they have been in a MatrixRTC call here");
        assert_eq!(pick(false, true, true), Pick::Member, "classic history and a membership: native");
        assert_eq!(pick(false, false, true), Pick::Classic, "classic lately, never MatrixRTC");
        assert_eq!(pick(false, false, false), Pick::Default, "nothing known: native");
        assert!(Pick::Default.native() && Pick::Member.native() && Pick::Running.native());
        assert!(!Pick::Classic.native());
    }

    /// The history walk, newest first: a federated peer with hidden device
    /// names counts by what they did here. Planted-bug: the window ignored
    /// (an old classic call keeps it classic for good); planted-bug: our own
    /// classic call counted as theirs; planted-bug: a hangup counted.
    #[test]
    fn classic_history_counts_only_theirs_and_only_lately() {
        let day = 24 * 3600 * 1000;
        let now = 100 * day;
        let since = now - CLASSIC_HISTORY_DAYS * day;
        let ev = |t: &str, sender: &str, ts: u64| json!({"type": t, "sender": sender, "origin_server_ts": ts});
        let walk = |events: &[Value]| events.iter().find_map(|v| classic_call_by(v, "@peer:other.example", since)).unwrap_or(false);
        // a federated peer: recent classic history makes it classic
        assert!(walk(&[ev("m.room.message", "@peer:other.example", now - day), ev("m.call.invite", "@peer:other.example", now - 3 * day)]));
        assert!(walk(&[ev("m.call.answer", "@peer:other.example", now - 29 * day)]), "they answered ours");
        // the same, beyond the window: native
        assert!(!walk(&[ev("m.room.message", "@me:here", now - day), ev("m.call.invite", "@peer:other.example", now - 31 * day)]));
        // only theirs, and only calls placed or answered
        assert!(!walk(&[ev("m.call.invite", "@me:here", now - day)]), "our own classic call says nothing of theirs");
        assert!(!walk(&[ev("m.call.hangup", "@peer:other.example", now - day)]));
        assert!(!walk(&[]), "no history: native");
    }

    /// Mutes tapped while the call joins are kept, the last one counts, and
    /// the microphone is then published muted (review 3). Planted-bug: the
    /// join's wait drops them (the page said muted, the microphone was live).
    #[test]
    fn a_mute_while_joining_is_kept() {
        let rt = tokio::runtime::Builder::new_current_thread().build().unwrap();
        let (tx, mut rx) = mpsc::unbounded_channel();
        let muted = std::sync::atomic::AtomicBool::new(false);
        let held = std::sync::atomic::AtomicBool::new(false);
        for c in [Ctl::Mute(true), Ctl::Mute(false), Ctl::Mute(true), Ctl::Hangup] {
            tx.send(c).ok();
        }
        rt.block_on(wait_hangup(&mut rx, &muted, &held));
        assert!(muted.load(std::sync::atomic::Ordering::Acquire));
        assert!(!held.load(std::sync::atomic::Ordering::Acquire));
        assert!(rx.try_recv().is_err(), "it returned at the hang up");
    }

    /// A hold tapped while the call joins is kept too: the microphone is
    /// published muted and the voices start silent. Planted-bug: the
    /// join's wait drops Ctl::Hold.
    #[test]
    fn a_hold_while_joining_is_kept() {
        let rt = tokio::runtime::Builder::new_current_thread().build().unwrap();
        let (tx, mut rx) = mpsc::unbounded_channel();
        let muted = std::sync::atomic::AtomicBool::new(false);
        let held = std::sync::atomic::AtomicBool::new(false);
        for c in [Ctl::Hold(true), Ctl::Hangup] {
            tx.send(c).ok();
        }
        rt.block_on(wait_hangup(&mut rx, &muted, &held));
        assert!(held.load(std::sync::atomic::Ordering::Acquire));
        assert!(!muted.load(std::sync::atomic::Ordering::Acquire), "the mute button's state stays its own");
    }

    /// The call server's token never goes over plain HTTP (review 9): a
    /// focus URL from someone's membership event that says http:// is
    /// refused before anything is sent. Planted-bug: https_only left out.
    #[test]
    fn the_call_servers_token_goes_only_over_https() {
        let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap();
        let http = livekit_http().unwrap();
        let sent = rt.block_on(http.post("http://call.example.invalid/livekit/jwt/sfu/get").send());
        let err = sent.expect_err("plain HTTP is refused");
        assert!(err.is_builder(), "refused by the client, not by the network: {err}");
    }

    /// The interruptions' log line counts members and never names them
    /// (review 12). Planted-bug: the lists printed as they are.
    #[test]
    fn the_interruption_line_names_nobody() {
        let i = matrix_rtc_call_sdk::Interruptions {
            signalling: matrix_rtc_core::SignallingHealth::Unreachable { since_ms: 1 },
            own_membership_lapsed: true,
            own_media: ConnectionState::Reconnecting,
            members_reconnecting: vec!["@her:example.org:DEVICEABC".into()],
            members_unreachable: vec![],
            unable_to_decrypt: vec!["@her:example.org:DEVICEABC".into()],
            unmappable: vec![],
        };
        let line = interruption_line(&i);
        assert_eq!(line, "server unreachable, membership lapsed, own media Reconnecting, members reconnecting 1 unreachable 0 undecryptable 1 unmapped 0");
        assert!(!line.contains('@'));
    }

    /// Our own membership left behind is no running call (review 1).
    /// Planted-bug: own stale membership counted as running (then it would
    /// join, not ring).
    #[test]
    fn our_own_stale_membership_is_not_a_running_call() {
        let own = matrix_sdk::ruma::user_id!("@me:here");
        let me = own.to_owned();
        let peer = matrix_sdk::ruma::owned_user_id!("@peer:other.example");
        assert!(!running_call(&[me.clone()], own), "only our own stale membership");
        assert!(!running_call(&[], own));
        assert!(running_call(&[me, peer], own), "theirs runs: join it");
    }

    #[test]
    fn a_call_starts_once_their_voice_is_heard() {
        let own = vec!["@me:A".to_owned()];
        let mut h = Heard::default();
        assert_eq!(ui_state("connected", h.done()), "connecting", "their membership alone is not the call");
        h.event(&own, &CallEvent::FrameEncryptionState { member_id: "@me:A".into(), state: FrameEncryptionState::Ok, diagnostic: FrameEncryptionDiagnostic::NotApplicable });
        h.event(&own, &CallEvent::StreamStarted { member_id: "@her:B".into(), kind: MediaStreamKind::Microphone });
        assert!(!h.done(), "our own frames decrypting say nothing about hers");
        h.event(&own, &CallEvent::FrameEncryptionState { member_id: "@her:B".into(), state: FrameEncryptionState::Ok, diagnostic: FrameEncryptionDiagnostic::NotApplicable });
        assert!(h.done());
        assert_eq!(ui_state("connected", h.done()), "connected");
        assert_eq!(ui_state("calling", h.done()), "calling");
        h.event(&own, &CallEvent::ParticipantLeft { member_id: "@her:B".into(), participant_count: 1 });
        assert!(!h.done(), "she left");
    }

    #[test]
    fn a_status_line_counts_since_the_last() {
        let before = ReceiveStats { packets_received: 100, total_samples_received: 48_000, ..Default::default() };
        let now = ReceiveStats { packets_received: 350, total_samples_received: 288_000, concealed_samples: 4_800, concealment_events: 2, ..Default::default() };
        let line = stats_line(&now, &before);
        assert!(line.contains("packets=250") && line.contains("played_ms=5000") && line.contains("concealed_ms=100") && line.contains("gaps=2"), "{line}");
    }

    #[test]
    fn end_reasons_read_in_snake_case() {
        assert_eq!(end_name(&CallEnd::Declined), "declined");
        assert_eq!(end_name(&CallEnd::OthersLeft), "others_left");
    }
}
