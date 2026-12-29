// SPDX-License-Identifier: GPL-3.0-or-later
//! Link previews: a link in a message as a card (its page's title, the
//! link's host, a small picture), from the homeserver's preview_url (the
//! authenticated media endpoint of Matrix 1.11 where the server has it;
//! the SDK falls back to the older media/v3 one). The server fetches the
//! page, so it learns the link: the user's setting decides where that may
//! happen ("off", "unencrypted" rooms only, "everywhere"), and the check
//! is made here as well as in the UI, an encrypted room or one whose
//! encryption is not known yet counting as encrypted.
//!
//! The link is message text: it is never logged, nor put into an error.
//! Answers (none included) are kept in memory per account (PREVIEW_CACHE);
//! the picture in media/ as `preview-<name>`, swept with the rest.
//! (part of `impl Core`)

use super::*;
use matrix_sdk::EncryptionState;
use std::collections::{HashSet, VecDeque};

#[derive(Debug, PartialEq, Eq, Clone, Copy)]
pub(crate) enum PreviewMode {
    Off,
    Unencrypted,
    Everywhere,
}

impl PreviewMode {
    pub(crate) fn parse(s: &str) -> Option<Self> {
        match s {
            "off" => Some(Self::Off),
            "unencrypted" => Some(Self::Unencrypted),
            "everywhere" => Some(Self::Everywhere),
            _ => None,
        }
    }
}

/// The setting as the core takes it: restricted mode allows no preview in
/// an encrypted room, whatever the UI sends ("everywhere" is at most
/// "unencrypted" then); relaxed takes the UI's word.
pub(crate) fn effective_mode(mode: PreviewMode, restricted: bool) -> PreviewMode {
    if restricted && mode == PreviewMode::Everywhere {
        PreviewMode::Unencrypted
    } else {
        mode
    }
}

/// Whether a room's link may go to the server, by the setting.
pub(crate) fn preview_allowed(mode: PreviewMode, encryption: EncryptionState) -> bool {
    match mode {
        PreviewMode::Off => false,
        PreviewMode::Everywhere => true,
        PreviewMode::Unencrypted => matches!(encryption, EncryptionState::NotEncrypted),
    }
}

/// An http(s) link with a host, not longer than PREVIEW_URL_MAX: its host.
pub(crate) fn preview_host(url: &str) -> Option<String> {
    if url.len() > PREVIEW_URL_MAX {
        return None;
    }
    let parsed = url::Url::parse(url).ok()?;
    if !matches!(parsed.scheme(), "http" | "https") {
        return None;
    }
    parsed.host_str().filter(|h| !h.is_empty()).map(str::to_owned)
}

/// What a preview shows: its title (one line of plain text, cut), and the
/// address of its picture (an mxc URI only).
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct Preview {
    pub(crate) title: String,
    pub(crate) image: Option<OwnedMxcUri>,
}

/// The server's OpenGraph answer as a Preview; none without a title and
/// without a picture.
pub(crate) fn parse_preview(data: &Value) -> Option<Preview> {
    let text = |k: &str| data.get(k).and_then(Value::as_str).unwrap_or("");
    let squeezed: String = text("og:title")
        .split(|c: char| c.is_whitespace() || c.is_control())
        .filter(|w| !w.is_empty())
        .collect::<Vec<_>>()
        .join(" ");
    let title: String = squeezed.chars().take(PREVIEW_TITLE_CHARS).collect();
    let image = Some(text("og:image"))
        .filter(|s| s.starts_with("mxc://"))
        .map(OwnedMxcUri::from)
        .filter(|m| m.validate().is_ok());
    if title.is_empty() && image.is_none() {
        return None;
    }
    Some(Preview { title, image })
}

/// The answers of this login, the oldest going first past PREVIEW_CACHE.
#[derive(Default)]
pub(crate) struct Previews {
    generation: u64,
    known: HashMap<String, Option<Preview>>,
    order: VecDeque<String>,
    pending: HashSet<String>,
}

impl Previews {
    /// For this login: an earlier one's answers go.
    fn of(&mut self, generation: u64) -> &mut Self {
        if self.generation != generation {
            *self = Previews { generation, ..Default::default() };
        }
        self
    }

    fn keep(&mut self, url: &str, preview: Option<Preview>) {
        self.pending.remove(url);
        if self.known.insert(url.to_owned(), preview).is_none() {
            self.order.push_back(url.to_owned());
        }
        while self.order.len() > PREVIEW_CACHE {
            if let Some(old) = self.order.pop_front() {
                self.known.remove(&old);
            }
        }
    }
}

/// The preview fetches that may run at once, for every account.
fn preview_slots() -> &'static tokio::sync::Semaphore {
    static SLOTS: std::sync::OnceLock<tokio::sync::Semaphore> = std::sync::OnceLock::new();
    SLOTS.get_or_init(|| tokio::sync::Semaphore::new(PREVIEW_FETCHES_AT_ONCE))
}

impl Core {
    /// A link's preview: "url_preview" with its title, host and picture,
    /// or with none of them where there is none. Nothing is sent (and
    /// nothing asked) where the setting does not allow it in this room.
    pub(crate) async fn url_preview(&'static self, room_id: &str, url: &str, mode: &str) -> Result<()> {
        let mode = effective_mode(PreviewMode::parse(mode).context("unknown preview setting")?, crate::restricted());
        let room = self.room(room_id).await?;
        if !preview_allowed(mode, room.encryption_state()) {
            tracing::debug!("url preview: not in this room by the setting");
            return Ok(());
        }
        let Some(host) = preview_host(url) else {
            self.emit(json!({"ev": "url_preview", "link": url}));
            return Ok(());
        };
        let generation = self.generation().await;
        let known = {
            let mut all = self.previews.lock().unwrap_or_else(|e| e.into_inner());
            let all = all.of(generation);
            match all.known.get(url) {
                Some(p) => Some(p.clone()),
                None if !all.pending.insert(url.to_owned()) => return Ok(()),
                None => None,
            }
        };
        let preview = match known {
            Some(p) => p,
            None => {
                let fetched = self.fetch_preview(url).await;
                let mut all = self.previews.lock().unwrap_or_else(|e| e.into_inner());
                all.of(generation).keep(url, fetched.clone());
                fetched
            }
        };
        let Some(preview) = preview else {
            self.emit(json!({"ev": "url_preview", "link": url}));
            return Ok(());
        };
        let image = match &preview.image {
            Some(mxc) => self.preview_image(mxc, generation).await,
            None => None,
        };
        self.emit(json!({"ev": "url_preview", "link": url, "title": preview.title, "site": host,
                         "image_path": image.map(|p| p.to_string_lossy().into_owned())}));
        Ok(())
    }

    /// The server's preview of a link; none when it has none or the ask
    /// failed (logged without the link or the error's text, which can
    /// quote the request's address).
    async fn fetch_preview(&self, url: &str) -> Option<Preview> {
        let client = self.client().await.ok()?;
        let _slot = preview_slots().acquire().await.ok()?;
        match client.media().get_media_preview(url, None).await {
            Ok(Some(raw)) => serde_json::from_str::<Value>(raw.get()).ok().as_ref().and_then(parse_preview),
            Ok(None) => None,
            Err(e) => {
                let status = e.as_client_api_error().map(|c| c.status_code.as_u16());
                tracing::info!(?status, "url preview: none from the server");
                None
            }
        }
    }

    /// A preview's picture in media/ (fetched as a small thumbnail once);
    /// none when it cannot be had or is no picture drawn here.
    async fn preview_image(&self, mxc: &OwnedMxcUri, generation: u64) -> Option<std::path::PathBuf> {
        let dir = self.data_dir.join(MEDIA_DIR);
        media_cache::swept(&dir).await;
        let stem = format!("preview-{}", crate::serialize::cache_name(&[mxc.as_str()]));
        for ext in ["png", "jpg", "gif", "webp"] {
            let p = dir.join(format!("{stem}.{ext}"));
            if tokio::fs::try_exists(&p).await.unwrap_or(false) {
                let touched = p.clone();
                tokio::task::spawn_blocking(move || media_cache::touch(&touched));
                return Some(p);
            }
        }
        let client = self.client().await.ok()?;
        let _slot = preview_slots().acquire().await.ok()?;
        let request = MediaRequestParameters {
            source: MediaSource::Plain(mxc.clone()),
            format: MediaFormat::Thumbnail(MediaThumbnailSettings::new(PREVIEW_IMAGE_PX.into(), PREVIEW_IMAGE_PX.into())),
        };
        let bytes = match client.media().get_media_content(&request, true).await {
            Ok(b) => b,
            Err(e) => {
                tracing::info!("url preview: picture: {e}");
                return None;
            }
        };
        let ext = match super::timeline::picture_extension(&bytes) {
            Some(ext) if bytes.len() <= PREVIEW_IMAGE_MAX_BYTES => ext,
            found => {
                tracing::info!(bytes = bytes.len(), picture = found.is_some(), "url preview: picture not kept");
                return None;
            }
        };
        self.same_login(generation).await.ok()?;
        tokio::fs::create_dir_all(&dir).await.ok()?;
        let path = dir.join(format!("{stem}.{ext}"));
        // whole or not at all, as get_media writes
        media_cache::write_whole(&path, &bytes, &media_cache::temp_path(&path)).await.ok()?;
        media_cache::written(&dir, bytes.len() as u64);
        Some(path)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// "Unencrypted rooms only" sends nothing from an encrypted room, nor
    /// from one whose encryption is not known yet; Off never; Everywhere
    /// always. Planted-bug: `!encryption.is_encrypted()` lets the unknown
    /// state through.
    #[test]
    fn the_setting_decides_by_the_rooms_encryption() {
        use EncryptionState::*;
        assert!(!preview_allowed(PreviewMode::Unencrypted, Encrypted));
        assert!(!preview_allowed(PreviewMode::Unencrypted, Unknown));
        assert!(preview_allowed(PreviewMode::Unencrypted, NotEncrypted));
        assert!(!preview_allowed(PreviewMode::Off, NotEncrypted));
        assert!(preview_allowed(PreviewMode::Everywhere, Unknown));
        assert!(preview_allowed(PreviewMode::Everywhere, Encrypted));
        assert_eq!(PreviewMode::parse("on"), None);
    }

    /// Restricted mode holds "everywhere" to unencrypted rooms in the core
    /// (the UI's mode is not trusted for it); relaxed keeps every mode.
    /// Planted-bug: effective_mode ignores `restricted`, or turns
    /// "everywhere" off (unencrypted rooms lose their previews).
    #[test]
    fn restricted_mode_keeps_previews_out_of_encrypted_rooms() {
        use EncryptionState::*;
        let strict = effective_mode(PreviewMode::Everywhere, true);
        assert!(!preview_allowed(strict, Encrypted));
        assert!(!preview_allowed(strict, Unknown));
        assert!(preview_allowed(strict, NotEncrypted));
        assert_eq!(effective_mode(PreviewMode::Everywhere, false), PreviewMode::Everywhere);
        assert_eq!(effective_mode(PreviewMode::Off, true), PreviewMode::Off);
        assert_eq!(effective_mode(PreviewMode::Unencrypted, true), PreviewMode::Unencrypted);
    }

    /// Only http(s) links with a host, not too long. Planted-bug: accept
    /// any scheme and a file: or matrix: link goes to the server.
    #[test]
    fn only_web_links_are_previewed() {
        assert_eq!(preview_host("https://example.org/a?b=c").as_deref(), Some("example.org"));
        assert_eq!(preview_host("http://example.org").as_deref(), Some("example.org"));
        assert_eq!(preview_host("file:///etc/passwd"), None);
        assert_eq!(preview_host("matrix:r/room:example.org"), None);
        assert_eq!(preview_host("mailto:a@example.org"), None);
        assert_eq!(preview_host("not a link"), None);
        assert_eq!(preview_host(&format!("https://example.org/{}", "a".repeat(PREVIEW_URL_MAX))), None);
    }

    /// The title is one line, cut; the picture an mxc URI only; nothing at
    /// all is no preview. Planted-bug: take og:image as it is and an http
    /// picture address reaches the fetch.
    #[test]
    fn the_answer_is_cut_and_checked() {
        let p = parse_preview(&json!({"og:title": "  A\n\ttitle\u{0}here ", "og:image": "mxc://example.org/abc"})).unwrap();
        assert_eq!(p.title, "A title here");
        assert_eq!(p.image.as_ref().map(|m| m.as_str()), Some("mxc://example.org/abc"));
        let p = parse_preview(&json!({"og:title": "x".repeat(500), "og:image": "https://example.org/a.png"})).unwrap();
        assert_eq!(p.title.chars().count(), PREVIEW_TITLE_CHARS);
        assert_eq!(p.image, None);
        assert_eq!(parse_preview(&json!({"og:description": "only this"})), None);
        assert_eq!(parse_preview(&json!({"og:title": 5})), None);
        assert!(parse_preview(&json!({"og:image": "mxc://example.org/abc"})).is_some());
    }

    /// The cache forgets its oldest past PREVIEW_CACHE and everything at
    /// another login. Planted-bug: never pop `order` and it grows without end.
    #[test]
    fn the_cache_is_bounded_and_per_login() {
        let mut c = Previews::default();
        for i in 0..PREVIEW_CACHE + 5 {
            c.of(1).keep(&format!("https://e.org/{i}"), None);
        }
        assert_eq!(c.known.len(), PREVIEW_CACHE);
        assert!(!c.known.contains_key("https://e.org/0"));
        assert!(c.known.contains_key(&format!("https://e.org/{}", PREVIEW_CACHE + 4)));
        assert!(c.of(2).known.is_empty());
    }
}
