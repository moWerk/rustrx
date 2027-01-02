// SPDX-License-Identifier: GPL-3.0-or-later
//! Two of the SDK's warnings repeat by the thousand: a room event without
//! its room key ("Can't find the room key"), tried again at every sync, at
//! every history load and by the event cache's redecryptor, and an olm
//! message that no session could decrypt. One phone logged about 2,500 of
//! the first in a few minutes and 56 a minute of the second in the
//! background, each a journal and debug log write with its event and
//! session ids (measured by lowxorx). Rustrx never decrypts itself, so it
//! cannot retry less; it logs less: the first `LIMIT` of each kind in a
//! minute in full, then one line per minute with how many more there were,
//! without ids. Every other line stays as it is.

use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use tracing::field::{Field, Visit};
use tracing::{Event, Level, Subscriber};
use tracing_subscriber::layer::{Context, Layer};

/// Lines of each kind logged in full per window.
pub(crate) const LIMIT: u32 = 3;
pub(crate) const WINDOW: Duration = Duration::from_secs(60);

/// The two warnings, by the target the SDK logs them under (its module)
/// and the start of their message (matrix-sdk-crypto 0.20.1:
/// machine/mod.rs `decrypt_room_event_inner`, with `MegolmError::MissingRoomKey`'s
/// text; olm/account.rs `decrypt_olm_message`). Other decryption failures
/// of the same modules (an unknown message index, a mismatched key) stay.
const KINDS: [(&str, &str, &str); 2] = [
    (
        "matrix_sdk_crypto::machine",
        "Failed to decrypt a room event: Can't find the room key",
        "undecryptable room events (no room key)",
    ),
    (
        "matrix_sdk_crypto::olm::account",
        "Failed to decrypt a non-pre-key message with all available sessions",
        "olm messages that no session could decrypt",
    ),
];

fn kind_of(target: &str, message: &str) -> Option<usize> {
    KINDS.iter().position(|(t, m, _)| target == *t && message.starts_with(m))
}

/// The summary line for `n` left out of kind `k`, as the log's format
/// writes a line (no time: the journal and the debug log add theirs).
pub(crate) fn summary(k: usize, n: u32) -> String {
    format!(" WARN rustrx::lognoise: decryption: {n} more {} in the last minute", KINDS[k].2)
}

/// One window: from the first line of either kind, `WINDOW` long.
#[derive(Default)]
struct Window {
    start: Option<Instant>,
    logged: [u32; 2],
    dropped: [u32; 2],
    /// a timer waits for this window's end
    timer: bool,
}

impl Window {
    /// A window that has run out ends: its summaries, and a fresh one.
    fn roll(&mut self, now: Instant) -> Vec<String> {
        match self.start {
            Some(start) if now.duration_since(start) >= WINDOW => {
                let out = (0..KINDS.len()).filter(|&k| self.dropped[k] > 0).map(|k| summary(k, self.dropped[k])).collect();
                *self = Window::default();
                out
            }
            _ => Vec::new(),
        }
    }
}

pub(crate) type Sink = Arc<dyn Fn(&str) + Send + Sync>;
pub(crate) type Clock = Arc<dyn Fn() -> Instant + Send + Sync>;

/// The layer over the log's subscriber (`log_subscriber` in lib.rs). It is
/// asked only about lines the filter let through; a line it refuses reaches
/// neither the journal nor the debug log. The summaries go to `sink`
/// (the log's writer), not through tracing again.
#[derive(Clone)]
pub(crate) struct NoiseLimit {
    window: Arc<Mutex<Window>>,
    sink: Sink,
    clock: Clock,
    /// a thread writes the summary at the window's end (the app); without
    /// it the summary waits for the next line (the tests, which call flush)
    timer: bool,
}

impl NoiseLimit {
    pub(crate) fn new(sink: Sink, clock: Clock, timer: bool) -> Self {
        NoiseLimit { window: Arc::default(), sink, clock, timer }
    }

    /// Writes the summaries of a window that has run out.
    pub(crate) fn flush(&self) {
        let now = (self.clock)();
        let out = self.window.lock().map(|mut w| w.roll(now)).unwrap_or_default();
        for line in out {
            (self.sink)(&line);
        }
    }

    /// Whether a line of kind `k` is logged; counts the ones that are not.
    fn admit(&self, k: usize) -> bool {
        let now = (self.clock)();
        let Ok(mut w) = self.window.lock() else { return true };
        let out = w.roll(now);
        let start = *w.start.get_or_insert(now);
        let pass = w.logged[k] < LIMIT;
        if pass {
            w.logged[k] += 1;
        } else {
            w.dropped[k] += 1;
        }
        let start_timer = !pass && self.timer && !w.timer;
        if start_timer {
            w.timer = true;
        }
        drop(w);
        for line in out {
            (self.sink)(&line);
        }
        if start_timer {
            // one sleeping thread per noisy minute, none while it is quiet
            let me = self.clone();
            let wait = (start + WINDOW).saturating_duration_since(now);
            let _ = std::thread::Builder::new().name("rustrx-lognoise".into()).spawn(move || {
                std::thread::sleep(wait);
                me.flush();
            });
        }
        pass
    }
}

/// The message of an event (its `message` field, formatted).
#[derive(Default)]
struct Message(String);

impl Visit for Message {
    fn record_str(&mut self, field: &Field, value: &str) {
        if field.name() == "message" {
            self.0 = value.to_owned();
        }
    }
    fn record_debug(&mut self, field: &Field, value: &dyn std::fmt::Debug) {
        if field.name() == "message" {
            self.0 = format!("{value:?}");
        }
    }
}

impl<S: Subscriber> Layer<S> for NoiseLimit {
    fn event_enabled(&self, event: &Event<'_>, _ctx: Context<'_, S>) -> bool {
        let meta = event.metadata();
        // the target first: the message is formatted only for the two modules
        if *meta.level() != Level::WARN || !KINDS.iter().any(|(t, _, _)| meta.target() == *t) {
            return true;
        }
        let mut message = Message::default();
        event.record(&mut message);
        match kind_of(meta.target(), &message.0) {
            Some(k) => self.admit(k),
            None => true,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const ROOM_KEY: &str = "Failed to decrypt a room event: Can't find the room key to decrypt the event, withheld code: None";
    const OLM: &str = "Failed to decrypt a non-pre-key message with all available sessions";

    /// The log's lines, as the writer gets them.
    #[derive(Clone)]
    struct Buf(Arc<Mutex<Vec<String>>>);
    impl Buf {
        fn push(&self, text: &str) {
            self.0.lock().unwrap().extend(text.lines().map(str::to_owned));
        }
    }
    impl std::io::Write for Buf {
        fn write(&mut self, b: &[u8]) -> std::io::Result<usize> {
            self.push(&String::from_utf8_lossy(b));
            Ok(b.len())
        }
        fn flush(&mut self) -> std::io::Result<()> {
            Ok(())
        }
    }

    /// A test clock, moved by hand.
    struct Time(Mutex<Instant>);
    impl Time {
        fn advance(&self, d: Duration) {
            *self.0.lock().unwrap() += d;
        }
    }

    /// The log as rustrx_start builds it (`crate::log_subscriber`), its
    /// lines into a buffer, the clock the test's.
    fn setup() -> (impl Subscriber + Send + Sync, NoiseLimit, Arc<Mutex<Vec<String>>>, Arc<Time>) {
        let lines: Arc<Mutex<Vec<String>>> = Arc::default();
        let time = Arc::new(Time(Mutex::new(Instant::now())));
        let t = time.clone();
        let buf = Buf(lines.clone());
        let sink: Sink = Arc::new(move |line: &str| buf.clone().push(line));
        let limit = NoiseLimit::new(sink, Arc::new(move || *t.0.lock().unwrap()), false);
        let out = Buf(lines.clone());
        let subscriber = crate::log_subscriber(crate::DEFAULT_LOG, limit.clone(), move || out.clone());
        (subscriber, limit, lines, time)
    }

    fn room_key_burst(n: usize) {
        for _ in 0..n {
            tracing::warn!(target: "matrix_sdk_crypto::machine", "{ROOM_KEY}");
        }
    }

    fn olm_burst(n: usize) {
        for _ in 0..n {
            tracing::warn!(target: "matrix_sdk_crypto::olm::account", errors_by_olm_session = "[..]", "{OLM}");
        }
    }

    fn count(lines: &Arc<Mutex<Vec<String>>>, needle: &str) -> usize {
        lines.lock().unwrap().iter().filter(|l| l.contains(needle)).count()
    }

    /// Of a burst of each kind the first LIMIT are logged in full, the
    /// rest not; each kind counts on its own. Planted-bug: the limit not
    /// applied (admit always true); one counter for both kinds.
    #[test]
    fn first_lines_pass_the_rest_are_dropped() {
        let (subscriber, _limit, lines, _time) = setup();
        tracing::subscriber::with_default(subscriber, || {
            room_key_burst(50);
            olm_burst(10);
        });
        assert_eq!(count(&lines, "Can't find the room key"), LIMIT as usize);
        assert_eq!(count(&lines, "non-pre-key message"), LIMIT as usize);
        assert_eq!(count(&lines, "decryption:"), 0, "no summary before the minute is out");
    }

    /// After the window the summary says how many were left out, per kind,
    /// once, without ids; then a new window logs LIMIT again. Planted-bug:
    /// no summary; the count off by the logged ones; no new window.
    #[test]
    fn summary_after_the_window() {
        let (subscriber, limit, lines, time) = setup();
        tracing::subscriber::with_default(subscriber, || {
            room_key_burst(50);
            olm_burst(10);
            time.advance(WINDOW - Duration::from_secs(1));
            limit.flush();
            assert_eq!(count(&lines, "decryption:"), 0, "the window is not out yet");
            time.advance(Duration::from_secs(1));
            limit.flush();
            limit.flush();
        });
        let all = lines.lock().unwrap().clone();
        let sums: Vec<&String> = all.iter().filter(|l| l.contains("decryption:")).collect();
        assert_eq!(sums.len(), 2, "{all:?}");
        assert!(sums[0].ends_with("WARN rustrx::lognoise: decryption: 47 more undecryptable room events (no room key) in the last minute"), "{}", sums[0]);
        assert!(sums[1].ends_with("decryption: 7 more olm messages that no session could decrypt in the last minute"), "{}", sums[1]);
        // the next minute starts afresh
        let (subscriber, limit, lines, time) = setup();
        tracing::subscriber::with_default(subscriber, || {
            room_key_burst(5);
            time.advance(WINDOW);
            room_key_burst(5);
            limit.flush();
        });
        assert_eq!(count(&lines, "Can't find the room key"), 2 * LIMIT as usize);
        // the first window's summary came with the next line, the second's is not out
        assert_eq!(count(&lines, "decryption: 2 more"), 1, "{:?}", lines.lock().unwrap());
    }

    /// A minute with no more than LIMIT of a kind has no summary.
    /// Planted-bug: a summary with 0.
    #[test]
    fn no_summary_when_nothing_was_dropped() {
        let (subscriber, limit, lines, time) = setup();
        tracing::subscriber::with_default(subscriber, || {
            room_key_burst(LIMIT as usize);
            time.advance(WINDOW);
            limit.flush();
        });
        assert_eq!(count(&lines, "decryption:"), 0, "{:?}", lines.lock().unwrap());
    }

    /// Other warnings stay, also of the same modules and the same words
    /// from another module, and the same text at another level.
    /// Planted-bug: match the target alone; match the message alone.
    #[test]
    fn other_lines_are_unaffected() {
        let (subscriber, _limit, lines, _time) = setup();
        tracing::subscriber::with_default(subscriber, || {
            room_key_burst(LIMIT as usize);
            for _ in 0..10 {
                tracing::warn!(target: "matrix_sdk_crypto::machine", "Failed to decrypt a room event: The message was encrypted with an unknown message index");
                tracing::warn!(target: "matrix_sdk::event_cache::redecryptor", "{ROOM_KEY}");
                tracing::warn!(target: "matrix_sdk_crypto::olm::account", "Failed to create a new Olm session from a pre-key message");
                tracing::warn!(target: "rustrx::core::sync", "sync ended");
            }
        });
        assert_eq!(count(&lines, "unknown message index"), 10);
        assert_eq!(count(&lines, "redecryptor"), 10);
        assert_eq!(count(&lines, "pre-key message"), 10);
        assert_eq!(count(&lines, "sync ended"), 10);
    }
}
