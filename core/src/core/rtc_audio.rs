// SPDX-License-Identifier: GPL-3.0-or-later
//! A native call's sound (rtc.rs): the microphone into the call and the
//! others' voices out of it, through PulseAudio, with WebRTC's own echo
//! canceller between the two.
//!
//! libpulse through its Rust binding (libpulse-binding), linked as the app
//! links it. Both streams carry `media.role=phone`: the audio policy then
//! puts them in the aliencall group (rpm/harbour-rustrx-xpolicy.conf; in
//! "player" once the app played a Qt Multimedia sound, docs/CALLS.md), as
//! the classic calls' streams (Voip.cpp), CallRoute's earpiece or
//! loudspeaker holds for them too, and CallRoute moves them to the
//! low-latency output as it does a classic call's (callStream). Their
//! client name, "Rustrx native call", tells them apart in PulseAudio's lists.
//!
//! One thread of the call's runs a plain PulseAudio mainloop and both
//! streams (review 7: no process-global callback pointer, no thread per
//! voice): it waits at most POLL_MS for PulseAudio, then writes and reads
//! what the streams have room or data for. The playback stream sets the
//! pace: each time it has room, 10 ms of every remote voice are mixed
//! (silence where one has none), shown to the echo canceller as what the
//! loudspeaker plays, and written. The microphone comes in 10 ms at a time,
//! goes through the echo canceller and on to the call's audio source on the
//! tokio side. Everything of PulseAudio lives and dies on that thread.

use std::collections::{HashMap, VecDeque};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{mpsc, Arc, Mutex};
use std::thread::JoinHandle;

use anyhow::{bail, Context as _, Result};
use libpulse_binding::context::{Context, FlagSet as ContextFlags, State as ContextState};
use libpulse_binding::def::BufferAttr;
use libpulse_binding::mainloop::standard::Mainloop;
use libpulse_binding::proplist::Proplist;
use libpulse_binding::sample::{Format, Spec};
use libpulse_binding::stream::{FlagSet as StreamFlags, PeekResult, SeekMode, State as StreamState, Stream};
use libpulse_binding::time::MicroSeconds;
use livekit::webrtc::native::apm::AudioProcessingModule;

/// The call's sound format, as LiveKit's: 48 kHz, mono, 10 ms frames.
pub(crate) const RATE: u32 = 48_000;
pub(crate) const FRAME: usize = (RATE / 100) as usize;
/// A voice waiting to be played: what arrives in bursts is kept (up to
/// VOICE_MAX), and once a second the part of the queue that was never needed
/// in that second (its shortest length, less VOICE_SLACK) is dropped. So the
/// delay settles at the bursts' size plus 20 ms. A fixed cut at 60 ms
/// (2026-12-04) cut every burst and left gaps after it (469 short frames in
/// 10 s); a fixed 200 ms queue was heard as delay.
const VOICE_MAX: usize = FRAME * 50;
const VOICE_SLACK: usize = FRAME * 2;
/// The window of that measure, in 10 ms frames (1 s).
const VOICE_WINDOW: u32 = 100;
/// The echo canceller's guess of the way from our write to the
/// microphone, given with every frame; AEC3 finds the real delay itself.
const ECHO_DELAY_MS: i32 = 50;
/// How often the sound's figures go to the log (in 10 ms frames: 10 s).
const STATS_FRAMES: u32 = 1000;
/// The longest the audio thread waits for PulseAudio before it looks at its
/// streams and the stop flag again.
const POLL_MS: u64 = 20;

// --- the call's side ---

/// One remote voice: its sound, and the shortest its queue was in the
/// current window.
#[derive(Default)]
struct Voice {
    q: VecDeque<i16>,
    low: Option<usize>,
}

/// The voices waiting to be played, by remote track.
#[derive(Clone, Default)]
pub(crate) struct Voices(Arc<Mutex<VoicesInner>>);

#[derive(Default)]
struct VoicesInner {
    by_track: HashMap<String, Voice>,
    frames: u32,
    /// the call is on hold: nothing is played, and what comes is dropped
    /// (rtc_hold)
    held: bool,
}

impl Voices {
    /// A remote track's 10 ms of sound (mono, 48 kHz).
    pub(crate) fn push(&self, track: &str, pcm: &[i16]) {
        let mut all = self.0.lock().unwrap();
        let v = all.by_track.entry(track.to_owned()).or_default();
        v.q.extend(pcm);
        if v.q.len() > VOICE_MAX {
            let cut = v.q.len() - VOICE_MAX;
            v.q.drain(..cut);
            TRIMMED.fetch_add(cut, Ordering::Relaxed);
        }
    }
    pub(crate) fn remove(&self, track: &str) {
        self.0.lock().unwrap().by_track.remove(track);
    }
    /// On hold: the mix is silence and the voices' queues are emptied, so
    /// taken back, the call goes on with what comes then, not from where
    /// it stopped.
    pub(crate) fn set_held(&self, on: bool) {
        let mut all = self.0.lock().unwrap();
        all.held = on;
        if on {
            for v in all.by_track.values_mut() {
                v.q.clear();
                v.low = None;
            }
        }
    }
    /// The next `FRAME` samples of every voice, summed and clipped; whether
    /// a voice ran short (an underrun, heard as a gap), and the longest
    /// queue before the mix (in samples). Once a window, each voice drops
    /// what it never needed in it.
    fn mix(&self, out: &mut [i16; FRAME]) -> (bool, usize) {
        let mut sum = [0i32; FRAME];
        let mut short = false;
        let mut longest = 0;
        let mut all = self.0.lock().unwrap();
        all.frames += 1;
        let window_over = all.frames >= VOICE_WINDOW;
        if window_over {
            all.frames = 0;
        }
        if all.held {
            for v in all.by_track.values_mut() {
                v.q.clear();
            }
            out.fill(0);
            return (false, 0);
        }
        for v in all.by_track.values_mut() {
            let len = v.q.len();
            longest = longest.max(len);
            short |= len < FRAME;
            v.low = Some(v.low.map_or(len, |l| l.min(len)));
            for (s, x) in sum.iter_mut().zip(v.q.drain(..len.min(FRAME))) {
                *s += i32::from(x);
            }
            if window_over {
                let unneeded = v.low.take().unwrap_or(0).saturating_sub(VOICE_SLACK);
                let cut = unneeded.min(v.q.len());
                v.q.drain(..cut);
                TRIMMED.fetch_add(cut, Ordering::Relaxed);
            }
        }
        for (o, s) in out.iter_mut().zip(sum) {
            *o = s.clamp(i32::from(i16::MIN), i32::from(i16::MAX)) as i16;
        }
        (short, longest)
    }
}

/// Samples dropped from voices that queued too long (VOICE_MAX).
static TRIMMED: std::sync::atomic::AtomicUsize = std::sync::atomic::AtomicUsize::new(0);
/// Microphone frames dropped because the call side lagged.
static MIC_DROPPED: std::sync::atomic::AtomicUsize = std::sync::atomic::AtomicUsize::new(0);

/// The running sound of one call; dropping it stops both streams.
pub(crate) struct CallAudio {
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

impl CallAudio {
    /// Opens the streams on the call's audio thread and returns once both
    /// are up (or failed). The microphone's cleaned 10 ms frames go to
    /// `mic`; what `voices` holds is played.
    pub(crate) fn start(voices: Voices, mic: tokio::sync::mpsc::Sender<Vec<i16>>) -> Result<Self> {
        let stop = Arc::new(AtomicBool::new(false));
        let (opened, open) = mpsc::channel::<Result<()>>();
        let thread = {
            let stop = stop.clone();
            std::thread::Builder::new().name("rtc-audio".into()).spawn(move || {
                let mut pa = match Pulse::open() {
                    Ok(pa) => {
                        let _ = opened.send(Ok(()));
                        pa
                    }
                    Err(e) => {
                        let _ = opened.send(Err(e));
                        return;
                    }
                };
                pa.run(&voices, &mic, &stop);
            })?
        };
        open.recv().context("the call's audio thread ended")??;
        tracing::info!("call audio: streams open (role phone)");
        Ok(Self { stop, thread: Some(thread) })
    }
}

impl Drop for CallAudio {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Release);
        if let Some(t) = self.thread.take() {
            let _ = t.join();
        }
        tracing::info!("call audio: streams closed");
    }
}

/// The mainloop, the connection and the two streams, all of the audio
/// thread's.
struct Pulse {
    ml: Mainloop,
    ctx: Context,
    play: Stream,
    rec: Stream,
    apm: AudioProcessingModule,
}

impl Pulse {
    fn open() -> Result<Self> {
        let mut ml = Mainloop::new().context("pa_mainloop_new failed")?;
        let mut props = Proplist::new().context("pa_proplist_new failed")?;
        // a native call's streams in PulseAudio's lists, and the call group
        let _ = props.set_str("application.name", "Rustrx native call");
        let _ = props.set_str("media.role", "phone");
        let mut ctx = Context::new_with_proplist(&ml, "Rustrx call", &props).context("pa_context_new failed")?;
        ctx.connect(None, ContextFlags::NOFLAGS, None).context("PulseAudio did not take the connection")?;
        Self::wait(&mut ml, || match ctx.get_state() {
            ContextState::Ready => Some(true),
            ContextState::Failed | ContextState::Terminated => Some(false),
            _ => None,
        })?;
        let spec = Spec { format: Format::S16le, rate: RATE, channels: 1 };
        let bytes = |ms: u32| RATE / 1000 * ms * 2;
        let mut play = Stream::new_with_proplist(&mut ctx, "Rustrx call", &spec, None, &mut props)
            .context("pa_stream_new failed")?;
        let mut rec = Stream::new_with_proplist(&mut ctx, "Rustrx call microphone", &spec, None, &mut props)
            .context("pa_stream_new failed")?;
        let play_attr = BufferAttr { maxlength: u32::MAX, tlength: bytes(40), prebuf: bytes(10), minreq: bytes(10), fragsize: u32::MAX };
        let rec_attr = BufferAttr { maxlength: u32::MAX, tlength: u32::MAX, prebuf: u32::MAX, minreq: u32::MAX, fragsize: bytes(10) };
        rec.connect_record(None, Some(&rec_attr), StreamFlags::ADJUST_LATENCY).context("the microphone stream")?;
        play.connect_playback(None, Some(&play_attr), StreamFlags::ADJUST_LATENCY, None, None).context("the playback stream")?;
        let ready = |s: &Stream| match s.get_state() {
            StreamState::Ready => Some(true),
            StreamState::Failed | StreamState::Terminated => Some(false),
            _ => None,
        };
        Self::wait(&mut ml, || match (ready(&rec), ready(&play)) {
            (Some(false), _) | (_, Some(false)) => Some(false),
            (Some(true), Some(true)) => Some(true),
            _ => None,
        })?;
        let apm = AudioProcessingModule::new(true, true, true, true);
        Ok(Self { ml, ctx, play, rec, apm })
    }

    /// Runs the mainloop until `state` says yes (or no: an error).
    fn wait(ml: &mut Mainloop, state: impl Fn() -> Option<bool>) -> Result<()> {
        loop {
            match state() {
                Some(true) => return Ok(()),
                Some(false) => bail!("PulseAudio did not open the call's sound"),
                None => {}
            }
            if ml.iterate(true).is_error() {
                bail!("PulseAudio's mainloop failed");
            }
        }
    }

    /// Plays and records until `stop`: at most POLL_MS waiting for
    /// PulseAudio, then whatever the streams have room or data for.
    fn run(&mut self, voices: &Voices, mic: &tokio::sync::mpsc::Sender<Vec<i16>>, stop: &AtomicBool) {
        let mut frame = [0i16; FRAME];
        let mut pending: Vec<i16> = Vec::with_capacity(FRAME * 4);
        let (mut frames, mut short, mut longest) = (0u32, 0u32, 0usize);
        while !stop.load(Ordering::Acquire) {
            let waited = self.ml.prepare(Some(MicroSeconds(POLL_MS * 1000))).is_ok()
                && self.ml.poll().is_ok()
                && self.ml.dispatch().is_ok();
            if !waited || self.play.get_state() != StreamState::Ready || self.rec.get_state() != StreamState::Ready {
                tracing::warn!("call audio: PulseAudio stopped the call's sound");
                break;
            }
            // playback: 10 ms at a time while it has room for them
            while self.play.writable_size().unwrap_or(0) >= FRAME * 2 {
                let (was_short, queued) = voices.mix(&mut frame);
                frames += 1;
                short += u32::from(was_short);
                longest = longest.max(queued);
                if frames == STATS_FRAMES {
                    // the figures to tune by: gaps heard, the longest wait, what was cut
                    tracing::info!(
                        short,
                        longest_ms = longest / (FRAME / 10),
                        trimmed_ms = TRIMMED.swap(0, Ordering::Relaxed) / (FRAME / 10),
                        mic_dropped = MIC_DROPPED.swap(0, Ordering::Relaxed),
                        "call audio: 10 s"
                    );
                    (frames, short, longest) = (0, 0, 0);
                }
                let _ = self.apm.process_reverse_stream(&mut frame, RATE as i32, 1);
                let bytes: Vec<u8> = frame.iter().flat_map(|s| s.to_le_bytes()).collect();
                if self.play.write(&bytes, None, 0, SeekMode::Relative).is_err() {
                    break;
                }
            }
            // the microphone: everything there is, then 10 ms frames of it
            while self.rec.readable_size().unwrap_or(0) > 0 {
                match self.rec.peek() {
                    Ok(PeekResult::Data(data)) => {
                        pending.extend(data.chunks_exact(2).map(|b| i16::from_le_bytes([b[0], b[1]])));
                    }
                    // a hole in the recording: as much silence
                    Ok(PeekResult::Hole(len)) => pending.extend(std::iter::repeat(0).take(len / 2)),
                    Ok(PeekResult::Empty) | Err(_) => break,
                }
                if self.rec.discard().is_err() {
                    break;
                }
            }
            while pending.len() >= FRAME {
                let mut frame: Vec<i16> = pending.drain(..FRAME).collect();
                // before every frame, as WebRTC documents it (review B4)
                let _ = self.apm.set_stream_delay_ms(ECHO_DELAY_MS);
                let _ = self.apm.process_stream(&mut frame, RATE as i32, 1);
                // a full queue (the call side stalled) drops the frame
                if mic.try_send(frame).is_err() {
                    MIC_DROPPED.fetch_add(1, Ordering::Relaxed);
                }
            }
        }
        let _ = self.play.disconnect();
        let _ = self.rec.disconnect();
        self.ctx.disconnect();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The call's sound against a real PulseAudio (review 7's new path):
    /// both streams open, a voice of 2 s is played at the sink's pace, the
    /// microphone delivers 10 ms frames all along, and dropping it closes
    /// everything within moments. Needs a running server that plays in real
    /// time, so it is ignored by default: `cargo test -- --ignored` on a
    /// machine with one (a container's null sink runs at 2 s of latency and
    /// hands out nothing within a second: not that).
    #[test]
    #[ignore]
    fn plays_and_records_through_pulseaudio() {
        let voices = Voices::default();
        let tone: Vec<i16> = (0..RATE as usize * 2).map(|i| ((i as f32 * 0.0577).sin() * 8000.0) as i16).collect();
        for chunk in tone.chunks(FRAME) {
            voices.push("far", chunk);
        }
        let queued_at_start = queued(&voices, "far");
        let (mic, mut frames) = tokio::sync::mpsc::channel(500);
        let started = std::time::Instant::now();
        let audio = CallAudio::start(voices.clone(), mic).expect("the call's sound opens");
        std::thread::sleep(std::time::Duration::from_millis(1000));
        let played = queued_at_start - queued(&voices, "far");
        let mut heard = 0;
        while let Ok(f) = frames.try_recv() {
            assert_eq!(f.len(), FRAME);
            heard += 1;
        }
        let closing = std::time::Instant::now();
        drop(audio);
        assert!(closing.elapsed() < std::time::Duration::from_millis(500), "closed in {:?}", closing.elapsed());
        // about real time: a second's worth played, give or take the buffer
        let ms = played / (FRAME / 10);
        assert!((600..=1400).contains(&ms), "{ms} ms played in {:?}", started.elapsed());
        assert!(heard >= 50, "{heard} microphone frames in a second");
    }

    fn queued(v: &Voices, track: &str) -> usize {
        v.0.lock().unwrap().by_track[track].q.len()
    }

    #[test]
    fn voices_mix_sums_clips_and_keeps_order() {
        let v = Voices::default();
        v.push("a", &[1000; FRAME]);
        v.push("b", &[i16::MAX; FRAME]);
        v.push("b", &[7; 5]);
        let mut out = [0i16; FRAME];
        v.mix(&mut out);
        assert!(out.iter().all(|&s| s == i16::MAX), "clipped at the top");
        let (short, _) = v.mix(&mut out);
        assert!(short, "b had only 5 samples left: a gap");
        assert_eq!(&out[..5], &[7; 5], "b's rest comes next");
        assert!(out[5..].iter().all(|&s| s == 0), "silence where nobody speaks");
    }

    /// On hold nothing plays and nothing piles up; taken back, what comes
    /// then plays at once. Planted-bugs: drop the `held` branch in mix
    /// (the voice plays on), or keep the queues on hold (the call goes on
    /// from where it stopped, late).
    #[test]
    fn a_held_call_plays_nothing_and_resumes_fresh() {
        let v = Voices::default();
        v.push("a", &[1000; FRAME * 3]);
        v.set_held(true);
        let mut out = [5i16; FRAME];
        let (short, longest) = v.mix(&mut out);
        assert!(out.iter().all(|&s| s == 0), "silence on hold");
        assert!(!short && longest == 0);
        v.push("a", &[2000; FRAME]);
        v.mix(&mut out);
        assert!(out.iter().all(|&s| s == 0), "still silent");
        assert_eq!(queued(&v, "a"), 0, "nothing kept while held");
        v.set_held(false);
        v.push("a", &[3000; FRAME]);
        v.mix(&mut out);
        assert!(out.iter().all(|&s| s == 3000), "the new sound at once");
    }

    #[test]
    fn bursts_are_kept_and_only_unneeded_delay_goes() {
        let v = Voices::default();
        let mut out = [0i16; FRAME];
        // 100 ms bursts every 100 ms: the queue must carry them, no gaps
        let mut gaps = 0;
        for i in 0..(VOICE_WINDOW * 3) {
            if i % 10 == 0 {
                v.push("a", &[1; FRAME * 10]);
            }
            gaps += u32::from(v.mix(&mut out).0);
        }
        assert_eq!(gaps, 0, "a burst is played out, not cut");
        // a steady voice that came with 300 ms of backlog loses it within a window
        let v = Voices::default();
        v.push("a", &[1; FRAME * 30]);
        for _ in 0..VOICE_WINDOW {
            v.push("a", &[1; FRAME]);
            v.mix(&mut out);
        }
        assert!(queued(&v, "a") <= VOICE_SLACK + FRAME, "{}", queued(&v, "a"));
    }

    #[test]
    fn a_voice_never_queues_more_than_it_may() {
        let v = Voices::default();
        for _ in 0..(VOICE_MAX / FRAME + 10) {
            v.push("a", &[1; FRAME]);
        }
        assert_eq!(queued(&v, "a"), VOICE_MAX);
    }
}
