// SPDX-License-Identifier: GPL-3.0-or-later
//! Rustrx core: matrix-rust-sdk behind a C ABI small enough to call from a
//! Qt 5.6 application. Commands go in as JSON, events come back as JSON
//! through one callback, which fires on tokio worker threads; the caller
//! hops to its own thread before touching UI state.
//!
//!   rustrx_start(data_dir, callback, ctx)  once per account
//!   rustrx_command("{\"cmd\": ..., ...}")   any thread, returns at once
//!
//! Every account's core runs on the one tokio runtime of the process,
//! made by the first rustrx_start and stopped by rustrx_shutdown.
//!
//! Replies are events (`"ev"`), never return values, so the UI stays
//! asynchronous throughout.

// the SDK's async fns nest deeply; the Send proof for the sync task overflows the default
#![recursion_limit = "256"]

mod consts;
mod core;
mod lognoise;
mod protocol;
mod redact;
mod serialize;
#[cfg(test)]
mod testutil;

use std::ffi::{c_char, c_void, CStr, CString};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, OnceLock};

pub type EventCallback = extern "C" fn(ctx: *mut c_void, json: *const c_char);

/// The caller's context pointer, carried into tokio tasks. The caller keeps
/// it valid for the life of the process (the core is never torn down).
struct Ctx(*mut c_void);
unsafe impl Send for Ctx {}
unsafe impl Sync for Ctx {}

pub(crate) struct Emitter {
    cb: EventCallback,
    ctx: Ctx,
}

/// Cleared by rustrx_stop: the callback's receiver is going away, no event
/// may reach it any more (tokio tasks run on until rustrx_shutdown).
static LIVE: AtomicBool = AtomicBool::new(true);

impl Emitter {
    pub(crate) fn emit(&self, value: serde_json::Value) {
        if !LIVE.load(Ordering::Acquire) {
            return;
        }
        // perf: the big events' size, their serialising and the UI's parse
        // (never "log": its line would come back here)
        let perf = tracing::enabled!(target: "rustrx::perf", tracing::Level::DEBUG)
            && matches!(value["ev"].as_str(), Some("timeline" | "thread_timeline" | "rooms" | "image_packs" | "members"));
        let t = perf.then(std::time::Instant::now);
        // serde escapes a NUL in a string as \u0000, so the text has none
        // and needs no scan for one (CString::new scanned and copied it)
        if let Ok(bytes) = serde_json::to_vec(&value) {
            let s = unsafe { CString::from_vec_unchecked(bytes) };
            let ser = t.map(|t| t.elapsed());
            (self.cb)(self.ctx.0, s.as_ptr());
            if let (Some(t), Some(ser)) = (t, ser) {
                // a list's length, or the items a delta carries (an object by id)
                let n = ["items", "rooms", "packs", "members"]
                    .iter()
                    .find_map(|k| value[*k].as_array().map(Vec::len).or_else(|| value[*k].as_object().map(|o| o.len())))
                    .unwrap_or(0);
                tracing::debug!(target: "rustrx::perf", ev = value["ev"].as_str().unwrap_or(""), n,
                                bytes = s.as_bytes().len(), ser_us = ser.as_micros() as u64,
                                callback_us = (t.elapsed() - ser).as_micros() as u64, "emit");
            }
        }
    }
}

/// Stop delivering events. Called by the UI before its receiver is destroyed.
#[no_mangle]
pub extern "C" fn rustrx_stop() {
    LIVE.store(false, Ordering::Release);
}

/// Stop syncing and let go of the stores, waiting at most `timeout_ms`.
/// Called before the process gives up its bus name, which is the only lock
/// on the store: the next Rustrx opens it as soon as the name is gone.
#[no_mangle]
pub extern "C" fn rustrx_shutdown(timeout_ms: u32) {
    QUITTING.store(true, Ordering::Release);
    // a panic cannot leave an extern "C" fn: caught, the process ends normally
    // every account's core at once, each on a thread of its own: all of
    // them within the one limit
    let done = std::panic::catch_unwind(|| {
        let limit = std::time::Duration::from_millis(timeout_ms.into());
        let runtime = RUNTIME.lock().unwrap_or_else(|e| e.into_inner()).take();
        shutdown_all(cores(), runtime, limit);
    });
    if done.is_err() {
        eprintln!("rustrx: shutdown panicked");
    }
}

/// Every core's stop at once, each on a thread of its own, within the
/// limit less a reserve; then the shared runtime stops with what is left,
/// so no task outlives the shutdown. A second call finds the cores stopped
/// and no runtime.
fn shutdown_all(cores: Vec<&'static core::Core>, runtime: Option<tokio::runtime::Runtime>, limit: std::time::Duration) {
    let start = std::time::Instant::now();
    let reserve = (limit / 5).min(consts::SHUTDOWN_RUNTIME_RESERVE);
    let each = limit.saturating_sub(reserve);
    let stops: Vec<_> = cores.into_iter().map(|core| std::thread::spawn(move || core.shutdown(each))).collect();
    for stop in stops {
        let _ = stop.join();
    }
    if let Some(runtime) = runtime {
        // tasks still running are dropped at their next wait, blocking ones
        // are not waited for longer
        runtime.shutdown_timeout(limit.saturating_sub(start.elapsed()));
    }
}

/// The process's runtime, shared by every account's core: made by the
/// first rustrx_start, taken and stopped by rustrx_shutdown. `HANDLE` stays
/// after that, so a start after the shutdown is refused, not given a
/// runtime that no longer runs.
static RUNTIME: std::sync::Mutex<Option<tokio::runtime::Runtime>> = std::sync::Mutex::new(None);
static HANDLE: OnceLock<tokio::runtime::Handle> = OnceLock::new();

/// The shared runtime's handle; made on the first call. None when it could
/// not be made, or after the shutdown took it.
fn shared_runtime() -> Option<tokio::runtime::Handle> {
    let mut slot = RUNTIME.lock().unwrap_or_else(|e| e.into_inner());
    if let Some(handle) = HANDLE.get() {
        return slot.is_some().then(|| handle.clone());
    }
    let rt = tokio::runtime::Builder::new_multi_thread()
        .worker_threads(consts::WORKER_THREADS)
        .max_blocking_threads(consts::MAX_BLOCKING_THREADS)
        .thread_keep_alive(consts::BLOCKING_KEEP_ALIVE)
        .thread_name("rustrx")
        .enable_all()
        .build()
        .ok()?;
    let handle = HANDLE.get_or_init(|| rt.handle().clone()).clone();
    *slot = Some(rt);
    Some(handle)
}

/// One core per account, in the order they were started; a core lives as
/// long as the process (its number is its index here).
static CORES: std::sync::Mutex<Vec<&'static core::Core>> = std::sync::Mutex::new(Vec::new());

fn cores() -> Vec<&'static core::Core> {
    CORES.lock().map(|c| c.clone()).unwrap_or_default()
}

fn core_at(index: i32) -> Option<&'static core::Core> {
    let index = usize::try_from(index).ok()?;
    CORES.lock().ok()?.get(index).copied()
}

/// Collects formatted log lines and emits each as `{"ev":"log",...}`.
#[derive(Default)]
struct LogWriter(Vec<u8>);

impl std::io::Write for LogWriter {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        self.0.extend_from_slice(buf);
        while let Some(pos) = self.0.iter().position(|&b| b == b'\n') {
            let line: Vec<u8> = self.0.drain(..=pos).collect();
            let text = String::from_utf8_lossy(&line);
            let text = text.trim_end();
            if is_expected_token_expiry(text)
                || is_expected_missing_account_data(text)
                || is_other_devices_keys(text)
                || (QUITTING.load(Ordering::Acquire) && is_expected_at_quit(text))
            {
                continue;
            }
            // what servers and serde echo stays out of the log (redact.rs)
            let text = redact::redact(text);
            // the process's one log, through the first account's core
            if let Some(core) = core_at(0) {
                core.emit(serde_json::json!({"ev": "log", "line": text}));
            } else {
                eprintln!("{text}");
            }
        }
        Ok(buf.len())
    }
    fn flush(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

/// An access token from an account service runs out every few minutes; the
/// SDK logs the server's 401 as an ERROR and then refreshes the token, which
/// "tokens refreshed" records (a failed refresh is logged on its own). The
/// expected 401 lines only filled the log, about 250 a day per phone.
fn is_expected_token_expiry(line: &str) -> bool {
    line.contains("matrix_sdk::http_client") && line.contains("UnknownToken")
}

/// Set when rustrx_shutdown begins: what the SDK says about its tasks
/// ending from then on is the quit itself.
static QUITTING: AtomicBool = AtomicBool::new(false);

/// The SDK's tasks for the room list's latest events and the redecryptor
/// say "stopped", "channel closed" and "lagged" when the client goes at a
/// quit: two to three lines at every quit of the app and the stand-in,
/// nothing Rustrx can act on. Before the quit the same lines stay.
fn is_expected_at_quit(line: &str) -> bool {
    line.contains("matrix_sdk::latest_events:")
        || (line.contains("matrix_sdk::event_cache::redecryptor:") && line.contains("room key stream lagged"))
}

/// Another person's device whose published keys do not fit (or do not
/// parse) is skipped by the SDK, with a warning that names that person and
/// device: hundreds a day in large rooms, nothing Rustrx can act on. Other
/// warnings of the same module (cross-signing keys, a failed store update)
/// stay.
fn is_other_devices_keys(line: &str) -> bool {
    line.contains("matrix_sdk_crypto::identities::manager:")
        && (line.contains("Mismatch in the device keys payload") || line.contains("Device keys failed to deserialize"))
}

/// The tracing filter without RUSTRX_LOG: the SDK and the other crates at
/// warn, Rustrx's own lines at info (its debug! lines only with RUSTRX_LOG
/// or, for rustrx::perf, the perf flag).
// native calls: the MatrixRTC libraries and LiveKit at warn like the rest
// (review 12: their info lines come through tracing-log and carry member
// ids); rtc.rs logs the steps worth keeping itself, without ids
pub(crate) const DEFAULT_LOG: &str = "warn,rustrx=info,matrix_sdk_crypto::backups=error";

/// The process's log: the filter's rules, the noise limit and the fmt
/// layer writing through `writer` (rustrx_start's LogWriter, a buffer in
/// the tests).
pub(crate) fn log_subscriber<W>(rules: &str, limit: lognoise::NoiseLimit, writer: W) -> impl tracing::Subscriber + Send + Sync
where
    W: for<'a> tracing_subscriber::fmt::MakeWriter<'a> + Send + Sync + 'static,
{
    use tracing_subscriber::layer::SubscriberExt;
    tracing_subscriber::fmt()
        .with_env_filter(tracing_subscriber::EnvFilter::new(rules))
        .with_ansi(false)
        .without_time()
        .with_writer(writer)
        .finish()
        .with(limit)
}

/// Account data that is not there yet is answered with a 404, which the SDK
/// logs as an ERROR before it hands back "none": the custom emoji packs ask
/// for theirs (packs.rs), and none is the usual answer. Only the reads in
/// this span are left out of the log (fmt names it before the SDK's
/// target), so another 404 stays, whatever the server's wording.
pub(crate) fn missing_ok_span() -> tracing::Span {
    tracing::info_span!("account_data_missing_ok")
}

fn is_expected_missing_account_data(line: &str) -> bool {
    line.contains("account_data_missing_ok")
        && line.contains("matrix_sdk::http_client")
        && line.contains("status_code: 404")
}

/// The key for the local store from sailfish-secrets (the app sets it before
/// rustrx_start; none when sailfish-secrets is missing or failed). Kept
/// for the process's life; a second key handed in is wiped when refused.
static STORE_KEY: OnceLock<zeroize::Zeroizing<String>> = OnceLock::new();

pub(crate) fn store_key() -> Option<&'static str> {
    STORE_KEY.get().map(|k| k.as_str()).filter(|k| !k.is_empty())
}

/// Restricted mode (0.9.7, MSC4153; Settings > Privacy): one switch for the
/// whole app, kept in the app's private settings file and handed in by the
/// app before rustrx_start, in every process (the app, the stand-in, a push
/// wake), so the first client is built with it. Off until set; changed
/// while running by "set_restricted_mode", which rebuilds the clients.
static RESTRICTED: AtomicBool = AtomicBool::new(false);

pub(crate) fn restricted() -> bool {
    RESTRICTED.load(Ordering::Acquire)
}

pub(crate) fn set_restricted(on: bool) {
    RESTRICTED.store(on, Ordering::Release);
}

/// Restricted mode on (non-zero) or off (0); call before rustrx_start.
/// Returns 0.
#[no_mangle]
pub extern "C" fn rustrx_set_restricted(on: i32) -> i32 {
    set_restricted(on != 0);
    0
}

/// Set the store key; call before rustrx_start, or later, before the
/// "restore" command, when the key came late (Secrets' prompt answered on a
/// second try). Returns 0, or 1 when it was set already, 2 on a bad argument.
#[no_mangle]
pub extern "C" fn rustrx_set_store_key(key: *const c_char) -> i32 {
    if key.is_null() {
        return 2;
    }
    let Ok(key) = unsafe { std::ffi::CStr::from_ptr(key) }.to_str() else { return 2 };
    if STORE_KEY.set(zeroize::Zeroizing::new(key.to_owned())).is_err() {
        return 1;
    }
    0
}

#[no_mangle]
pub extern "C" fn rustrx_version() -> *const c_char {
    static VERSION: OnceLock<CString> = OnceLock::new();
    VERSION.get_or_init(|| CString::new(env!("CARGO_PKG_VERSION")).unwrap()).as_ptr()
}

/// Start a core on its account's data folder (the session, the store and
/// cached media). Returns its number (0 for the first, then 1, 2, ...), or
/// below 0: -2 no folder, -3 no runtime (not made, or after the shutdown).
#[no_mangle]
pub extern "C" fn rustrx_start(data_dir: *const c_char, cb: EventCallback, ctx: *mut c_void) -> i32 {
    if data_dir.is_null() {
        return -2;
    }
    let dir = unsafe { CStr::from_ptr(data_dir) }.to_string_lossy().into_owned();
    // The sandbox drops stderr, so log lines travel as events and the UI
    // hands them to the journal. Once per process.
    // RUSTRX_PERF=1 (set by the app for its perf-log flag too): the perf: lines
    let perf = if std::env::var("RUSTRX_PERF").as_deref() == Ok("1") { ",rustrx::perf=debug" } else { "" };
    let rules = std::env::var("RUSTRX_LOG").unwrap_or_else(|_| DEFAULT_LOG.into());
    // the SDK's undecryptable-event warnings, a few a minute and a count (lognoise.rs)
    let sink: lognoise::Sink = Arc::new(|line: &str| {
        let _ = std::io::Write::write_all(&mut LogWriter::default(), format!("{line}\n").as_bytes());
    });
    let limit = lognoise::NoiseLimit::new(sink, Arc::new(std::time::Instant::now), true);
    // try_init, as fmt's did: also the log crate's lines (tracing-log)
    let _ = tracing_subscriber::util::SubscriberInitExt::try_init(log_subscriber(&format!("{rules}{perf}"), limit, || LogWriter::default()));
    // the first account's start makes the runtime, the others share it
    let Some(rt) = shared_runtime() else { return -3 };
    // a panicking task would otherwise vanish: into the debug log, and to
    // stderr (the journal), which also reaches it when the Qt loop that
    // writes the debug log has ended (a panic at exit was invisible there)
    let full = std::env::var_os("RUSTRX_LOG").is_some();
    std::panic::set_hook(Box::new(move |info| {
        let payload = info.payload().downcast_ref::<&str>().copied()
            .or_else(|| info.payload().downcast_ref::<String>().map(String::as_str))
            .unwrap_or("");
        let line = panic_line(info.location().map(|l| (l.file(), l.line())), payload, full);
        eprintln!("rustrx: panic: {line}");
        tracing::error!("panic: {line}");
    }));
    let core: &'static core::Core = Box::leak(Box::new(core::Core::new(rt, None, dir.into(), Emitter { cb, ctx: Ctx(ctx) })));
    let index = {
        let Ok(mut all) = CORES.lock() else { return -3 };
        all.push(core);
        all.len() as i32 - 1
    };
    core.boot();
    index
}

/// Queue one command for the first account. Returns 0, 2 for unparsable
/// JSON, 4 before start.
#[no_mangle]
pub extern "C" fn rustrx_command(json: *const c_char) -> i32 {
    rustrx_command_to(0, json)
}

/// Queue one command for the account `index` (rustrx_start's number).
/// Returns 0, 2 for unparsable JSON, 4 for no such core.
#[no_mangle]
pub extern "C" fn rustrx_command_to(index: i32, json: *const c_char) -> i32 {
    let Some(core) = core_at(index) else { return 4 };
    if json.is_null() {
        return 2;
    }
    command(core, unsafe { CStr::from_ptr(json) })
}

/// Reads a QR code in a greyscale picture (`width` x `height` bytes, one
/// per pixel, rows `stride` bytes apart) into `out`: its length, 0 for no
/// code, -1 for bad arguments, -2 for a code longer than `cap`. Needs no
/// core; the camera page calls it for each picture it takes.
#[no_mangle]
pub extern "C" fn rustrx_decode_qr(grey: *const u8, width: i32, height: i32, stride: i32, out: *mut u8, cap: i32) -> i32 {
    if grey.is_null() || out.is_null() || width <= 0 || height <= 0 || stride < width || cap <= 0 {
        return -1;
    }
    let (w, h, stride) = (width as usize, height as usize, stride as usize);
    let pixels = unsafe { std::slice::from_raw_parts(grey, stride * (h - 1) + w) };
    match decode_qr_caught(pixels, w, h, stride, decode_qr) {
        None => 0,
        Some(data) if data.len() > cap as usize => -2,
        Some(data) => {
            unsafe { std::ptr::copy_nonoverlapping(data.as_ptr(), out, data.len()) };
            data.len() as i32
        }
    }
}

/// A panic's log line: where, and the message cut to PANIC_TEXT_CHARS (a
/// message can quote a value, e.g. an `expect` with input in it; audit
/// FFI-8). The whole message only when RUSTRX_LOG is set, as for tests.
/// Cut by characters: a byte slice inside one would panic in the hook.
const PANIC_TEXT_CHARS: usize = 40;
fn panic_line(location: Option<(&str, u32)>, payload: &str, full: bool) -> String {
    let at = location.map(|(file, line)| format!("at {file}:{line}")).unwrap_or_else(|| "at ?".into());
    if full || payload.chars().count() <= PANIC_TEXT_CHARS {
        return format!("{at}: {payload}");
    }
    let cut: String = payload.chars().take(PANIC_TEXT_CHARS).collect();
    format!("{at}: {cut}[cut]")
}

/// The decoder under catch_unwind: rqrr 0.11 asserts on a near-degenerate
/// perspective, which some noisy frames give (3 in 280 000 in the 0.8.4
/// audit), and a panic cannot leave an extern "C" fn (the app would
/// abort). Such a frame reads as no code; the scanner takes the next one.
/// rqrr keeps no state between calls, so nothing is left half-changed.
fn decode_qr_caught(
    pixels: &[u8],
    w: usize,
    h: usize,
    stride: usize,
    decode: fn(&[u8], usize, usize, usize) -> Option<Vec<u8>>,
) -> Option<Vec<u8>> {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| decode(pixels, w, h, stride))).unwrap_or(None)
}

/// The bytes of the first QR code that decodes, as they are (a login code
/// is binary, not text).
fn decode_qr(pixels: &[u8], w: usize, h: usize, stride: usize) -> Option<Vec<u8>> {
    let mut image = rqrr::PreparedImage::prepare_from_greyscale(w, h, |x, y| pixels[y * stride + x]);
    image.detect_grids().into_iter().find_map(|grid| {
        let mut data = Vec::new();
        grid.decode_to(&mut data).ok().map(|_| data)
    })
}

/// rustrx_command past its pointer checks; apart so tests reach it without
/// the process-wide core.
fn command(core: &'static core::Core, json: &CStr) -> i32 {
    let text = json.to_string_lossy();
    match serde_json::from_str::<serde_json::Value>(&text) {
        Ok(value) => {
            core.dispatch(value);
            0
        }
        Err(_) => 2,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Only the SDK's 401 for an expired token is left out of the log; other
    /// errors, a 503 among them, stay. Planted-bug: match "401" alone.
    #[test]
    fn only_expected_token_expiry_is_hidden() {
        let expiry = "ERROR matrix_sdk::http_client: Error while sending request: Api(Server(MatrixError(Error { status_code: 401, body: Standard(StandardErrorBody { kind: UnknownToken(UnknownTokenErrorData { soft_logout: false }), message: \"Token is not active\" }) })))";
        assert!(is_expected_token_expiry(expiry));
        let unavailable = "ERROR matrix_sdk::http_client: Error while sending request: Api(Server(MatrixError(Error { status_code: 503, body: Standard(StandardErrorBody { kind: Unknown, message: \"Unable to introspect the access token\" }) })))";
        assert!(!is_expected_token_expiry(unavailable));
        assert!(!is_expected_token_expiry("WARN rustrx::core::session: token refresh failed: UnknownToken"));
    }

    /// Only the warning about another person's device keys is left out;
    /// a cross-signing mismatch from the same module stays. Planted-bug:
    /// match the module alone.
    #[test]
    fn only_other_devices_keys_are_hidden() {
        let mismatch = "WARN matrix_sdk_crypto::identities::manager: Mismatch in the device keys payload user_id=\"@a:b\" device_id=\"D\"";
        let unparsable = "WARN matrix_sdk_crypto::identities::manager: Device keys failed to deserialize user_id=\"@a:b\"";
        let cross = "WARN matrix_sdk_crypto::identities::manager: User ID mismatch in one of the cross signing keys user_id=\"@a:b\"";
        assert!(is_other_devices_keys(mismatch));
        assert!(is_other_devices_keys(unparsable));
        assert!(!is_other_devices_keys(cross));
        assert!(!is_other_devices_keys("WARN rustrx::core: Mismatch in the device keys payload"));
    }

    /// At a quit only the SDK's task-end lines go; a failed redecryption
    /// stays, and the filter is not applied before the quit (LogWriter).
    /// Planted-bug: match the redecryptor's module alone.
    #[test]
    fn only_task_ends_are_hidden_at_quit() {
        assert!(is_expected_at_quit("WARN matrix_sdk::latest_events: `listen_to_updates_task` has stopped"));
        assert!(is_expected_at_quit("WARN matrix_sdk::latest_events: `room_info_updates` channel has been closed"));
        assert!(is_expected_at_quit("WARN matrix_sdk::event_cache::redecryptor: The room key stream lagged, reporting the lag to our listeners"));
        assert!(!is_expected_at_quit("WARN matrix_sdk::event_cache::redecryptor: Failed to redecrypt an event despite receiving a room key"));
        assert!(!is_expected_at_quit("WARN rustrx::core::sync: sync ended"));
    }

    /// A missing account data read in its span is left out, as the log's
    /// format writes it; a 404 outside the span, and a 503 inside it, stay.
    /// Planted-bugs: match the 404 alone, or the span name alone; rename
    /// the span without the filter.
    #[test]
    fn only_expected_missing_account_data_is_hidden() {
        use std::sync::{Arc, Mutex};
        #[derive(Clone, Default)]
        struct Buf(Arc<Mutex<Vec<u8>>>);
        impl std::io::Write for Buf {
            fn write(&mut self, b: &[u8]) -> std::io::Result<usize> {
                self.0.lock().unwrap().extend_from_slice(b);
                Ok(b.len())
            }
            fn flush(&mut self) -> std::io::Result<()> {
                Ok(())
            }
        }
        let buf = Buf::default();
        let out = buf.clone();
        // as rustrx_start sets it up
        let subscriber = tracing_subscriber::fmt()
            .with_env_filter(tracing_subscriber::EnvFilter::new(DEFAULT_LOG))
            .with_ansi(false)
            .without_time()
            .with_writer(move || out.clone())
            .finish();
        let missing = "Error while sending request: Api(Server(MatrixError(Error { status_code: 404, body: Standard(StandardErrorBody { kind: NotFound, message: \"Account data not found\" }) })))";
        let busy = "Error while sending request: Api(Server(MatrixError(Error { status_code: 503, body: Standard(StandardErrorBody { kind: Unknown, message: \"busy\" }) })))";
        tracing::subscriber::with_default(subscriber, || {
            missing_ok_span().in_scope(|| {
                tracing::error!(target: "matrix_sdk::http_client", "{missing}");
                tracing::error!(target: "matrix_sdk::http_client", "{busy}");
            });
            tracing::error!(target: "matrix_sdk::http_client", "{missing}");
        });
        let text = String::from_utf8(buf.0.lock().unwrap().clone()).unwrap();
        let lines: Vec<&str> = text.lines().collect();
        assert_eq!(lines.len(), 3, "{text}");
        assert!(is_expected_missing_account_data(lines[0]), "{}", lines[0]);
        assert!(!is_expected_missing_account_data(lines[1]), "{}", lines[1]);
        assert!(!is_expected_missing_account_data(lines[2]), "{}", lines[2]);
    }

    /// A binary code, drawn as the login page draws one, reads back byte
    /// for byte: the scanner and the QR login speak the same bytes.
    #[test]
    fn qr_reads_back() {
        let data: Vec<u8> = (0..=255u8).chain(b"MATRIX".iter().copied()).collect();
        let code = qrcode::QrCode::new(&data).unwrap();
        let (n, cell, quiet) = (code.width(), 4, 16);
        let side = n * cell + 2 * quiet;
        let colors = code.to_colors();
        let pixels: Vec<u8> = (0..side * side)
            .map(|i| {
                let (x, y) = (i % side, i / side);
                if x < quiet || y < quiet || x >= quiet + n * cell || y >= quiet + n * cell {
                    return 255;
                }
                if colors[(y - quiet) / cell * n + (x - quiet) / cell] == qrcode::Color::Dark { 0 } else { 255 }
            })
            .collect();
        assert_eq!(decode_qr(&pixels, side, side, side), Some(data.clone()));
        let mut out = vec![0u8; 1024];
        let len = rustrx_decode_qr(pixels.as_ptr(), side as i32, side as i32, side as i32, out.as_mut_ptr(), out.len() as i32);
        assert_eq!(&out[..len as usize], &data[..]);
        assert_eq!(rustrx_decode_qr(pixels.as_ptr(), side as i32, side as i32, side as i32, out.as_mut_ptr(), 4), -2);
        assert_eq!(decode_qr(&vec![255; 100 * 100], 100, 100, 100), None);
    }

    /// A frame on which rqrr 0.11.0 fails its assertion in
    /// `Perspective::map` (from the 0.8.4 audit's noise harness, seed 1
    /// iteration 6041: a 31 px code with pixel noise, cut to 28x25) reads
    /// as no code, through the C function as the camera page calls it.
    /// Planted-bug: call `decode_qr` in `rustrx_decode_qr` without
    /// `decode_qr_caught`: the test run aborts.
    #[test]
    fn a_panic_line_names_the_place_and_cuts_the_text() {
        // a short message as it is
        assert_eq!(panic_line(Some(("src/a.rs", 7)), "boom", false), "at src/a.rs:7: boom");
        // a long one cut by characters, a multibyte one included (a byte
        // slice there would panic inside the hook)
        let long = "ä".repeat(50) + "secret";
        let line = panic_line(Some(("src/a.rs", 7)), &long, false);
        assert_eq!(line, format!("at src/a.rs:7: {}[cut]", "ä".repeat(40)));
        assert!(!line.contains("secret"));
        // RUSTRX_LOG set: the whole message
        assert!(panic_line(None, &long, true).ends_with("secret"));
        assert_eq!(panic_line(None, "", false), "at ?: ");
    }

    #[test]
    fn a_frame_that_panics_the_decoder_is_no_code() {
        let frame = include_bytes!("testdata/qr-assert-frame.bin");
        let (w, h, stride) = (28, 25, 31);
        assert_eq!(frame.len(), stride * (h - 1) + w);
        assert!(std::panic::catch_unwind(|| decode_qr(frame, w, h, stride)).is_err(), "rqrr no longer panics on this frame");
        let mut out = vec![0u8; 1024];
        let got = rustrx_decode_qr(frame.as_ptr(), w as i32, h as i32, stride as i32, out.as_mut_ptr(), out.len() as i32);
        assert_eq!(got, 0);
        // any panic of the decoder, not only this one
        assert_eq!(decode_qr_caught(&[], 0, 0, 0, |_, _, _, _| panic!("decoder")), None);
    }
    use serde_json::{json, Value};
    use std::sync::Mutex;
    use std::time::{Duration, Instant};

    type Sink = Mutex<Vec<String>>;

    /// The test's callback. It must not panic: a panic cannot unwind out of
    /// an extern "C" fn, it aborts the whole test run.
    extern "C" fn collect(ctx: *mut c_void, json: *const c_char) {
        let sink = unsafe { &*(ctx as *const Sink) };
        let text = unsafe { CStr::from_ptr(json) }.to_string_lossy().into_owned();
        if let Ok(mut events) = sink.lock() {
            events.push(text);
        }
    }

    /// A core of the test's own, never logged in, its events collected. Not
    /// the process-wide CORE: tests run in parallel and in any order.
    fn test_core() -> (&'static core::Core, &'static Sink) {
        test_core_in(std::env::temp_dir().join("rustrx-tests-never-written"))
    }

    /// A QR login starts from an empty store: a device left by a failed
    /// attempt made the next one fail ("the account in the store doesn't
    /// match", jp26), but a store kept for a relogin stays and the QR login
    /// is refused. Planted-bug: drop the remove_dir_all in
    /// fresh_store_for_qr.
    #[test]
    fn qr_login_starts_from_an_empty_store() {
        let dir = crate::testutil::test_path("qr-store");
        std::fs::create_dir_all(dir.join("store")).unwrap();
        std::fs::write(dir.join("store").join("matrix-sdk-crypto.sqlite3"), b"left by an earlier attempt").unwrap();
        let (core, _) = test_core_in(dir.clone());
        core.fresh_store_for_qr().unwrap();
        assert!(!dir.join("store").exists() || std::fs::read_dir(dir.join("store")).unwrap().next().is_none());

        std::fs::create_dir_all(dir.join("store")).unwrap();
        std::fs::write(dir.join("store").join("matrix-sdk-crypto.sqlite3"), b"kept for a relogin").unwrap();
        std::fs::write(dir.join("relogin.json"), b"{}").unwrap();
        assert!(core.fresh_store_for_qr().is_err());
        assert!(dir.join("store").join("matrix-sdk-crypto.sqlite3").exists());
        std::fs::remove_dir_all(&dir).ok();
    }

    /// A logged-in client waits REQUEST_TIMEOUT for a request without its
    /// own config (keys/claim, keys/query); a server check keeps the SDK's.
    #[test]
    fn only_session_clients_wait_longer() {
        let dir = crate::testutil::test_dir("timeout");
        let rt = tokio::runtime::Builder::new_multi_thread().worker_threads(1).enable_all().build().unwrap();
        let sink: &'static Sink = Box::leak(Box::new(Mutex::new(Vec::new())));
        let emitter = Emitter { cb: collect, ctx: Ctx(sink as *const Sink as *mut c_void) };
        let core: &'static core::Core = Box::leak(Box::new(core::Core::new(rt.handle().clone(), None, dir.clone(), emitter)));
        let timeout = |with_store| {
            rt.block_on(async {
                let client = core.build_client_with("http://127.0.0.1:9", with_store, Some(false)).await.unwrap();
                format!("{:?}", client.request_config())
            })
        };
        let session = timeout(true);
        let probe = timeout(false);
        assert!(session.contains(&format!("{:?}", consts::REQUEST_TIMEOUT)), "{session}");
        assert!(probe.contains("30s"), "{probe}");
        std::fs::remove_dir_all(&dir).ok();
    }

    fn test_core_in(dir: std::path::PathBuf) -> (&'static core::Core, &'static Sink) {
        let sink: &'static Sink = Box::leak(Box::new(Mutex::new(Vec::new())));
        let rt = tokio::runtime::Builder::new_multi_thread().worker_threads(1).enable_all().build().unwrap();
        let emitter = Emitter { cb: collect, ctx: Ctx(sink as *const Sink as *mut c_void) };
        (Box::leak(Box::new(core::Core::new(rt.handle().clone(), Some(rt), dir, emitter))), sink)
    }

    /// A core on a runtime it does not own, as every core of the app is.
    fn test_core_on(rt: &tokio::runtime::Runtime) -> (&'static core::Core, &'static Sink) {
        let sink: &'static Sink = Box::leak(Box::new(Mutex::new(Vec::new())));
        let emitter = Emitter { cb: collect, ctx: Ctx(sink as *const Sink as *mut c_void) };
        let dir = std::env::temp_dir().join("rustrx-tests-never-written");
        (Box::leak(Box::new(core::Core::new(rt.handle().clone(), None, dir, emitter))), sink)
    }

    /// The rooms' ring switches go to the store and back: a room first seen
    /// with two members keeps ringing at five, one seen with forty stays
    /// quiet at one, an unknown count keeps nothing, the user's choice
    /// stays, and another core on the same store (another process) reads
    /// them all. Planted-bug: room_rings deciding from the count each time.
    /// Planted-bug: ring_set kept in memory only.
    #[test]
    fn ring_switches_are_kept() {
        let rt = tokio::runtime::Builder::new_multi_thread().worker_threads(1).enable_all().build().unwrap();
        let (core, _) = test_core_on(&rt);
        let (other, _) = test_core_on(&rt);
        rt.block_on(async {
            let client = matrix_sdk::Client::builder().homeserver_url("http://127.0.0.1:9").build().await.unwrap();
            assert!(core.room_rings(&client, "!two:x", 2).await);
            assert!(core.room_rings(&client, "!two:x", 5).await);
            assert!(!core.room_rings(&client, "!big:x", 40).await);
            assert!(!core.room_rings(&client, "!big:x", 1).await);
            // not known yet: 0.8.4's rule for now, nothing kept
            assert!(core.room_rings(&client, "!new:x", 0).await);
            assert!(!core.room_rings(&client, "!new:x", 9).await);
            core.ring_set(&client, "!two:x", false).await.unwrap();
            core.ring_set(&client, "!big:x", true).await.unwrap();
            assert!(!core.room_rings(&client, "!two:x", 2).await);
            assert!(other.room_rings(&client, "!big:x", 40).await);
            assert!(!other.room_rings(&client, "!two:x", 1).await);
            assert!(!other.room_rings(&client, "!new:x", 1).await);
        });
    }

    /// A homeserver of a few answers for the send queue's tests: /sync
    /// gives one joined room without encryption, an upload is refused as
    /// tchncs.de refused a file of 35 bytes (500, "Body too small or not
    /// provided"), a message send is taken; each sent body is noted.
    async fn refusing_server() -> (String, std::sync::Arc<Mutex<Vec<String>>>, std::sync::Arc<std::sync::atomic::AtomicUsize>) {
        use tokio::io::{AsyncReadExt, AsyncWriteExt};
        let listener = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
        let url = format!("http://{}", listener.local_addr().unwrap());
        let sent: std::sync::Arc<Mutex<Vec<String>>> = Default::default();
        let noted = sent.clone();
        let uploads: std::sync::Arc<std::sync::atomic::AtomicUsize> = Default::default();
        let counted = uploads.clone();
        tokio::spawn(async move {
            loop {
                let Ok((mut sock, _)) = listener.accept().await else { break };
                let noted = noted.clone();
                let counted = counted.clone();
                tokio::spawn(async move {
                    let mut buf = Vec::new();
                    let mut chunk = [0u8; 4096];
                    let head_end = loop {
                        let Ok(n) = sock.read(&mut chunk).await else { return };
                        if n == 0 {
                            return;
                        }
                        buf.extend_from_slice(&chunk[..n]);
                        if let Some(i) = buf.windows(4).position(|w| w == b"\r\n\r\n") {
                            break i + 4;
                        }
                    };
                    let head = String::from_utf8_lossy(&buf[..head_end]).to_string();
                    let length = head
                        .lines()
                        .find_map(|l| l.to_ascii_lowercase().strip_prefix("content-length:").map(|v| v.trim().parse::<usize>().unwrap_or(0)))
                        .unwrap_or(0);
                    while buf.len() < head_end + length {
                        let Ok(n) = sock.read(&mut chunk).await else { return };
                        if n == 0 {
                            break;
                        }
                        buf.extend_from_slice(&chunk[..n]);
                    }
                    let line = head.lines().next().unwrap_or_default().to_owned();
                    let path = line.split_whitespace().nth(1).unwrap_or_default().to_owned();
                    let (status, body) = if path.starts_with("/_matrix/client/versions") {
                        ("200 OK", json!({"versions": ["v1.11"]}))
                    } else if path.contains("/sync") {
                        let ev = |kind: &str, key: &str, content: Value, id: &str| {
                            json!({"type": kind, "state_key": key, "sender": "@me:x", "content": content, "event_id": id, "origin_server_ts": 1})
                        };
                        ("200 OK", json!({"next_batch": "s1", "rooms": {"join": {"!r:x": {
                            "state": {"events": [
                                ev("m.room.create", "", json!({"creator": "@me:x", "room_version": "10"}), "$c"),
                                ev("m.room.member", "@me:x", json!({"membership": "join"}), "$m"),
                            ]},
                            "timeline": {"events": [], "limited": false}}}}}))
                    } else if path.contains("/media/config") || path.contains("/media/v3/config") {
                        ("200 OK", json!({"m.upload.size": 50_000_000}))
                    } else if path.contains("/upload") && !path.contains("/keys/") {
                        counted.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
                        ("500 Internal Server Error", json!({"errcode": "M_UNKNOWN", "error": "Body too small or not provided"}))
                    } else if path.contains("/send/") {
                        noted.lock().unwrap().push(String::from_utf8_lossy(&buf[head_end..]).to_string());
                        ("200 OK", json!({"event_id": format!("$sent{}", noted.lock().unwrap().len())}))
                    } else if path.contains("/keys/upload") {
                        ("200 OK", json!({"one_time_key_counts": {}}))
                    } else {
                        ("404 Not Found", json!({"errcode": "M_NOT_FOUND", "error": "not here"}))
                    };
                    let body = body.to_string();
                    let reply = format!("HTTP/1.1 {status}\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}", body.len());
                    sock.write_all(reply.as_bytes()).await.ok();
                    sock.shutdown().await.ok();
                });
            }
        });
        (url, sent, uploads)
    }

    /// A logged-in client of the refusing server, in its one joined room.
    async fn refused_room(url: &str) -> (matrix_sdk::Client, matrix_sdk::Room) {
        use matrix_sdk::authentication::matrix::MatrixSession;
        use matrix_sdk::{SessionMeta, SessionTokens};
        let client = matrix_sdk::Client::builder().homeserver_url(url).build().await.unwrap();
        let session = MatrixSession {
            meta: SessionMeta { user_id: "@me:x".try_into().unwrap(), device_id: "DEV".into() },
            tokens: SessionTokens { access_token: "t".to_owned(), refresh_token: None },
        };
        client.restore_session(session).await.unwrap();
        client.sync_once(matrix_sdk::config::SyncSettings::default()).await.unwrap();
        let room = client.get_room(matrix_sdk::ruma::room_id!("!r:x")).expect("joined");
        (client, room)
    }

    /// A file the server refuses holds back nothing sent after it: the
    /// text goes out, the file stays as not sent (its echo, the SDK's
    /// failure) for Send again or Discard. The room's queue keeps its
    /// order (it looks at its head only), so the file goes behind.
    /// Planted-bug: send_queue_watch without move_failed_media_back (the
    /// 0.9.3 queue, re-enabled every 30 s): the text never goes.
    #[test]
    fn a_refused_file_holds_back_nothing() {
        use matrix_sdk::ruma::events::room::message::RoomMessageEventContent;
        use matrix_sdk::send_queue::{LocalEchoContent, RoomSendQueueUpdate};
        let rt = tokio::runtime::Builder::new_multi_thread().worker_threads(2).enable_all().build().unwrap();
        let (core, _) = test_core_on(&rt);
        rt.block_on(async {
            let (url, sent, _) = refusing_server().await;
            let (client, room) = refused_room(&url).await;
            let mut updates = room.send_queue().subscribe().await.unwrap().1;
            tokio::spawn(core.send_queue_watch(client.clone()));
            room.send_queue()
                .send_attachment("tiny.txt", mime::TEXT_PLAIN, b"thirty-five bytes of a small file..".to_vec(),
                                 matrix_sdk::attachment::AttachmentConfig::new())
                .await
                .unwrap();
            room.send_queue().send(RoomMessageEventContent::text_plain("after the file").into()).await.unwrap();
            // the text goes out; then the file fails again, behind it
            let (mut text_sent, mut file_failed) = (false, false);
            let deadline = tokio::time::Instant::now() + Duration::from_secs(40);
            while !(text_sent && file_failed) {
                match tokio::time::timeout_at(deadline, updates.recv()).await {
                    Ok(Ok(RoomSendQueueUpdate::SentEvent { .. })) => text_sent = true,
                    Ok(Ok(RoomSendQueueUpdate::SendError { .. })) if text_sent => file_failed = true,
                    Ok(Ok(_)) => {}
                    Ok(Err(e)) => panic!("updates: {e}"),
                    Err(_) => panic!("text sent {text_sent}, file failed after it {file_failed}"),
                }
            }
            assert_eq!(sent.lock().unwrap().len(), 1);
            assert!(sent.lock().unwrap()[0].contains("after the file"));
            // the file is still there, as not sent, to send again or discard
            let echoes = client.send_queue().local_echoes().await.unwrap();
            let left = echoes.get(room.room_id()).expect("the file's echo");
            assert_eq!(left.len(), 1);
            let LocalEchoContent::Event { serialized_event, .. } = &left[0].content else { panic!("not an event") };
            let content = crate::serialize::raw_value(serialized_event.raw().0);
            assert_eq!(content["msgtype"], "m.file");
            assert_eq!(content["body"], "tiny.txt");
        });
    }

    /// Two refused files take no turns at the head: each is moved behind
    /// what waits once, and a file moved back does not count as waiting,
    /// so the uploads stop with both shown as not sent (the picture with
    /// its thumbnail); a text sent then still goes out.
    /// Planted-bug: move_failed_media_back moving whenever another echo
    /// is there (the two files swapped places, an upload each, for ever).
    #[test]
    fn two_refused_files_take_no_turns() {
        use matrix_sdk::attachment::{AttachmentConfig, Thumbnail};
        use matrix_sdk::ruma::events::room::message::RoomMessageEventContent;
        use matrix_sdk::send_queue::{LocalEchoContent, RoomSendQueueUpdate};
        use std::sync::atomic::Ordering;
        let rt = tokio::runtime::Builder::new_multi_thread().worker_threads(2).enable_all().build().unwrap();
        let (core, _) = test_core_on(&rt);
        rt.block_on(async {
            let (url, sent, uploads) = refusing_server().await;
            let (client, room) = refused_room(&url).await;
            let mut updates = room.send_queue().subscribe().await.unwrap().1;
            tokio::spawn(core.send_queue_watch(client.clone()));
            let mut picture = AttachmentConfig::new();
            picture.thumbnail = Some(Thumbnail {
                data: b"a thumbnail".to_vec(),
                content_type: mime::IMAGE_JPEG,
                height: 1u32.into(),
                width: 1u32.into(),
                size: 11u32.into(),
            });
            room.send_queue().send_attachment("p.png", mime::IMAGE_PNG, b"a picture".to_vec(), picture).await.unwrap();
            room.send_queue()
                .send_attachment("tiny.txt", mime::TEXT_PLAIN, b"a small file".to_vec(), AttachmentConfig::new())
                .await
                .unwrap();
            // both tried and refused; then no more uploads
            tokio::time::sleep(Duration::from_secs(10)).await;
            let settled = uploads.load(Ordering::SeqCst);
            tokio::time::sleep(Duration::from_secs(6)).await;
            assert_eq!(uploads.load(Ordering::SeqCst), settled, "the files kept taking turns");
            assert!(settled > 0);
            let echoes = client.send_queue().local_echoes().await.unwrap();
            let left = echoes.get(room.room_id()).expect("the files' echoes");
            assert_eq!(left.len(), 2);
            let contents: Vec<Value> = left
                .iter()
                .map(|e| match &e.content {
                    LocalEchoContent::Event { serialized_event, .. } => crate::serialize::raw_value(serialized_event.raw().0),
                    _ => panic!("not an event"),
                })
                .collect();
            let shown = contents.iter().find(|c| c["msgtype"] == "m.image").expect("the picture");
            assert!(shown["info"]["thumbnail_url"].as_str().is_some_and(|u| u.starts_with("mxc://send-queue.localhost/")), "{shown}");
            assert!(contents.iter().any(|c| c["msgtype"] == "m.file"));
            // a text now still goes out
            room.send_queue().send(RoomMessageEventContent::text_plain("after both").into()).await.unwrap();
            let deadline = tokio::time::Instant::now() + Duration::from_secs(30);
            loop {
                match tokio::time::timeout_at(deadline, updates.recv()).await {
                    Ok(Ok(RoomSendQueueUpdate::SentEvent { .. })) => break,
                    Ok(Ok(_)) => {}
                    Ok(Err(e)) => panic!("updates: {e}"),
                    Err(_) => panic!("the text after both files was not sent"),
                }
            }
            assert!(sent.lock().unwrap().iter().any(|b| b.contains("after both")));
        });
    }

    fn wait_for_event(sink: &Sink) -> Vec<Value> {
        let deadline = Instant::now() + Duration::from_secs(5);
        while sink.lock().unwrap().is_empty() && Instant::now() < deadline {
            std::thread::sleep(Duration::from_millis(10));
        }
        events(sink)
    }

    /// A custom emoji in the cache is answered from it by its name (no
    /// folder listing, no network: this core is not logged in), whatever
    /// type it was saved as.
    /// Planted-bug: leave "gif" out of PICTURE_EXTENSIONS: the cached gif is
    /// not found and the fetch fails with "not logged in".
    #[test]
    fn a_cached_emote_is_found_by_name() {
        let dir = crate::testutil::test_path("emote-test");
        let emotes = dir.join(consts::MEDIA_DIR).join(consts::EMOTE_DIR);
        std::fs::create_dir_all(&emotes).unwrap();
        let file = emotes.join(format!("{}.gif", crate::core::emote_stem("mxc://example.org/AbC123")));
        std::fs::write(&file, b"GIF89a").unwrap();
        let (core, sink) = test_core_in(dir.clone());
        assert_eq!(send(core, r#"{"cmd":"fetch_emote","mxc":"mxc://example.org/AbC123"}"#), 0);
        let got = wait_for_event(sink);
        assert_eq!(got, vec![json!({"ev": "emote", "mxc": "mxc://example.org/AbC123", "path": file.to_string_lossy()})]);
        std::fs::remove_dir_all(dir).ok();
    }

    fn events(sink: &Sink) -> Vec<Value> {
        sink.lock().unwrap().iter().map(|s| serde_json::from_str(s).expect("every event is JSON")).collect()
    }

    fn send(core: &'static core::Core, text: &str) -> i32 {
        command(core, &CString::new(text).unwrap())
    }

    /// Shutting down from a thread outside the runtime, as Qt's main thread
    /// calls it at the process's end, finishes instead of panicking.
    /// Planted-bug: `block_on(tokio::time::timeout(..))` (the timer made
    /// outside the runtime: "there is no reactor running"), as in 0.4.7 to
    /// 0.5.0, where every quit aborted.
    #[test]
    fn shutdown_outside_the_runtime_finishes() {
        let (core, _sink) = test_core();
        let done = std::thread::spawn(move || core.shutdown(Duration::from_millis(500))).join();
        assert!(done.is_ok(), "shutdown panicked");
    }

    /// The shutdown aborts a running command, stops the runtime (no task
    /// outlives it into the process's exit), and stays in its budget; a
    /// command after it does not run.
    /// Planted-bugs: drop the `t.abort()` loop in `shutdown` (the command,
    /// mark_read waiting 22 s between retries, is awaited until the
    /// timeout: too slow); put the runtime back instead of stopping it
    /// (`*self.runtime.lock().unwrap() = runtime`: the sleeping task still
    /// holds its sentinel).
    #[test]
    fn shutdown_aborts_commands_and_stops_the_runtime() {
        let (core, sink) = test_core();
        // "not logged in", retried after 2, 5 and 15 s: a long command
        assert_eq!(send(core, r#"{"cmd":"mark_read","room_id":"!a:b"}"#), 0);
        let sentinel = std::sync::Arc::new(());
        let held = sentinel.clone();
        core.runtime_handle().spawn(async move {
            tokio::time::sleep(Duration::from_secs(60)).await;
            drop(held);
        });
        std::thread::sleep(Duration::from_millis(200));
        let started = Instant::now();
        let done = std::thread::spawn(move || core.shutdown(Duration::from_secs(3))).join();
        assert!(done.is_ok(), "shutdown panicked");
        assert!(started.elapsed() < Duration::from_secs(1), "took {:?}", started.elapsed());
        assert_eq!(std::sync::Arc::strong_count(&sentinel), 1, "a task outlived the runtime");
        assert!(events(sink).is_empty(), "{:?}", events(sink));
        assert_eq!(send(core, r#"{"cmd":"open_room","room_id":"!a:b"}"#), 0);
        std::thread::sleep(Duration::from_millis(300));
        assert!(events(sink).is_empty(), "a command ran after the shutdown: {:?}", events(sink));
        // a second shutdown has nothing left to do and returns
        core.shutdown(Duration::from_millis(100));
    }

    /// Two accounts' cores on one runtime they do not own: the shared stop
    /// aborts both cores' running commands, stops the runtime last (a task
    /// spawned on it outlives neither), stays in its budget, and both cores
    /// refuse commands afterwards. A second stop has nothing left to do.
    /// Planted-bugs: in `shutdown_all`, leave out the runtime's
    /// `shutdown_timeout` (the sentinel is still held); in `Core::shutdown`,
    /// return early when the core owns no runtime, as before the shared
    /// runtime (the cores are not stopped).
    #[test]
    fn the_shared_runtime_stops_after_every_core() {
        let rt = tokio::runtime::Builder::new_multi_thread().worker_threads(2).enable_all().build().unwrap();
        let (a, sink_a) = test_core_on(&rt);
        let (b, sink_b) = test_core_on(&rt);
        for core in [a, b] {
            assert_eq!(send(core, r#"{"cmd":"mark_read","room_id":"!a:b"}"#), 0);
        }
        let sentinel = std::sync::Arc::new(());
        let held = sentinel.clone();
        rt.spawn(async move {
            tokio::time::sleep(Duration::from_secs(60)).await;
            drop(held);
        });
        std::thread::sleep(Duration::from_millis(200));
        let started = Instant::now();
        let done = std::thread::spawn(move || shutdown_all(vec![a, b], Some(rt), Duration::from_secs(3))).join();
        assert!(done.is_ok(), "shutdown panicked");
        assert!(started.elapsed() < Duration::from_secs(1), "took {:?}", started.elapsed());
        assert_eq!(std::sync::Arc::strong_count(&sentinel), 1, "a task outlived the shared runtime");
        for (core, sink) in [(a, sink_a), (b, sink_b)] {
            assert!(core.is_stopped(), "a core was not stopped");
            assert!(events(sink).is_empty(), "{:?}", events(sink));
            assert_eq!(send(core, r#"{"cmd":"open_room","room_id":"!a:b"}"#), 0);
        }
        std::thread::sleep(Duration::from_millis(300));
        assert!(events(sink_a).is_empty() && events(sink_b).is_empty(), "a command ran after the shutdown");
        shutdown_all(vec![a, b], None, Duration::from_millis(100));
    }

    /// The rooms held at shutdown: a timeline made again moves its room to
    /// the newest, a room and a thread in it are two entries, and only the
    /// newest TIMELINE_ROOMS_KEPT stay.
    /// Planted-bug: in `note_timeline`, pop the newest (`pop_back`) when
    /// over the cap: the room just opened is the one left out.
    #[test]
    fn the_newest_timeline_rooms_are_kept() {
        use matrix_sdk::ruma::{EventId, RoomId};
        let (core, _) = test_core();
        let room = |i: usize| RoomId::parse(format!("!r{i}:example.org")).unwrap();
        let root = EventId::parse("$root:example.org").unwrap();
        core.note_timeline(&room(0), None);
        core.note_timeline(&room(0), Some(&root));
        // full: the two of room 0 and six more
        for i in 1..consts::TIMELINE_ROOMS_KEPT - 1 {
            core.note_timeline(&room(i), None);
        }
        // again: newest, not twice
        core.note_timeline(&room(0), None);
        let kept = core.timeline_rooms();
        assert_eq!(kept.len(), consts::TIMELINE_ROOMS_KEPT);
        assert_eq!(kept.last().unwrap(), &(room(0), None));
        assert_eq!(kept.first().unwrap(), &(room(0), Some(root.clone())));
        core.note_timeline(&room(99), None);
        let kept = core.timeline_rooms();
        assert_eq!(kept.len(), consts::TIMELINE_ROOMS_KEPT);
        assert!(!kept.contains(&(room(0), Some(root))), "the oldest stayed");
        assert_eq!(kept.last().unwrap(), &(room(99), None));
    }

    /// While a login runs, a second one of any kind is refused at once
    /// with login_error (before any network), and the guard is let go.
    /// Planted-bug: in `login_or_refuse`, drop the emit (the second login
    /// ends silently: no event) or return a guard anyway (`begin_login`
    /// always Some: the second login goes on to the network).
    #[test]
    fn a_second_login_is_refused() {
        let (core, sink) = test_core();
        let first = core.begin_login().expect("no login runs yet");
        assert!(core.begin_login().is_none());
        let logins = [
            r#"{"cmd":"login_password","user":"@a:example.invalid","password":"x"}"#,
            r#"{"cmd":"login_sso","homeserver":"example.invalid"}"#,
            r#"{"cmd":"login_oauth","homeserver":"example.invalid"}"#,
            r#"{"cmd":"login_qr","homeserver":"example.invalid"}"#,
        ];
        for login in logins {
            sink.lock().unwrap().clear();
            assert_eq!(send(core, login), 0);
            let deadline = Instant::now() + Duration::from_secs(5);
            while sink.lock().unwrap().is_empty() && Instant::now() < deadline {
                std::thread::sleep(Duration::from_millis(10));
            }
            let got = events(sink);
            assert_eq!(got, vec![json!({"ev": "login_error", "message": "another login is still running"})], "{login}");
        }
        drop(first);
        assert!(core.begin_login().is_some(), "the guard was not let go");
    }

    /// A homeserver over plain http away from the phone and the home
    /// network is refused by the server check and by a login, with the
    /// reason the UI words (audit NET-3); nothing is sent to it. 203.0.113.1
    /// is a documentation address: nothing answers there, and where it is
    /// black-holed (GitHub's runner) a client built first waited past the
    /// minute, so the typed address is refused before the build.
    /// Planted-bug: drop the `refuse_insecure_typed` line before the build in
    /// `probe_server` or `login_password` (here the build fails fast and the
    /// check after it still answers; on a black-holed network it times out).
    #[test]
    fn plain_http_servers_are_refused() {
        let (core, sink) = test_core();
        let cases = [
            (r#"{"cmd":"probe_server","homeserver":"http://203.0.113.1:9"}"#, "error"),
            (r#"{"cmd":"login_password","user":"@a:example.invalid","password":"x","homeserver":"http://203.0.113.1:9"}"#, "login_error"),
        ];
        for (cmd, ev) in cases {
            sink.lock().unwrap().clear();
            assert_eq!(send(core, cmd), 0);
            let deadline = Instant::now() + Duration::from_secs(60);
            let got = loop {
                if let Some(e) = events(sink).into_iter().find(|e| e["ev"] == ev) {
                    break e;
                }
                assert!(Instant::now() < deadline, "no {ev}: {:?}", events(sink));
                std::thread::sleep(Duration::from_millis(20));
            };
            assert_eq!(got["reason"], "insecure_http", "{cmd}: {got}");
            assert_eq!(got["server"], "203.0.113.1", "{cmd}: {got}");
        }
    }

    /// Before rustrx_start every command, even a null pointer, is refused
    /// with 4 and nothing panics (no test here starts the global core).
    /// Planted-bug: check `json.is_null()` before `core_at`.
    #[test]
    fn commands_before_start_are_refused() {
        let c = CString::new(r#"{"cmd":"logout"}"#).unwrap();
        assert_eq!(rustrx_command(c.as_ptr()), 4);
        assert_eq!(rustrx_command(std::ptr::null()), 4);
        assert_eq!(rustrx_command_to(3, c.as_ptr()), 4);
        assert_eq!(rustrx_command_to(-1, c.as_ptr()), 4);
    }

    /// Two accounts in one process: each core starts on its own folder,
    /// says "ready" to its own receiver only, and a command for one is
    /// answered by that one alone.
    /// Planted-bug: give the second core the first one's receiver (its
    /// events then land in the first sink and the counts differ).
    #[test]
    fn two_accounts_keep_apart() {
        let base = crate::testutil::test_path("two-accounts");
        let (a, sink_a) = test_core_in(base.join("a"));
        let (b, sink_b) = test_core_in(base.join("accounts").join("1"));
        a.boot();
        b.boot();
        let ready = |sink: &Sink| {
            let deadline = Instant::now() + Duration::from_secs(10);
            loop {
                let n = events(sink).iter().filter(|e| e["ev"] == "ready").count();
                if n > 0 || Instant::now() > deadline {
                    return n;
                }
                std::thread::sleep(Duration::from_millis(20));
            }
        };
        assert_eq!(ready(sink_a), 1);
        assert_eq!(ready(sink_b), 1);
        assert!(base.join("a").join(consts::MEDIA_DIR).is_dir() && base.join("accounts/1").join(consts::MEDIA_DIR).is_dir());
        let before_a = events(sink_a).len();
        assert_eq!(send(b, r#"{"cmd":"open_room","room_id":"!nowhere:example.org"}"#), 0);
        let deadline = Instant::now() + Duration::from_secs(5);
        while !events(sink_b).iter().any(|e| e["ev"] == "error") && Instant::now() < deadline {
            std::thread::sleep(Duration::from_millis(20));
        }
        assert!(events(sink_b).iter().any(|e| e["ev"] == "error"), "{:?}", events(sink_b));
        std::thread::sleep(Duration::from_millis(200));
        assert_eq!(events(sink_a).len(), before_a, "{:?}", events(sink_a));
        assert_eq!(events(sink_a).iter().filter(|e| e["ev"] == "ready").count(), 1);
        std::fs::remove_dir_all(base).ok();
    }

    /// Text that is not JSON is answered with 2 and no event; deep nesting
    /// hits serde_json's recursion limit instead of the stack's.
    /// Planted-bug: answer `Err(_) => 0` in `command`.
    #[test]
    fn not_json_is_refused_with_2() {
        let (core, sink) = test_core();
        let deep = format!("{}{}", "[".repeat(100_000), "]".repeat(100_000));
        let deep_object = format!("{}1{}", r#"{"a":"#.repeat(50_000), "}".repeat(50_000));
        let cases = [
            "", " ", "{", r#"{"cmd":"#, r#"{"cmd":"logout""#, "nul", "logout",
            r#"{"cmd":"logout"} trailing"#, r#"{'cmd':'logout'}"#, r#"{"cmd":"lo\qout"}"#,
            r#"{"cmd":"\ud800"}"#, &deep, &deep_object,
        ];
        for case in cases {
            assert_eq!(send(core, case), 2, "{}", &case[..case.len().min(60)]);
        }
        // bytes that are not UTF-8 become U+FFFD, and that is no JSON either
        let bad = CStr::from_bytes_with_nul(b"\xff\xfe{\0").unwrap();
        assert_eq!(command(core, bad), 2);
        assert!(events(sink).is_empty());
    }

    /// JSON that is no command: refused before anything runs, with one
    /// error event at once (no task, no wait) naming the cmd and serde's
    /// reason.
    /// Planted-bug: in `Core::dispatch`, `return` on a parse error without
    /// `self.error`.
    #[test]
    fn bad_commands_give_an_error_event_at_once() {
        let (core, sink) = test_core();
        let long = "z".repeat(1 << 20);
        let long_cmd = json!({"cmd": long}).to_string();
        let cases: [(&str, &str, &str); 9] = [
            ("{}", "", "missing field `cmd`"),
            ("[]", "", ""),
            (r#"{"cmd":5}"#, "", "invalid type"),
            (r#"{"cmd":"nope"}"#, "nope", "unknown variant `nope`"),
            (r#"{"cmd":"send_text","room_id":"!a:b"}"#, "send_text", "missing field `body`"),
            (r#"{"cmd":"paginate_back","room_id":"!a:b","count":70000}"#, "paginate_back", "70000"),
            (r#"{"cmd":"poll_vote","room_id":"!a:b","event_id":"$e","answers":[1]}"#, "poll_vote", "invalid type"),
            (r#"{"cmd":"knock_answer","room_id":"!a:b","user_id":"@u:b"}"#, "knock_answer", "missing field `accept`"),
            (&long_cmd, &long, "unknown variant"),
        ];
        for (text, cmd, reason) in cases {
            sink.lock().unwrap().clear();
            assert_eq!(send(core, text), 0);
            let got = events(sink);
            assert_eq!(got.len(), 1, "{}: {got:?}", &text[..text.len().min(60)]);
            assert_eq!(got[0]["ev"], "error");
            assert_eq!(got[0]["cmd"], cmd);
            let message = got[0]["message"].as_str().unwrap();
            assert!(message.contains(reason), "{message}");
        }
    }

    /// A NUL inside a command still yields its error event: the event is
    /// JSON, which escapes it, so the C string is not cut or dropped.
    /// Planted-bug: in `Emitter::emit`, hand on the text with the NUL raw
    /// (`value.to_string().replace("\\u0000", "\0").into_bytes()`): the C
    /// string ends at the NUL, the UI gets cut JSON (the test cannot parse it).
    #[test]
    fn nul_in_a_command_still_reaches_the_ui() {
        let (core, sink) = test_core();
        assert_eq!(send(core, r#"{"cmd":"log\u0000out"}"#), 0);
        let got = events(sink);
        assert_eq!(got.len(), 1, "{got:?}");
        assert_eq!(got[0]["cmd"], "log\u{0}out");
    }

    /// A well-formed command fails in its handler when nobody is logged in,
    /// and that error comes back from the task as an event.
    /// Planted-bug: in `Core::dispatch`, drop the handler's error
    /// (`let _ = self.handle(command).await;`).
    #[test]
    fn handler_errors_come_back_as_events() {
        let (core, sink) = test_core();
        assert_eq!(send(core, r#"{"cmd":"open_room","room_id":"!a:b"}"#), 0);
        let deadline = Instant::now() + Duration::from_secs(10);
        while sink.lock().unwrap().is_empty() && Instant::now() < deadline {
            std::thread::sleep(Duration::from_millis(10));
        }
        let got = events(sink);
        assert_eq!(got, vec![json!({"ev": "error", "cmd": "open_room", "message": "not logged in"})]);
    }

    /// Against matrix.org's account service, so ignored by default (run with
    /// `cargo test -- --ignored`): Rustrx registers itself, gets the page
    /// for the browser, and a cancel ends the wait with login_error. Nothing
    /// is logged in; the store goes into a temporary folder.
    /// Planted-bug: drop the cancel arm's notification (login_cancel then
    /// waits for the 10 minute timeout and this fails at its deadline).
    #[test]
    #[ignore = "network: matrix.org"]
    fn oauth_login_reaches_the_page_and_cancels() {
        let sink: &'static Sink = Box::leak(Box::new(Mutex::new(Vec::new())));
        let rt = tokio::runtime::Builder::new_multi_thread().worker_threads(2).enable_all().build().unwrap();
        let emitter = Emitter { cb: collect, ctx: Ctx(sink as *const Sink as *mut c_void) };
        let dir = crate::testutil::test_path("oauth-test");
        let core: &'static core::Core = Box::leak(Box::new(core::Core::new(rt.handle().clone(), Some(rt), dir.clone(), emitter)));
        assert_eq!(send(core, r#"{"cmd":"login_oauth","homeserver":"matrix.org"}"#), 0);
        let wait_for = |ev: &str| {
            let deadline = Instant::now() + Duration::from_secs(60);
            loop {
                if let Some(e) = events(sink).into_iter().find(|e| e["ev"] == ev) {
                    return e;
                }
                assert!(Instant::now() < deadline, "no {ev}: {:?}", events(sink));
                std::thread::sleep(Duration::from_millis(50));
            }
        };
        let page = wait_for("open_url");
        let url = page["url"].as_str().unwrap();
        assert!(url.starts_with("https://account.matrix.org/"), "{url}");
        assert!(url.contains("redirect_uri=http%3A%2F%2F127.0.0.1%3A"), "{url}");
        assert_eq!(send(core, r#"{"cmd":"login_cancel"}"#), 0);
        let error = wait_for("login_error");
        assert_eq!(error["message"], "login cancelled");
        std::fs::remove_dir_all(dir).ok();
    }
}
