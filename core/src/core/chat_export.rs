// SPDX-License-Identifier: GPL-3.0-or-later
//! "Export chat" with the whole history (0.9.3 A2): the room paged back
//! from the server to its first message (or EXPORT_MAX_EVENTS), decrypted
//! as the timeline decrypts, written into a new folder in Documents as
//! plain text (the transcript's lines), a web page and JSON, with the
//! pictures and files beside them in `media/` when asked.
//! (part of `impl Core`, split out of core.rs; the items it uses live there)
//!
//! Memory stays small: each page of history goes into a private spool file
//! in the data folder as one JSON line per message (newest first, as it
//! comes), and the three files are written from it at the end, oldest
//! first, one line at a time. An edit is taken before its original (it is
//! newer) and kept until the original comes, as in the search. Nothing of
//! a message's text reaches the log.

use std::collections::{HashMap, HashSet};
use std::io::{BufRead, Seek, Write};
use std::sync::atomic::Ordering;

use matrix_sdk::room::MessagesOptions;

use super::*;

/// One page of history from the server.
pub(crate) const EXPORT_PAGE: u32 = 100;
/// At most this many events are read (a room of years in Matrix HQ would
/// page for an hour); the export then says it stopped there.
pub(crate) const EXPORT_MAX_EVENTS: usize = 200_000;
/// A file larger than this is named in the text but not saved.
pub(crate) const EXPORT_MEDIA_MAX_BYTES: u64 = 100 * 1024 * 1024;
/// All saved files together, at most.
pub(crate) const EXPORT_MEDIA_TOTAL_BYTES: u64 = 2 * 1024 * 1024 * 1024;
/// A page that failed is asked again this often, a little later each time.
const EXPORT_PAGE_TRIES: u32 = 3;
/// How many same-day exports of one chat get a folder of their own.
const EXPORT_FOLDERS: usize = 99;
/// A quoted reply's first line, at most this many characters.
const QUOTE_MAX: usize = 80;

/// One message of the export, as the spool keeps it.
#[derive(Serialize, Deserialize, Debug, Clone, PartialEq, Default)]
pub(crate) struct Line {
    pub id: String,
    pub ts: u64,
    pub sender: String,
    pub name: String,
    /// text, notice, emote, image, video, audio, file, sticker, location,
    /// poll, redacted, utd
    pub kind: String,
    pub body: String,
    /// the sender's file name (media)
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub fname: Option<String>,
    /// where the file went, relative to the export's folder
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub file: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub reply: Option<String>,
    #[serde(default)]
    pub edited: bool,
}

/// What one event of a page is for the export.
#[derive(Debug, PartialEq)]
pub(crate) enum Item {
    /// a message (its media not fetched yet)
    Message(Line),
    /// an edit of `target` by `sender`: its new text
    Edit { target: String, sender: String, ts: u64, body: String },
    /// anything else: state, reactions, calls
    Skip,
}

fn str_at<'a>(v: &'a Value, path: &[&str]) -> Option<&'a str> {
    let mut at = v;
    for p in path {
        at = at.get(p)?;
    }
    at.as_str()
}

/// An event's JSON as the export reads it (the sender's name comes later).
pub(crate) fn item_of(json: &str) -> Item {
    let Ok(v) = serde_json::from_str::<Value>(json) else { return Item::Skip };
    let (Some(kind), Some(id), Some(sender), Some(ts)) =
        (v["type"].as_str(), v["event_id"].as_str(), v["sender"].as_str(), v["origin_server_ts"].as_u64())
    else {
        return Item::Skip;
    };
    let line = |kind: &str, body: String| Line { id: id.to_owned(), ts, sender: sender.to_owned(), kind: kind.to_owned(), body, ..Line::default() };
    let content = &v["content"];
    let redacted = v["unsigned"]["redacted_because"].is_object();
    match kind {
        "m.room.encrypted" if redacted => Item::Message(line("redacted", String::new())),
        "m.room.encrypted" => Item::Message(line("utd", String::new())),
        "m.room.message" | "m.sticker" if redacted || content.as_object().is_none_or(|c| c.is_empty()) => {
            Item::Message(line("redacted", String::new()))
        }
        "m.sticker" => Item::Message(line("sticker", content["body"].as_str().unwrap_or_default().to_owned())),
        "m.room.message" => {
            if str_at(content, &["m.relates_to", "rel_type"]) == Some("m.replace") {
                let Some(target) = str_at(content, &["m.relates_to", "event_id"]) else { return Item::Skip };
                let body = str_at(content, &["m.new_content", "body"]).unwrap_or_default().to_owned();
                return Item::Edit { target: target.to_owned(), sender: sender.to_owned(), ts, body };
            }
            let msgtype = content["msgtype"].as_str().unwrap_or_default();
            let kind = match msgtype {
                "m.notice" => "notice",
                "m.emote" => "emote",
                "m.image" => "image",
                "m.video" => "video",
                "m.audio" => "audio",
                "m.file" => "file",
                "m.location" => "location",
                _ => "text",
            };
            let mut l = line(kind, content["body"].as_str().unwrap_or_default().to_owned());
            if is_media(kind) {
                l.fname = content["filename"].as_str().or(content["body"].as_str()).map(str::to_owned);
            }
            l.reply = str_at(content, &["m.relates_to", "m.in_reply_to", "event_id"]).map(str::to_owned);
            Item::Message(l)
        }
        "m.poll.start" | "org.matrix.msc3381.poll.start" => {
            let q = str_at(content, &["org.matrix.msc3381.poll.start", "question", "body"])
                .or_else(|| content["m.poll"]["question"]["m.text"][0]["body"].as_str())
                .or_else(|| content["org.matrix.msc3381.poll.start"]["question"]["org.matrix.msc1767.text"].as_str())
                .unwrap_or_default();
            Item::Message(line("poll", q.to_owned()))
        }
        _ => Item::Skip,
    }
}

pub(crate) fn is_media(kind: &str) -> bool {
    matches!(kind, "image" | "video" | "audio" | "file")
}

/// A page's items into messages, newest first as they came: each edit by
/// the message's own sender gives its newest text (an edit is kept until
/// its original comes; one by someone else is ignored, as in the timeline).
#[derive(Default)]
pub(crate) struct Edits {
    pending: HashMap<String, (String, u64, String)>,
}

impl Edits {
    pub(crate) fn take(&mut self, items: Vec<Item>) -> Vec<Line> {
        let mut out = Vec::new();
        for item in items {
            match item {
                Item::Edit { target, sender, ts, body } => {
                    if self.pending.get(&target).is_none_or(|(_, t, _)| ts >= *t) {
                        self.pending.insert(target, (sender, ts, body));
                    }
                }
                Item::Message(mut l) => {
                    if let Some((sender, _, body)) = self.pending.remove(&l.id) {
                        if sender == l.sender && l.kind != "redacted" {
                            l.body = body;
                            l.edited = true;
                        }
                    }
                    out.push(l);
                }
                Item::Skip => {}
            }
        }
        out
    }
}

/// Local date and time of a timestamp (ms): (year, month, day, hour, minute).
pub(crate) fn local_time(ts_ms: u64) -> (i32, u32, u32, u32, u32) {
    let t = (ts_ms / 1000) as libc::time_t;
    // SAFETY: localtime_r writes only into the tm it is given
    let mut tm: libc::tm = unsafe { std::mem::zeroed() };
    unsafe { libc::localtime_r(&t, &mut tm) };
    (tm.tm_year + 1900, (tm.tm_mon + 1) as u32, tm.tm_mday as u32, tm.tm_hour as u32, tm.tm_min as u32)
}

pub(crate) fn day_of(ts: u64) -> String {
    let (y, m, d, _, _) = local_time(ts);
    format!("{y:04}-{m:02}-{d:02}")
}

pub(crate) fn clock_of(ts: u64) -> String {
    let (_, _, _, h, mi) = local_time(ts);
    format!("{h:02}:{mi:02}")
}

/// Text for a web page: &, <, >, " and ' escaped, line breaks kept.
pub(crate) fn html_text(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for c in s.chars() {
        match c {
            '&' => out.push_str("&amp;"),
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            '"' => out.push_str("&quot;"),
            '\'' => out.push_str("&#39;"),
            '\n' => out.push_str("<br>"),
            c => out.push(c),
        }
    }
    out
}

/// A relative link to a saved file, every byte but [A-Za-z0-9._-/]
/// percent-encoded (a name may hold #, ?, spaces or quotes).
pub(crate) fn href(path: &str) -> String {
    let mut out = String::new();
    for b in path.bytes() {
        if b.is_ascii_alphanumeric() || matches!(b, b'.' | b'_' | b'-' | b'/') {
            out.push(b as char);
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

/// A saved file's name in `media/`: its number, then the sender's name for
/// it as a saved file's is cleaned (no folders, no control or invisible
/// characters), cut short; "file" when nothing is left.
pub(crate) fn media_name(n: usize, fname: Option<&str>) -> String {
    let clean = fname
        .map(|f| f.chars().take(CHAT_EXPORT_NAME_CHARS * 2).collect::<String>())
        .and_then(|f| super::timeline::export_name(&f))
        .unwrap_or_else(|| "file".to_owned());
    let clean = clean.trim_start_matches('.');
    format!("{n:04}-{}", if clean.is_empty() { "file" } else { clean })
}

/// The first line of a quoted message, kept short.
fn quote_of(l: &Line) -> String {
    let first = l.body.lines().next().unwrap_or_default();
    let short: String = first.chars().take(QUOTE_MAX).collect();
    if short.chars().count() < first.chars().count() { format!("{short}…") } else { short }
}

/// A message as the transcript's line ("[14:02] Anna: text"), the quote
/// of what it replies to before it.
pub(crate) fn text_line(l: &Line, quoted: Option<&(String, String)>) -> String {
    let head = format!("[{}] ", clock_of(l.ts));
    let name = &l.name;
    let mut t = match l.kind.as_str() {
        "emote" => format!("{head}* {name} {}", l.body),
        "redacted" => format!("{head}{name}: [removed]"),
        "utd" => format!("{head}{name}: [not decrypted]"),
        "poll" => format!("{head}{name}: [poll: {}]", l.body),
        k if is_media(k) || k == "sticker" => {
            let fname = l.fname.clone().unwrap_or_else(|| l.body.clone());
            let mut t = format!("{head}{name}: [{k}: {fname}]");
            if !l.body.is_empty() && l.body != fname {
                t.push(' ');
                t.push_str(&l.body);
            }
            t
        }
        _ => format!("{head}{name}: {}", l.body),
    };
    if let Some((who, first)) = quoted {
        t = format!("> {who}: {first}\n{t}");
    }
    t
}

/// The same message for the web page: everything escaped, a picture shown,
/// another file linked.
pub(crate) fn html_line(l: &Line, quoted: Option<&(String, String)>) -> String {
    let mut out = String::from("<div class=\"m\">");
    if let Some((who, first)) = quoted {
        out.push_str(&format!("<p class=\"q\">{}: {}</p>", html_text(who), html_text(first)));
    }
    let head = format!("<span class=\"t\">{}</span> <b>{}</b>", clock_of(l.ts), html_text(&l.name));
    let body = match l.kind.as_str() {
        "emote" => format!("<span class=\"t\">{}</span> * <b>{}</b> {}", clock_of(l.ts), html_text(&l.name), html_text(&l.body)),
        "redacted" => format!("{head}: <i>removed</i>"),
        "utd" => format!("{head}: <i>not decrypted</i>"),
        "poll" => format!("{head}: <i>poll:</i> {}", html_text(&l.body)),
        k if is_media(k) || k == "sticker" => {
            let fname = l.fname.clone().unwrap_or_else(|| l.body.clone());
            let caption = if !l.body.is_empty() && l.body != fname { format!("<br>{}", html_text(&l.body)) } else { String::new() };
            match (&l.file, k) {
                (Some(f), "image") => format!("{head}:<br><img src=\"{}\" alt=\"{}\">{caption}", href(f), html_text(&fname)),
                (Some(f), _) => format!("{head}: <a href=\"{}\">{}</a>{caption}", href(f), html_text(&fname)),
                (None, _) => format!("{head}: [{k}: {}]{caption}", html_text(&fname)),
            }
        }
        _ => format!("{head}: {}", html_text(&l.body)),
    };
    out.push_str(&format!("<p>{body}</p></div>\n"));
    out
}

pub(crate) fn html_head(room_name: &str) -> String {
    let title = html_text(room_name);
    format!(
        "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>{title}</title>\n\
         <style>body{{font-family:sans-serif;max-width:50em;margin:auto;padding:1em}}\
         h2{{font-size:1em;color:#777;text-align:center}}p{{margin:.2em 0}}.t{{color:#888}}\
         .q{{color:#777;border-left:3px solid #ccc;padding-left:.5em}}img{{max-width:100%}}</style>\n\
         </head><body>\n<h1>{title}</h1>\n"
    )
}

/// The JSON file's entry of a message.
pub(crate) fn json_entry(l: &Line) -> Value {
    let mut v = json!({"event_id": l.id, "ts": l.ts, "sender": l.sender, "sender_name": l.name,
                       "type": l.kind, "body": l.body});
    if let Some(f) = &l.fname {
        v["file_name"] = json!(f);
    }
    if let Some(f) = &l.file {
        v["file"] = json!(f);
    }
    if let Some(r) = &l.reply {
        v["reply_to"] = json!(r);
    }
    if l.edited {
        v["edited"] = json!(true);
    }
    v
}

/// A new folder under `dir`, the first of `names` not taken; only its owner
/// can read it.
pub(crate) fn new_folder(dir: &std::path::Path, names: &[String]) -> Result<PathBuf> {
    use std::os::unix::fs::{DirBuilderExt, PermissionsExt};
    std::fs::create_dir_all(dir)?;
    for name in names {
        let path = dir.join(name);
        match std::fs::DirBuilder::new().mode(0o700).create(&path) {
            Ok(()) => {
                std::fs::set_permissions(&path, std::fs::Permissions::from_mode(0o700)).ok();
                return Ok(path);
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(e.into()),
        }
    }
    Err(std::io::Error::from(std::io::ErrorKind::AlreadyExists).into())
}

/// A new file in a folder of the export's own, only for its owner.
fn new_file(path: &std::path::Path) -> Result<std::fs::File> {
    use std::os::unix::fs::OpenOptionsExt;
    Ok(std::fs::OpenOptions::new().write(true).create_new(true).mode(0o600).custom_flags(libc::O_NOFOLLOW).open(path)?)
}

/// The export's folder name: "rustrx-chat-<room>-<day>", as a single file's
/// name was, then `-2`, `-3`, ...
pub(crate) fn export_folder_names(room_name: &str, day: &str) -> Vec<String> {
    let day = super::account::export_day(day);
    let short: String = room_name.chars().take(CHAT_EXPORT_NAME_CHARS).collect();
    let mut name = String::from("rustrx-chat");
    if let Some(n) = super::timeline::export_name(&short).map(|n| n.replace(' ', "-")) {
        name.push('-');
        name.push_str(n.trim_start_matches('.'));
    }
    name.push('-');
    name.push_str(&day);
    std::iter::once(name.clone()).chain((2..=EXPORT_FOLDERS).map(|n| format!("{name}-{n}"))).collect()
}

/// The spool: one JSON line per message, newest first, and where each
/// begins, so the files can be written oldest first.
pub(crate) struct Spool {
    file: std::fs::File,
    at: u64,
    pub(crate) starts: Vec<u64>,
}

impl Spool {
    pub(crate) fn create(path: &std::path::Path) -> Result<Self> {
        std::fs::remove_file(path).ok();
        use std::os::unix::fs::OpenOptionsExt;
        // read back at the end: read and write, only for its owner
        let file = std::fs::OpenOptions::new().read(true).write(true).create_new(true).mode(0o600)
            .custom_flags(libc::O_NOFOLLOW).open(path)?;
        Ok(Spool { file, at: 0, starts: Vec::new() })
    }

    pub(crate) fn push(&mut self, l: &Line) -> Result<()> {
        let mut bytes = serde_json::to_vec(l)?;
        bytes.push(b'\n');
        self.file.write_all(&bytes)?;
        self.starts.push(self.at);
        self.at += bytes.len() as u64;
        Ok(())
    }

    /// The messages, oldest first, one at a time.
    pub(crate) fn oldest_first(&mut self, mut each: impl FnMut(Line) -> Result<()>) -> Result<()> {
        self.file.flush()?;
        let mut reader = std::io::BufReader::new(self.file.try_clone()?);
        let mut buf = String::new();
        for &start in self.starts.iter().rev() {
            reader.seek(std::io::SeekFrom::Start(start))?;
            buf.clear();
            reader.read_line(&mut buf)?;
            each(serde_json::from_str(buf.trim_end())?)?;
        }
        Ok(())
    }
}

/// The three files from the spool: chat.txt, chat.html and chat.json in
/// `folder`. A reply quotes its original when that is in the export (it is
/// older, so written before it).
pub(crate) fn write_files(folder: &std::path::Path, room_name: &str, spool: &mut Spool, replied: &HashSet<String>, complete: bool, oldest: u64) -> Result<()> {
    let mut txt = std::io::BufWriter::new(new_file(&folder.join("chat.txt"))?);
    let mut html = std::io::BufWriter::new(new_file(&folder.join("chat.html"))?);
    let mut js = std::io::BufWriter::new(new_file(&folder.join("chat.json"))?);
    html.write_all(html_head(room_name).as_bytes())?;
    if !complete && oldest > 0 {
        let note = format!("(The export stops at {}: the messages before it are not in it.)", day_of(oldest));
        writeln!(txt, "{note}")?;
        writeln!(html, "<p class=\"t\">{}</p>", html_text(&note))?;
    }
    js.write_all(b"[\n")?;
    let mut quotes: HashMap<String, (String, String)> = HashMap::new();
    let mut day = String::new();
    let mut first = true;
    spool.oldest_first(|l| {
        let d = day_of(l.ts);
        if d != day {
            writeln!(txt, "--- {d} ---")?;
            writeln!(html, "<h2>{d}</h2>")?;
            day = d;
        }
        let quoted = l.reply.as_ref().and_then(|r| quotes.get(r)).cloned();
        writeln!(txt, "{}", text_line(&l, quoted.as_ref()))?;
        html.write_all(html_line(&l, quoted.as_ref()).as_bytes())?;
        if !first {
            js.write_all(b",\n")?;
        }
        first = false;
        serde_json::to_writer(&mut js, &json_entry(&l))?;
        if replied.contains(&l.id) {
            quotes.insert(l.id.clone(), (l.name.clone(), quote_of(&l)));
        }
        Ok(())
    })?;
    js.write_all(b"\n]\n")?;
    html.write_all(b"</body></html>\n")?;
    for mut w in [txt, html, js] {
        w.flush()?;
    }
    Ok(())
}

/// Every export spool in the data folder (decrypted text): at an export's
/// start and with the account's data.
pub(crate) fn remove_spools(data_dir: &std::path::Path) {
    let Ok(entries) = std::fs::read_dir(data_dir) else { return };
    for e in entries.flatten() {
        let name = e.file_name();
        let name = name.to_string_lossy();
        if name.starts_with("chat-export-") && name.ends_with(".jsonl") {
            std::fs::remove_file(e.path()).ok();
        }
    }
}

impl Core {
    /// "export_chat_full": the whole chat into a new folder in `folder`
    /// (Documents), with its media when `media`. `ask` names this export:
    /// "export_chat_stop" with it, or a newer export, stops it, and then
    /// its folder goes. Progress after every page ("chat_export_progress"),
    /// "chat_exported" with the folder at the end.
    pub(crate) async fn export_chat_full(&self, room_id: &str, folder: String, room_name: &str, day: &str, media: bool, ask: u64) -> Result<()> {
        let room = self.room(room_id).await?;
        let client = self.client().await?;
        self.chat_export_ask.store(ask, Ordering::Release);
        let dir = PathBuf::from(folder);
        let out = tokio::task::spawn_blocking({
            let names = export_folder_names(room_name, day);
            move || new_folder(&dir, &names)
        })
        .await??;
        // a spool an earlier run left (killed mid-export) holds decrypted text
        remove_spools(&self.data_dir);
        let spool_path = self.data_dir.join(format!("chat-export-{ask}.jsonl"));
        let result = self.export_pages(&room, &client, &out, &spool_path, room_name, media, ask).await;
        std::fs::remove_file(&spool_path).ok();
        match result {
            Ok(Some((messages, files, complete))) => {
                tracing::info!(ask, messages, files, complete, "chat export: written");
                self.emit(json!({"ev": "chat_exported", "path": out.to_string_lossy(), "ask": ask, "room_id": room_id,
                                 "messages": messages, "media": files, "complete": complete}));
                Ok(())
            }
            Ok(None) => {
                tracing::info!(ask, "chat export: stopped");
                std::fs::remove_dir_all(&out).ok();
                self.emit(json!({"ev": "chat_export_stopped", "ask": ask, "room_id": room_id}));
                Ok(())
            }
            Err(e) => {
                std::fs::remove_dir_all(&out).ok();
                Err(e)
            }
        }
    }

    /// "export_chat_stop": the running export `ask` stops between pages.
    pub(crate) fn export_chat_stop(&self, ask: u64) {
        let _ = self.chat_export_ask.compare_exchange(ask, 0, Ordering::AcqRel, Ordering::Acquire);
    }

    /// The pages, the media and the files; None when stopped.
    #[allow(clippy::too_many_arguments)]
    async fn export_pages(&self, room: &Room, client: &Client, out: &std::path::Path, spool_path: &std::path::Path, room_name: &str,
                          media: bool, ask: u64) -> Result<Option<(usize, usize, bool)>> {
        let live = || self.chat_export_ask.load(Ordering::Acquire) == ask;
        let mut spool = Spool::create(spool_path)?;
        let mut edits = Edits::default();
        let mut replied = HashSet::new();
        let mut names: HashMap<String, String> = HashMap::new();
        let (mut events, mut files, mut saved_bytes, mut oldest) = (0usize, 0usize, 0u64, 0u64);
        let mut from: Option<String> = None;
        let mut complete = false;
        let media_dir = out.join("media");
        while events < EXPORT_MAX_EVENTS {
            if !live() {
                return Ok(None);
            }
            let mut tries = 0;
            let page = loop {
                let mut opts = MessagesOptions::backward().from(from.as_deref());
                opts.limit = UInt::from(EXPORT_PAGE);
                match room.messages(opts).await {
                    Ok(p) => break p,
                    Err(e) if tries + 1 < EXPORT_PAGE_TRIES => {
                        tries += 1;
                        tracing::warn!(ask, tries, "chat export: a page failed, again: {e}");
                        tokio::time::sleep(Duration::from_secs(2 * tries as u64)).await;
                    }
                    Err(e) => return Err(e.into()),
                }
            };
            events += page.chunk.len();
            let items: Vec<Item> = page.chunk.iter().map(|e| item_of(e.raw().json().get())).collect();
            for mut l in edits.take(items) {
                if !names.contains_key(&l.sender) {
                    let name = match UserId::parse(l.sender.as_str()) {
                        Ok(u) => member_name(room, &u).await,
                        Err(_) => l.sender.clone(),
                    };
                    names.insert(l.sender.clone(), name);
                }
                l.name = names[&l.sender].clone();
                if let Some(r) = &l.reply {
                    replied.insert(r.clone());
                }
                if media && is_media(&l.kind) && saved_bytes < EXPORT_MEDIA_TOTAL_BYTES {
                    if let Some(raw) = page.chunk.iter().find(|e| e.event_id().as_deref().map(|i| i.as_str()) == Some(l.id.as_str())) {
                        if let Some(bytes) = self.export_media(client, raw.raw().json().get()).await {
                            if saved_bytes + bytes.len() as u64 <= EXPORT_MEDIA_TOTAL_BYTES {
                                if files == 0 {
                                    use std::os::unix::fs::DirBuilderExt;
                                    std::fs::DirBuilder::new().mode(0o700).create(&media_dir).ok();
                                }
                                let name = media_name(files + 1, l.fname.as_deref());
                                let written = new_file(&media_dir.join(&name)).and_then(|mut f| Ok(f.write_all(&bytes)?));
                                match written {
                                    Ok(()) => {
                                        files += 1;
                                        saved_bytes += bytes.len() as u64;
                                        l.file = Some(format!("media/{name}"));
                                    }
                                    Err(e) => tracing::warn!(ask, "chat export: a file not saved: {e}"),
                                }
                            }
                        }
                    }
                }
                if l.ts > 0 {
                    oldest = l.ts;
                }
                spool.push(&l)?;
            }
            self.emit(json!({"ev": "chat_export_progress", "ask": ask, "room_id": room.room_id().as_str(),
                             "events": events, "messages": spool.starts.len(), "media": files, "oldest": oldest}));
            match page.end {
                Some(end) if !page.chunk.is_empty() && Some(&end) != from.as_ref() => from = Some(end),
                _ => {
                    complete = true;
                    break;
                }
            }
        }
        if !live() {
            return Ok(None);
        }
        let messages = spool.starts.len();
        let (out, room_name) = (out.to_owned(), room_name.to_owned());
        tokio::task::spawn_blocking(move || write_files(&out, &room_name, &mut spool, &replied, complete, oldest)).await??;
        Ok(Some((messages, files, complete)))
    }

    /// A message's file, decrypted, unless it is larger than
    /// EXPORT_MEDIA_MAX_BYTES (by its own size, or as it came).
    async fn export_media(&self, client: &Client, json: &str) -> Option<Vec<u8>> {
        let v: Value = serde_json::from_str(json).ok()?;
        if v["content"]["info"]["size"].as_u64().is_some_and(|s| s > EXPORT_MEDIA_MAX_BYTES) {
            return None;
        }
        let msgtype: MessageType = serde_json::from_value(v["content"].clone()).ok()?;
        let source = match &msgtype {
            MessageType::Image(c) => c.source.clone(),
            MessageType::Video(c) => c.source.clone(),
            MessageType::Audio(c) => c.source.clone(),
            MessageType::File(c) => c.source.clone(),
            _ => return None,
        };
        let request = MediaRequestParameters { source, format: MediaFormat::File };
        match client.media().get_media_content(&request, false).await {
            Ok(bytes) if bytes.len() as u64 <= EXPORT_MEDIA_MAX_BYTES => Some(bytes),
            Ok(_) => None,
            Err(e) => {
                tracing::warn!("chat export: a file not fetched: {e}");
                None
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ev(v: Value) -> String {
        v.to_string()
    }

    fn msg(id: &str, sender: &str, ts: u64, content: Value) -> String {
        ev(json!({"type": "m.room.message", "event_id": id, "sender": sender, "origin_server_ts": ts, "content": content}))
    }

    /// Edits come before their originals (newer, paged backwards) and give
    /// the original their text; one by another sender does not.
    /// Planted bugs: take the edit regardless of its sender; drop the
    /// newest-edit check (an older edit, later in the page, wins).
    #[test]
    fn edits_apply_to_their_originals() {
        let items = vec![
            item_of(&msg("$e2", "@a:s", 30, json!({"msgtype": "m.text", "body": "* new",
                "m.new_content": {"msgtype": "m.text", "body": "newest"}, "m.relates_to": {"rel_type": "m.replace", "event_id": "$o"}}))),
            item_of(&msg("$e1", "@a:s", 20, json!({"msgtype": "m.text", "body": "* old",
                "m.new_content": {"msgtype": "m.text", "body": "older"}, "m.relates_to": {"rel_type": "m.replace", "event_id": "$o"}}))),
            item_of(&msg("$x", "@b:s", 25, json!({"msgtype": "m.text", "body": "* evil",
                "m.new_content": {"msgtype": "m.text", "body": "forged"}, "m.relates_to": {"rel_type": "m.replace", "event_id": "$p"}}))),
            item_of(&msg("$p", "@a:s", 12, json!({"msgtype": "m.text", "body": "mine"}))),
            item_of(&msg("$o", "@a:s", 10, json!({"msgtype": "m.text", "body": "first"}))),
        ];
        let lines = Edits::default().take(items);
        assert_eq!(lines.len(), 2);
        assert_eq!((lines[0].id.as_str(), lines[0].body.as_str(), lines[0].edited), ("$p", "mine", false));
        assert_eq!((lines[1].id.as_str(), lines[1].body.as_str(), lines[1].edited), ("$o", "newest", true));
    }

    /// What each kind of event becomes. Planted bugs: a redacted message
    /// kept as text, an undecrypted one dropped, a reaction exported.
    #[test]
    fn kinds_of_events() {
        let l = |s: String| match item_of(&s) { Item::Message(l) => l, other => panic!("{other:?}") };
        assert_eq!(l(msg("$1", "@a:s", 1, json!({"msgtype": "m.emote", "body": "waves"}))).kind, "emote");
        let file = l(msg("$2", "@a:s", 1, json!({"msgtype": "m.file", "body": "see this", "filename": "a.pdf", "url": "mxc://s/f"})));
        assert_eq!((file.kind.as_str(), file.fname.as_deref(), file.body.as_str()), ("file", Some("a.pdf"), "see this"));
        let red = ev(json!({"type": "m.room.message", "event_id": "$3", "sender": "@a:s", "origin_server_ts": 1, "content": {},
                            "unsigned": {"redacted_because": {"type": "m.room.redaction"}}}));
        assert_eq!(l(red).kind, "redacted");
        let utd = ev(json!({"type": "m.room.encrypted", "event_id": "$4", "sender": "@a:s", "origin_server_ts": 1,
                            "content": {"algorithm": "m.megolm.v1.aes-sha2", "ciphertext": "x"}}));
        assert_eq!(l(utd).kind, "utd");
        let reply = l(msg("$5", "@a:s", 1, json!({"msgtype": "m.text", "body": "yes", "m.relates_to": {"m.in_reply_to": {"event_id": "$1"}}})));
        assert_eq!(reply.reply.as_deref(), Some("$1"));
        let reaction = ev(json!({"type": "m.reaction", "event_id": "$6", "sender": "@a:s", "origin_server_ts": 1,
                                 "content": {"m.relates_to": {"rel_type": "m.annotation", "event_id": "$1", "key": "👍"}}}));
        assert_eq!(item_of(&reaction), Item::Skip);
        assert_eq!(item_of(&ev(json!({"type": "m.room.member", "event_id": "$7", "sender": "@a:s", "origin_server_ts": 1,
                                      "state_key": "@a:s", "content": {"membership": "join"}}))), Item::Skip);
        assert_eq!(item_of("not json"), Item::Skip);
    }

    /// The web page escapes every text from the room: a name, a body, a
    /// file name, a quote. Planted bugs: drop html_text on the body or the
    /// name; drop href's encoding.
    #[test]
    fn the_web_page_escapes_what_others_wrote() {
        let l = Line { id: "$1".into(), ts: 0, sender: "@a:s".into(), name: "<b>Eve</b>".into(), kind: "text".into(),
                       body: "<script>alert(1)</script> & \"x\"".into(), ..Line::default() };
        let quoted = ("<i>Mal</i>".to_owned(), "<img src=x onerror=alert(1)>".to_owned());
        let h = html_line(&l, Some(&quoted));
        assert!(!h.contains("<script>") && !h.contains("<b>Eve") && !h.contains("<img src=x") && !h.contains("<i>Mal"), "{h}");
        assert!(h.contains("&lt;script&gt;") && h.contains("&amp;") && h.contains("&quot;x&quot;"), "{h}");
        let pic = Line { kind: "image".into(), fname: Some("a\" onerror=\"x.png".into()), file: Some("media/0001-a\" onerror=\"x.png".into()),
                         ..l.clone() };
        let h = html_line(&pic, None);
        assert!(!h.contains("\" onerror"), "{h}");
        assert!(html_head("</title><script>").contains("&lt;/title&gt;&lt;script&gt;"));
    }

    /// A sender's file name never leaves media/: no folder parts, no
    /// hidden file. Planted-bug: use the name as it came.
    #[test]
    fn media_names_stay_in_their_folder() {
        assert_eq!(media_name(1, Some("../../.bashrc")), "0001-_.._.bashrc");
        assert!(!media_name(2, Some("/etc/passwd")).contains('/'));
        assert_eq!(media_name(3, Some(".hidden")), "0003-hidden");
        assert_eq!(media_name(4, None), "0004-file");
        assert_eq!(media_name(5, Some("...")), "0005-file");
        assert!(export_folder_names("../x", "2026-12-08")[0].starts_with("rustrx-chat-"));
        assert!(!export_folder_names("../x", "2026-12-08")[0].contains('/'));
        assert_eq!(export_folder_names("Room", "bad")[0], "rustrx-chat-Room-export");
        assert_eq!(export_folder_names("Room", "2026-12-08")[1], "rustrx-chat-Room-2026-12-08-2");
    }

    /// The spool gives the messages back oldest first, the files have
    /// every message once, in order, a reply quoting its original.
    /// Planted bugs: read the spool forwards; quote before the original
    /// is written.
    #[test]
    fn the_files_are_written_oldest_first() {
        let dir = std::env::temp_dir().join(format!("rustrx-chat-export-{}", std::process::id()));
        std::fs::remove_dir_all(&dir).ok();
        std::fs::create_dir_all(&dir).unwrap();
        let mut spool = Spool::create(&dir.join("spool.jsonl")).unwrap();
        let mk = |id: &str, ts: u64, body: &str, reply: Option<&str>| Line {
            id: id.into(), ts, sender: "@a:s".into(), name: "Anna".into(), kind: "text".into(), body: body.into(),
            reply: reply.map(str::to_owned), ..Line::default()
        };
        // newest first, as the pages come
        spool.push(&mk("$3", 3_000_000, "third", Some("$1"))).unwrap();
        spool.push(&mk("$2", 2_000_000, "second", None)).unwrap();
        spool.push(&mk("$1", 1_000_000, "first line\nmore", None)).unwrap();
        let out = dir.join("out");
        std::fs::create_dir(&out).unwrap();
        let replied: HashSet<String> = ["$1".to_owned()].into();
        write_files(&out, "Room", &mut spool, &replied, true, 1_000_000).unwrap();
        let txt = std::fs::read_to_string(out.join("chat.txt")).unwrap();
        let (a, b, c) = (txt.find("first line").unwrap(), txt.find("second").unwrap(), txt.find("third").unwrap());
        assert!(a < b && b < c, "{txt}");
        assert!(txt.contains("> Anna: first line\n"), "{txt}");
        let json: Vec<Value> = serde_json::from_str(&std::fs::read_to_string(out.join("chat.json")).unwrap()).unwrap();
        let ids: Vec<&str> = json.iter().map(|v| v["event_id"].as_str().unwrap()).collect();
        assert_eq!(ids, ["$1", "$2", "$3"]);
        let html = std::fs::read_to_string(out.join("chat.html")).unwrap();
        assert!(html.starts_with("<!DOCTYPE html>") && html.trim_end().ends_with("</html>"));
        std::fs::remove_dir_all(&dir).ok();
    }

    /// A second folder the same day gets its number. Planted-bug: reuse
    /// an existing folder.
    #[test]
    fn a_new_folder_each_time() {
        let dir = std::env::temp_dir().join(format!("rustrx-chat-folders-{}", std::process::id()));
        std::fs::remove_dir_all(&dir).ok();
        let names = export_folder_names("Room", "2026-12-08");
        let a = new_folder(&dir, &names).unwrap();
        let b = new_folder(&dir, &names).unwrap();
        assert_ne!(a, b);
        assert!(b.ends_with("rustrx-chat-Room-2026-12-08-2"));
        std::fs::remove_dir_all(&dir).ok();
    }
}
