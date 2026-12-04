// SPDX-License-Identifier: GPL-3.0-or-later
//! A native call's sound (rtc.rs): the microphone into the call and the
//! others' voices out of it, through PulseAudio, with WebRTC's own echo
//! canceller between the two.
//!
//! libpulse is opened at run time (`libloading`), so the cross-build links no
//! PulseAudio and a phone without it fails the call's sound, not the library.
//! Both streams carry `media.role=phone`: the audio policy then puts them in
//! the aliencall group (rpm/harbour-rustrx-xpolicy.conf), as the classic
//! calls' streams (Voip.cpp), and CallRoute's earpiece or loudspeaker holds
//! for them too.
//!
//! The playback stream sets the pace: each time PulseAudio asks for sound,
//! 10 ms of every remote voice are mixed (silence where one has none), shown
//! to the echo canceller as what the loudspeaker plays, and written. The
//! microphone comes in 10 ms at a time, goes through the echo canceller and
//! on to the call's audio source on the tokio side.

use std::collections::{HashMap, VecDeque};
use std::ffi::{c_char, c_int, c_void, CString};
use std::ptr;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;

use anyhow::{bail, Context, Result};
use libloading::Library;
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
/// The echo canceller's first guess of the way from our write to the
/// microphone; AEC3 finds the real delay itself from there.
const ECHO_DELAY_MS: i32 = 50;
/// How often the sound's figures go to the log (in 10 ms frames: 10 s).
const STATS_FRAMES: u32 = 1000;

// --- libpulse, the part of its C API used here ---

#[repr(C)]
struct SampleSpec {
    format: c_int,
    rate: u32,
    channels: u8,
}

#[repr(C)]
struct BufferAttr {
    maxlength: u32,
    tlength: u32,
    prebuf: u32,
    minreq: u32,
    fragsize: u32,
}

const PA_SAMPLE_S16LE: c_int = 3;
const PA_CONTEXT_READY: c_int = 4;
const PA_CONTEXT_FAILED: c_int = 5;
const PA_CONTEXT_TERMINATED: c_int = 6;
const PA_STREAM_READY: c_int = 2;
const PA_STREAM_FAILED: c_int = 3;
const PA_STREAM_TERMINATED: c_int = 4;
const PA_STREAM_ADJUST_LATENCY: c_int = 0x2000;
const PA_SEEK_RELATIVE: c_int = 0;

type Ptr = *mut c_void;
type NotifyCb = unsafe extern "C" fn(Ptr, Ptr);
type RequestCb = unsafe extern "C" fn(Ptr, usize, Ptr);

/// The libpulse functions, looked up once per call.
struct Pulse {
    _lib: Library,
    mainloop_new: unsafe extern "C" fn() -> Ptr,
    mainloop_start: unsafe extern "C" fn(Ptr) -> c_int,
    mainloop_stop: unsafe extern "C" fn(Ptr),
    mainloop_free: unsafe extern "C" fn(Ptr),
    mainloop_lock: unsafe extern "C" fn(Ptr),
    mainloop_unlock: unsafe extern "C" fn(Ptr),
    mainloop_wait: unsafe extern "C" fn(Ptr),
    mainloop_signal: unsafe extern "C" fn(Ptr, c_int),
    mainloop_get_api: unsafe extern "C" fn(Ptr) -> Ptr,
    proplist_new: unsafe extern "C" fn() -> Ptr,
    proplist_sets: unsafe extern "C" fn(Ptr, *const c_char, *const c_char) -> c_int,
    proplist_free: unsafe extern "C" fn(Ptr),
    context_new_with_proplist: unsafe extern "C" fn(Ptr, *const c_char, Ptr) -> Ptr,
    context_set_state_callback: unsafe extern "C" fn(Ptr, NotifyCb, Ptr),
    context_connect: unsafe extern "C" fn(Ptr, *const c_char, c_int, Ptr) -> c_int,
    context_get_state: unsafe extern "C" fn(Ptr) -> c_int,
    context_disconnect: unsafe extern "C" fn(Ptr),
    context_unref: unsafe extern "C" fn(Ptr),
    stream_new_with_proplist: unsafe extern "C" fn(Ptr, *const c_char, *const SampleSpec, Ptr, Ptr) -> Ptr,
    stream_set_state_callback: unsafe extern "C" fn(Ptr, NotifyCb, Ptr),
    stream_set_read_callback: unsafe extern "C" fn(Ptr, RequestCb, Ptr),
    stream_set_write_callback: unsafe extern "C" fn(Ptr, RequestCb, Ptr),
    stream_connect_record: unsafe extern "C" fn(Ptr, *const c_char, *const BufferAttr, c_int) -> c_int,
    stream_connect_playback: unsafe extern "C" fn(Ptr, *const c_char, *const BufferAttr, c_int, Ptr, Ptr) -> c_int,
    stream_get_state: unsafe extern "C" fn(Ptr) -> c_int,
    stream_readable_size: unsafe extern "C" fn(Ptr) -> usize,
    stream_writable_size: unsafe extern "C" fn(Ptr) -> usize,
    stream_peek: unsafe extern "C" fn(Ptr, *mut *const c_void, *mut usize) -> c_int,
    stream_drop: unsafe extern "C" fn(Ptr) -> c_int,
    stream_write: unsafe extern "C" fn(Ptr, *const c_void, usize, Ptr, i64, c_int) -> c_int,
    stream_disconnect: unsafe extern "C" fn(Ptr) -> c_int,
    stream_unref: unsafe extern "C" fn(Ptr),
}

macro_rules! sym {
    ($lib:expr, $name:literal) => {
        *$lib.get(concat!($name, "\0").as_bytes()).context(concat!("libpulse has no ", $name))?
    };
}

impl Pulse {
    fn open() -> Result<Self> {
        // SAFETY: libpulse's documented C API, with the signatures above.
        unsafe {
            let lib = Library::new("libpulse.so.0").context("opening libpulse.so.0")?;
            Ok(Self {
                mainloop_new: sym!(lib, "pa_threaded_mainloop_new"),
                mainloop_start: sym!(lib, "pa_threaded_mainloop_start"),
                mainloop_stop: sym!(lib, "pa_threaded_mainloop_stop"),
                mainloop_free: sym!(lib, "pa_threaded_mainloop_free"),
                mainloop_lock: sym!(lib, "pa_threaded_mainloop_lock"),
                mainloop_unlock: sym!(lib, "pa_threaded_mainloop_unlock"),
                mainloop_wait: sym!(lib, "pa_threaded_mainloop_wait"),
                mainloop_signal: sym!(lib, "pa_threaded_mainloop_signal"),
                mainloop_get_api: sym!(lib, "pa_threaded_mainloop_get_api"),
                proplist_new: sym!(lib, "pa_proplist_new"),
                proplist_sets: sym!(lib, "pa_proplist_sets"),
                proplist_free: sym!(lib, "pa_proplist_free"),
                context_new_with_proplist: sym!(lib, "pa_context_new_with_proplist"),
                context_set_state_callback: sym!(lib, "pa_context_set_state_callback"),
                context_connect: sym!(lib, "pa_context_connect"),
                context_get_state: sym!(lib, "pa_context_get_state"),
                context_disconnect: sym!(lib, "pa_context_disconnect"),
                context_unref: sym!(lib, "pa_context_unref"),
                stream_new_with_proplist: sym!(lib, "pa_stream_new_with_proplist"),
                stream_set_state_callback: sym!(lib, "pa_stream_set_state_callback"),
                stream_set_read_callback: sym!(lib, "pa_stream_set_read_callback"),
                stream_set_write_callback: sym!(lib, "pa_stream_set_write_callback"),
                stream_connect_record: sym!(lib, "pa_stream_connect_record"),
                stream_connect_playback: sym!(lib, "pa_stream_connect_playback"),
                stream_get_state: sym!(lib, "pa_stream_get_state"),
                stream_readable_size: sym!(lib, "pa_stream_readable_size"),
                stream_writable_size: sym!(lib, "pa_stream_writable_size"),
                stream_peek: sym!(lib, "pa_stream_peek"),
                stream_drop: sym!(lib, "pa_stream_drop"),
                stream_write: sym!(lib, "pa_stream_write"),
                stream_disconnect: sym!(lib, "pa_stream_disconnect"),
                stream_unref: sym!(lib, "pa_stream_unref"),
                _lib: lib,
            })
        }
    }
}

/// Every libpulse callback only wakes the threads waiting on the mainloop;
/// they look at the state themselves.
unsafe extern "C" fn wake(_obj: Ptr, mainloop: Ptr) {
    // SAFETY: `mainloop` is the threaded mainloop given with the callback,
    // which outlives every stream and the context.
    let signal = SIGNAL.load(Ordering::Acquire);
    if !signal.is_null() {
        let f: unsafe extern "C" fn(Ptr, c_int) = std::mem::transmute(signal);
        f(mainloop, 0);
    }
}
unsafe extern "C" fn wake_request(obj: Ptr, _n: usize, mainloop: Ptr) {
    wake(obj, mainloop)
}
/// `pa_threaded_mainloop_signal`, for the callbacks (set before any stream).
static SIGNAL: std::sync::atomic::AtomicPtr<c_void> = std::sync::atomic::AtomicPtr::new(ptr::null_mut());

/// The mainloop and context, plus the two streams.
struct Conn {
    pa: Pulse,
    ml: Ptr,
    ctx: Ptr,
    rec: Ptr,
    play: Ptr,
}
// SAFETY: libpulse's threaded mainloop objects are used only under its lock.
unsafe impl Send for Conn {}
unsafe impl Sync for Conn {}

impl Conn {
    fn open() -> Result<Self> {
        let pa = Pulse::open()?;
        // SAFETY: the libpulse calls follow its threaded-mainloop rules: setup
        // under the lock, waits only with the lock held.
        unsafe {
            SIGNAL.store(pa.mainloop_signal as *mut c_void, Ordering::Release);
            let ml = (pa.mainloop_new)();
            if ml.is_null() {
                bail!("pa_threaded_mainloop_new failed");
            }
            let mut conn = Conn { pa, ml, ctx: ptr::null_mut(), rec: ptr::null_mut(), play: ptr::null_mut() };
            let pa = &conn.pa;
            let props = (pa.proplist_new)();
            let set = |k: &str, v: &str| {
                let (k, v) = (CString::new(k).unwrap(), CString::new(v).unwrap());
                (pa.proplist_sets)(props, k.as_ptr(), v.as_ptr());
            };
            set("application.name", "Rustrx");
            set("media.role", "phone");
            let name = CString::new("Rustrx call").unwrap();
            conn.ctx = (pa.context_new_with_proplist)((pa.mainloop_get_api)(ml), name.as_ptr(), props);
            if conn.ctx.is_null() {
                (pa.proplist_free)(props);
                bail!("pa_context_new failed");
            }
            (pa.context_set_state_callback)(conn.ctx, wake, ml);
            (pa.mainloop_lock)(ml);
            let started = (pa.mainloop_start)(ml) >= 0 && (pa.context_connect)(conn.ctx, ptr::null(), 0, ptr::null_mut()) >= 0;
            let ready = started && conn.wait_until(|c| (c.pa.context_get_state)(c.ctx), PA_CONTEXT_READY, &[PA_CONTEXT_FAILED, PA_CONTEXT_TERMINATED]);
            if !ready {
                (pa.mainloop_unlock)(ml);
                (pa.proplist_free)(props);
                bail!("PulseAudio did not take the connection");
            }
            let spec = SampleSpec { format: PA_SAMPLE_S16LE, rate: RATE, channels: 1 };
            let bytes = |ms: u32| RATE / 1000 * ms * 2;
            let stream = |label: &str| {
                let label = CString::new(label).unwrap();
                let s = (pa.stream_new_with_proplist)(conn.ctx, label.as_ptr(), &spec, ptr::null_mut(), props);
                (pa.stream_set_state_callback)(s, wake, ml);
                s
            };
            conn.rec = stream("Rustrx call microphone");
            conn.play = stream("Rustrx call");
            (pa.proplist_free)(props);
            if conn.rec.is_null() || conn.play.is_null() {
                (pa.mainloop_unlock)(ml);
                bail!("pa_stream_new failed");
            }
            (pa.stream_set_read_callback)(conn.rec, wake_request, ml);
            (pa.stream_set_write_callback)(conn.play, wake_request, ml);
            let rec_attr = BufferAttr { maxlength: u32::MAX, tlength: u32::MAX, prebuf: u32::MAX, minreq: u32::MAX, fragsize: bytes(10) };
            let play_attr = BufferAttr { maxlength: u32::MAX, tlength: bytes(40), prebuf: bytes(10), minreq: bytes(10), fragsize: u32::MAX };
            let connected = (pa.stream_connect_record)(conn.rec, ptr::null(), &rec_attr, PA_STREAM_ADJUST_LATENCY) >= 0
                && (pa.stream_connect_playback)(conn.play, ptr::null(), &play_attr, PA_STREAM_ADJUST_LATENCY, ptr::null_mut(), ptr::null_mut()) >= 0;
            let ready = connected
                && conn.wait_until(|c| (c.pa.stream_get_state)(c.rec), PA_STREAM_READY, &[PA_STREAM_FAILED, PA_STREAM_TERMINATED])
                && conn.wait_until(|c| (c.pa.stream_get_state)(c.play), PA_STREAM_READY, &[PA_STREAM_FAILED, PA_STREAM_TERMINATED]);
            (pa.mainloop_unlock)(ml);
            if !ready {
                bail!("PulseAudio did not open the call's streams");
            }
            Ok(conn)
        }
    }

    /// Waits (the lock held) until `state` is `want`; false on a `fail` state.
    unsafe fn wait_until(&self, state: impl Fn(&Self) -> c_int, want: c_int, fail: &[c_int]) -> bool {
        loop {
            let s = state(self);
            if s == want {
                return true;
            }
            if fail.contains(&s) {
                return false;
            }
            (self.pa.mainloop_wait)(self.ml);
        }
    }

    fn lock(&self) {
        // SAFETY: the mainloop lives as long as `self`.
        unsafe { (self.pa.mainloop_lock)(self.ml) }
    }
    fn unlock(&self) {
        // SAFETY: as `lock`.
        unsafe { (self.pa.mainloop_unlock)(self.ml) }
    }
    fn wait(&self) {
        // SAFETY: called with the lock held, as libpulse requires.
        unsafe { (self.pa.mainloop_wait)(self.ml) }
    }
    fn signal(&self) {
        // SAFETY: as `lock`.
        unsafe { (self.pa.mainloop_signal)(self.ml, 0) }
    }
}

impl Drop for Conn {
    fn drop(&mut self) {
        // SAFETY: teardown in libpulse's order: streams, context, mainloop.
        unsafe {
            let pa = &self.pa;
            (pa.mainloop_lock)(self.ml);
            for s in [self.rec, self.play] {
                if !s.is_null() {
                    (pa.stream_disconnect)(s);
                    (pa.stream_unref)(s);
                }
            }
            if !self.ctx.is_null() {
                (pa.context_disconnect)(self.ctx);
                (pa.context_unref)(self.ctx);
            }
            (pa.mainloop_unlock)(self.ml);
            (pa.mainloop_stop)(self.ml);
            (pa.mainloop_free)(self.ml);
        }
    }
}

// --- WebRTC's audio device without X11 ---

/// Loads the stand-in libX11 (src/x11-standin.c) that sits next to this
/// library, once, before WebRTC's audio device starts: its soname is
/// libX11.so.6, so LiveKit's lazy X11 stub, which aborts the process when it
/// cannot load libX11.so.6, gets it from glibc as already loaded. No stand-in
/// there (a desktop build, the tests): nothing, a real libX11 serves.
pub(crate) fn load_x11_standin() {
    static DONE: std::sync::Once = std::sync::Once::new();
    DONE.call_once(|| {
        // SAFETY: dladdr on a function of this library, dlopen of a path;
        // the handle is kept for the process's life.
        unsafe {
            let mut info: libc::Dl_info = std::mem::zeroed();
            if libc::dladdr(load_x11_standin as *const c_void, &mut info) == 0 || info.dli_fname.is_null() {
                tracing::warn!("rtc: own library path unknown, no X11 stand-in");
                return;
            }
            let own = std::ffi::CStr::from_ptr(info.dli_fname).to_string_lossy().into_owned();
            let Some(dir) = std::path::Path::new(&own).parent() else { return };
            let path = dir.join("librustrx-x11-standin.so");
            if !path.exists() {
                return;
            }
            let c = CString::new(path.to_string_lossy().as_bytes()).unwrap_or_default();
            if libc::dlopen(c.as_ptr(), libc::RTLD_NOW | libc::RTLD_GLOBAL).is_null() {
                tracing::warn!("rtc: the X11 stand-in did not load");
            } else {
                tracing::info!("rtc: X11 stand-in loaded");
            }
        }
    });
}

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
    conn: Arc<Conn>,
    threads: Vec<JoinHandle<()>>,
}

impl CallAudio {
    /// Opens the streams. The microphone's cleaned 10 ms frames go to `mic`;
    /// what `voices` holds is played.
    pub(crate) fn start(voices: Voices, mic: tokio::sync::mpsc::Sender<Vec<i16>>) -> Result<Self> {
        let conn = Arc::new(Conn::open()?);
        let apm = Arc::new(Mutex::new(AudioProcessingModule::new(true, true, true, true)));
        let _ = apm.lock().unwrap().set_stream_delay_ms(ECHO_DELAY_MS);
        let stop = Arc::new(AtomicBool::new(false));
        let play = {
            let (conn, apm, stop) = (conn.clone(), apm.clone(), stop.clone());
            std::thread::Builder::new().name("rtc-play".into()).spawn(move || play_loop(&conn, &voices, &apm, &stop))?
        };
        let rec = {
            let (conn, stop) = (conn.clone(), stop.clone());
            std::thread::Builder::new().name("rtc-mic".into()).spawn(move || mic_loop(&conn, &apm, &mic, &stop))?
        };
        tracing::info!("call audio: streams open (role phone)");
        Ok(Self { stop, conn, threads: vec![play, rec] })
    }
}

impl Drop for CallAudio {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Release);
        self.conn.lock();
        self.conn.signal();
        self.conn.unlock();
        for t in self.threads.drain(..) {
            let _ = t.join();
        }
        tracing::info!("call audio: streams closed");
    }
}

/// Writes 10 ms of the mixed voices each time PulseAudio has room for them.
fn play_loop(conn: &Conn, voices: &Voices, apm: &Mutex<AudioProcessingModule>, stop: &AtomicBool) {
    let pa = &conn.pa;
    let mut frame = [0i16; FRAME];
    let (mut frames, mut short, mut longest) = (0u32, 0u32, 0usize);
    conn.lock();
    while !stop.load(Ordering::Acquire) {
        // SAFETY: the stream is used under the mainloop lock.
        let room = unsafe { (pa.stream_writable_size)(conn.play) };
        if room == usize::MAX || room < FRAME * 2 {
            conn.wait();
            continue;
        }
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
        let _ = apm.lock().unwrap().process_reverse_stream(&mut frame, RATE as i32, 1);
        // SAFETY: as above; libpulse copies the data (no free callback).
        unsafe {
            (pa.stream_write)(conn.play, frame.as_ptr().cast(), FRAME * 2, ptr::null_mut(), 0, PA_SEEK_RELATIVE);
        }
    }
    conn.unlock();
}

/// Reads the microphone, 10 ms at a time through the echo canceller.
fn mic_loop(conn: &Conn, apm: &Mutex<AudioProcessingModule>, mic: &tokio::sync::mpsc::Sender<Vec<i16>>, stop: &AtomicBool) {
    let pa = &conn.pa;
    let mut pending: Vec<i16> = Vec::with_capacity(FRAME * 4);
    conn.lock();
    while !stop.load(Ordering::Acquire) {
        // SAFETY: the stream is used under the mainloop lock.
        let n = unsafe { (pa.stream_readable_size)(conn.rec) };
        if n == 0 || n == usize::MAX {
            conn.wait();
            continue;
        }
        let mut data: *const c_void = ptr::null();
        let mut len = 0usize;
        // SAFETY: peek hands out a fragment valid until the drop below.
        unsafe {
            if (pa.stream_peek)(conn.rec, &mut data, &mut len) < 0 {
                break;
            }
            if len > 0 {
                if data.is_null() {
                    // a hole in the recording: as much silence
                    pending.extend(std::iter::repeat(0).take(len / 2));
                } else {
                    pending.extend_from_slice(std::slice::from_raw_parts(data.cast::<i16>(), len / 2));
                }
                (pa.stream_drop)(conn.rec);
            }
        }
        conn.unlock();
        while pending.len() >= FRAME {
            let mut frame: Vec<i16> = pending.drain(..FRAME).collect();
            let _ = apm.lock().unwrap().process_stream(&mut frame, RATE as i32, 1);
            // a full queue (the call side stalled) drops the frame
            if mic.try_send(frame).is_err() {
                MIC_DROPPED.fetch_add(1, Ordering::Relaxed);
            }
        }
        conn.lock();
    }
    conn.unlock();
}

#[cfg(test)]
mod tests {
    use super::*;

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
