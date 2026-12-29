// SPDX-License-Identifier: GPL-3.0-or-later
//! The core: one Client, one sync, one open timeline, and the command
//! handlers. Every handler reports back through events; errors go out as
//! `{"ev":"error","cmd":...,"message":...}` plus a specific event where the
//! UI needs to react (login).

use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::Arc;
use std::time::Duration;

use anyhow::{anyhow, bail, Context, Result};
use futures_util::{FutureExt, StreamExt};
use matrix_sdk::authentication::matrix::MatrixSession;
use matrix_sdk::attachment::{AttachmentInfo, BaseAudioInfo, BaseImageInfo, BaseVideoInfo, Thumbnail};
use matrix_sdk::config::SyncSettings;
use matrix_sdk::encryption::recovery::RecoveryState;
use matrix_sdk::encryption::verification::{
    QrVerification, QrVerificationState, SasState, SasVerification, VerificationRequest, VerificationRequestState,
};
use matrix_sdk::encryption::{BackupDownloadStrategy, EncryptionSettings, VerificationState};
use matrix_sdk::media::{MediaEventContent, MediaFormat, MediaRequestParameters, MediaThumbnailSettings};
use matrix_sdk::notification_settings::RoomNotificationMode;
use matrix_sdk::room::edit::EditedContent;
use matrix_sdk::ruma::api::client::directory::get_public_rooms_filtered;
use matrix_sdk::ruma::api::client::room::{create_room, Visibility};
use matrix_sdk::ruma::events::room::encryption::RoomEncryptionEventContent;
use matrix_sdk::ruma::events::poll::unstable_response::UnstablePollResponseEventContent;
use matrix_sdk::ruma::events::InitialStateEvent;
use matrix_sdk::ruma::api::client::session::get_login_types::v3::LoginType;
use matrix_sdk::ruma::api::client::uiaa::{AuthData, MatrixUserIdentifier, Password, UserIdentifier};
use matrix_sdk::ruma::events::room::power_levels::UserPowerLevel;
use matrix_sdk::ruma::events::receipt::ReceiptThread;
use matrix_sdk::ruma::events::room::MediaSource;
use matrix_sdk::ruma::events::key::verification::request::ToDeviceKeyVerificationRequestEvent;
use matrix_sdk::ruma::events::room::message::{
    MessageType, OriginalSyncRoomMessageEvent, RoomMessageEventContent,
    RoomMessageEventContentWithoutRelation, TextMessageEventContent,
};
use matrix_sdk::ruma::api::client::receipt::create_receipt::v3::ReceiptType;
use matrix_sdk::ruma::{
    EventId, OwnedDeviceId, OwnedEventId, UInt, OwnedMxcUri, OwnedRoomId, OwnedUserId, RoomId, RoomOrAliasId, UserId,
};
use matrix_sdk::sliding_sync::{Version, VersionBuilder};
use matrix_sdk::{Client, Room, RoomMemberships, RoomState, SessionChange};
use matrix_sdk_ui::sync_service::{State as SyncState, SyncService};
use matrix_sdk_ui::timeline::{
    AttachmentConfig, RoomExt, Timeline, TimelineDetails, TimelineEventItemId, TimelineFocus, TimelineItem,
    TimelineReadReceiptTracking,
};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use tokio::runtime::Runtime;
use tokio::sync::Mutex;
use tokio::task::JoinHandle;

use crate::consts::*;
use crate::serialize::{avatar_file, member_name, profile_name, raw_value, room_json, room_name, sorted_rooms};
use crate::protocol::{given, Command};
use crate::Emitter;

const DEVICE_NAME: &str = "Rustrx (Sailfish OS)";
const USER_AGENT: &str = concat!("Rustrx/", env!("CARGO_PKG_VERSION"), " (Sailfish OS)");

/// A small JSON file of the account folder (inbox, live location, voip
/// seen): its value, or the default when it is missing, larger than `max`
/// bytes (not read then) or anything unexpected.
pub(crate) fn json_file_read<T: serde::de::DeserializeOwned + Default>(path: &std::path::Path, max: u64) -> T {
    std::fs::metadata(path)
        .ok()
        .filter(|m| m.len() <= max)
        .and_then(|_| std::fs::read(path).ok())
        .and_then(|b| serde_json::from_slice(&b).ok())
        .unwrap_or_default()
}

/// Such a file written whole: through `<name>.tmp`, renamed into place;
/// false when it was not.
pub(crate) fn json_file_write<T: Serialize>(path: &std::path::Path, value: &T) -> bool {
    let tmp = path.with_extension("tmp");
    serde_json::to_vec(value).ok().is_some_and(|b| std::fs::write(&tmp, b).is_ok()) && std::fs::rename(&tmp, path).is_ok()
}

#[derive(Serialize, Deserialize)]
pub(crate) struct SavedSession {
    homeserver: String,
    session: MatrixSession,
    /// whether the server had native sliding sync at login; a restore then
    /// skips the discovery round trips
    #[serde(default)]
    sliding_sync: Option<bool>,
    /// an OAuth login (the account service): the id it registered Rustrx
    /// under, which its refresh token is bound to; none for a Matrix login
    #[serde(default)]
    client_id: Option<String>,
}

struct OpenRoom {
    room_id: OwnedRoomId,
    timeline: Arc<Timeline>,
    task: JoinHandle<()>,
    /// the reactions on its state rows (state_reactions.rs)
    state_reactions: Arc<state_reactions::SharedStateReactions>,
}

#[derive(Default)]
struct State {
    client: Option<Client>,
    sync_service: Option<Arc<SyncService>>,
    sync_task: Option<JoinHandle<()>>,
    open: Option<OpenRoom>,
    requests: HashMap<String, VerificationRequest>,
    sas: HashMap<String, SasVerification>,
    /// a QR verification per flow, with the task that follows it
    qr: HashMap<String, (QrVerification, JoinHandle<()>)>,
    /// tasks that live as long as one login; aborted on logout
    login_tasks: Vec<JoinHandle<()>>,
    /// the call shown in the WebView, if any
    call: Option<call::CallSession>,
    /// the SDK's space service (this login)
    space_service: Option<Arc<matrix_sdk_ui::spaces::SpaceService>>,
    /// the thread shown beside the open room, if any
    thread: Option<threads::OpenThread>,
    /// the room's thread list while its page is open
    thread_list: Option<JoinHandle<()>>,
    /// the room's media and files while their page is open (gallery.rs),
    /// and the room's poll history (polls.rs), each with its count of
    /// opens and closes (history.rs)
    media: history::HistorySlot,
    polls: history::HistorySlot,
    /// bumped by every close and open of the thread and the thread list: an
    /// open whose build took long sees that a close came meanwhile
    thread_seq: u64,
    thread_list_seq: u64,
    /// the same for the room's page: a late open does not install its
    /// timeline over a newer open or after a close
    open_seq: u64,
    /// open space pages: the task that sends each one's rooms
    space_lists: HashMap<String, JoinHandle<()>>,
    /// per space, bumped by every open and close: a late open does not
    /// install its list after the page was closed
    space_seqs: HashMap<String, u64>,
    /// the same for Element Call: a hang-up while the call was starting
    /// stops it instead of it starting after the hang-up
    call_seq: u64,
    /// per room: the lock that serializes its setting changes, and what
    /// was sent until the sync shows it (moderation.rs)
    room_writes: HashMap<OwnedRoomId, Arc<Mutex<moderation::RoomWrites>>>,
    /// which login this is: bumped by every login and every teardown, so
    /// work begun for one (a download, a logout's server call) can tell
    /// that another has begun since
    generation: u64,
}

/// What a logout has to stop, taken out of the state so the lock is not
/// held across the network or a service shutdown.
struct Teardown {
    client: Option<Client>,
    service: Option<Arc<SyncService>>,
    tasks: Vec<JoinHandle<()>>,
}

impl State {
    fn take_login(&mut self) -> Teardown {
        self.generation += 1;
        let mut tasks = std::mem::take(&mut self.login_tasks);
        if let Some(open) = self.open.take() {
            tasks.push(open.task);
        }
        if let Some(task) = self.sync_task.take() {
            tasks.push(task);
        }
        if let Some(call) = self.call.take() {
            call.stop();
        }
        self.requests.clear();
        self.sas.clear();
        tasks.extend(self.qr.drain().map(|(_, (_, task))| task));
        if let Some(thread) = self.thread.take() {
            tasks.push(thread.task_handle());
        }
        if let Some(task) = self.thread_list.take() {
            tasks.push(task);
        }
        tasks.extend(self.media.take_task());
        tasks.extend(self.polls.take_task());
        self.space_service = None;
        self.room_writes.clear();
        tasks.extend(self.space_lists.drain().map(|(_, task)| task));
        Teardown { client: self.client.take(), service: self.sync_service.take(), tasks }
    }
}

impl Teardown {
    async fn stop(self) -> Option<Client> {
        for t in &self.tasks {
            t.abort();
        }
        // awaited: an aborted task lets go of what it holds (a timeline,
        // and with it the SDK's tasks for it) only when it runs next
        let me = tokio::task::try_id();
        for t in self.tasks {
            if Some(t.id()) != me {
                let _ = t.await;
            }
        }
        if let Some(service) = self.service {
            service.stop().await;
        }
        self.client
    }
}

pub(crate) struct Core {
    /// where every task runs: the process's one runtime, shared by every
    /// account's core (lib.rs), or a test's own
    rt: tokio::runtime::Handle,
    /// the runtime when this core owns it (tests): taken and stopped by
    /// `shutdown`; none for the shared one, which rustrx_shutdown stops
    runtime: std::sync::Mutex<Option<Runtime>>,
    /// the running commands' tasks (dispatch), aborted first at shutdown
    commands: std::sync::Mutex<Vec<JoinHandle<()>>>,
    /// set by `shutdown`: no command starts any more
    stopped: std::sync::atomic::AtomicBool,
    /// a login is running (LoginGuard): a second one is refused
    login_busy: std::sync::atomic::AtomicBool,
    /// the sync service is stopped by "sync_pause" (the app in the
    /// background, push bringing the messages; sync.rs): its stopped state
    /// is not reported as a lost connection
    sync_paused: std::sync::atomic::AtomicBool,
    /// restricted mode as this core's client was last built with it
    /// (set_restricted_mode rebuilds a client built with the other)
    built_restricted: std::sync::atomic::AtomicBool,
    /// one "sync_pause" or "sync_resume" at a time, each held for its whole
    /// body (sync.rs; every command runs as its own task)
    sync_pause_lock: Mutex<()>,
    /// bumped by every "sync_resume" as it starts: a pause whose checks
    /// were still running when a resume came drops itself (sync.rs)
    resume_seq: std::sync::atomic::AtomicU64,
    data_dir: PathBuf,
    emitter: Emitter,
    state: Mutex<State>,
    /// "login_cancel": ends a browser login (single sign-on or OAuth) still
    /// waiting for the browser
    sso_cancel: tokio::sync::Notify,
    /// a QR login whose other device showed its check code: where the code
    /// the user types goes ("qr_check_code")
    qr_check: Mutex<Option<matrix_sdk::authentication::oauth::qrcode::CheckCodeSender>>,
    /// one pushed message at a time: each notification client runs its own
    /// encryption sync over the one crypto store, and their mutexes are
    /// their own, so two at once would not exclude each other
    push_lock: Mutex<()>,
    /// the call events passed on, and a call ringing from a push (call.rs)
    voip_seen: std::sync::Mutex<call::VoipSeen>,
    /// the rooms' "Ring me in this room" switches, as read from the store
    /// (call.rs); one write at a time
    ring_rooms: Mutex<call::RingRooms>,
    /// the native call, if any (rtc.rs): its own lock, never the state's,
    /// since a call's start and end wait on the network
    rtc: Mutex<rtc::CallSlot<rtc::NativeCall>>,
    /// deleting one's own messages after a while: the wake-up for a pass
    /// and one write of the rooms' choices at a time (auto_delete.rs)
    auto_delete: auto_delete::AutoDelete,
    /// saving received media by itself: the UI's part of the choice, one
    /// write at a time, the fetches at once (auto_save.rs)
    auto_save: auto_save::AutoSave,
    /// bumped when a thread was read here: open timelines and the thread
    /// list check their threads' unread state again
    threads_read: tokio::sync::watch::Sender<u64>,
    /// work that holds a timeline beyond its stream (a page of history, a
    /// reply's original): the shutdown stops it before the stores close
    timeline_work: std::sync::Mutex<Vec<JoinHandle<()>>>,
    /// the rooms (and threads) that had a timeline lately, newest last:
    /// their event caches are held open at shutdown (session.rs)
    timeline_rooms: std::sync::Mutex<std::collections::VecDeque<(OwnedRoomId, Option<OwnedEventId>)>>,
    /// the event cache subscribers the shutdown took; never let go (a drop
    /// would ask the SDK to shrink the cache from the closed store)
    cache_pins: std::sync::Mutex<Vec<Box<dyn std::any::Any + Send>>>,
    /// link previews of this login (link_preview.rs)
    previews: std::sync::Mutex<link_preview::Previews>,
    /// per room whose page is open: who is in an identity violation there
    /// (trust.rs), for the person's page
    identity_warnings: std::sync::Mutex<HashMap<OwnedRoomId, std::collections::BTreeMap<OwnedUserId, &'static str>>>,
    /// the newest search across rooms (message_search.rs): an older one's
    /// scan of the phone's rooms stops
    search_ask: std::sync::atomic::AtomicU64,
    /// the running whole-chat export (chat_export.rs): another number stops it
    chat_export_ask: std::sync::atomic::AtomicU64,
    /// the running search in a room back to a date (search_back.rs): another
    /// number stops it
    search_back_ask: std::sync::atomic::AtomicU64,
    /// the live location shares this process started, per room (location.rs)
    live_shares: std::sync::Mutex<HashMap<OwnedRoomId, location::OwnShare>>,
    /// a registration between its steps, a password reset waiting for its
    /// mail (register.rs)
    registration: Mutex<Option<register::PendingRegistration>>,
    reset: Mutex<Option<register::PendingReset>>,
}

mod account;
mod auto_delete;
mod auto_save;
mod call;
mod chat_export;
mod checks;
mod commands;
mod gallery;
mod history;
pub(crate) mod inbox;
mod knock;
mod link_preview;
mod location;
mod media_cache;
mod message_search;
mod moderation;
mod pack_edit;
mod packs;
mod polls;
mod presence;
mod push;
mod qrlink;
mod register;
pub(crate) mod rooms;
mod rtc;
mod rtc_audio;
mod search_back;
mod search_index;
mod session;
mod session_file;
mod spaces;
mod state_reactions;
mod sync;
mod threads;
mod timeline;
mod trust;
pub(crate) mod unread;
mod verification;

pub(crate) use chat_export::ExportWords;
pub(crate) use spaces::join_rule_name;
#[cfg(test)]
pub(crate) use timeline::emote_stem;
pub(crate) use timeline::TextKind;

impl Core {
    /// A core on `rt`; `owned` is the runtime behind it when the core is
    /// to stop it itself (tests), none for the shared one.
    pub(crate) fn new(rt: tokio::runtime::Handle, owned: Option<Runtime>, data_dir: PathBuf, emitter: Emitter) -> Self {
        // rustls' provider for the process, before any client is made:
        // matrix-sdk brings aws-lc-rs and LiveKit (native calls) ring, and
        // with both rustls chooses none by itself, so a client built without
        // one of its own panicked (a login's probe sent nothing,
        // plain_http_servers_are_refused); aws-lc-rs, as before LiveKit
        let _ = rustls::crypto::aws_lc_rs::default_provider().install_default();
        let voip_seen = std::sync::Mutex::new(call::VoipSeen::load(&data_dir.join(call::VOIP_SEEN_FILE)));
        Core { rt, runtime: std::sync::Mutex::new(owned), commands: std::sync::Mutex::new(Vec::new()),
               stopped: std::sync::atomic::AtomicBool::new(false), login_busy: std::sync::atomic::AtomicBool::new(false),
               sync_paused: std::sync::atomic::AtomicBool::new(false), built_restricted: std::sync::atomic::AtomicBool::new(false), sync_pause_lock: Mutex::new(()),
               resume_seq: std::sync::atomic::AtomicU64::new(0),
               data_dir, emitter, state: Mutex::new(State::default()), sso_cancel: tokio::sync::Notify::new(), push_lock: Mutex::new(()), voip_seen,
               ring_rooms: Mutex::new(call::RingRooms::default()), rtc: Mutex::new(rtc::CallSlot::default()), auto_delete: auto_delete::AutoDelete::default(),
               auto_save: auto_save::AutoSave::default(), qr_check: Mutex::new(None),
               threads_read: tokio::sync::watch::channel(0).0, timeline_work: std::sync::Mutex::new(Vec::new()),
               timeline_rooms: std::sync::Mutex::new(std::collections::VecDeque::new()), cache_pins: std::sync::Mutex::new(Vec::new()),
               previews: std::sync::Mutex::new(link_preview::Previews::default()),
               identity_warnings: std::sync::Mutex::new(HashMap::new()), search_ask: std::sync::atomic::AtomicU64::new(0), chat_export_ask: std::sync::atomic::AtomicU64::new(0), search_back_ask: std::sync::atomic::AtomicU64::new(0),
               live_shares: std::sync::Mutex::new(HashMap::new()),
               registration: Mutex::new(None), reset: Mutex::new(None) }
    }

    #[cfg(test)]
    pub(crate) fn runtime_handle(&self) -> tokio::runtime::Handle {
        self.rt.clone()
    }

    pub(crate) fn emit(&self, value: Value) {
        self.emitter.emit(value);
    }

    /// The current login's number (State::generation).
    pub(crate) async fn generation(&self) -> u64 {
        self.state.lock().await.generation
    }

    /// Err when another login (or a logout) began since `generation`: what
    /// was fetched for the old one must not be written for it any more.
    pub(crate) async fn same_login(&self, generation: u64) -> Result<()> {
        if self.generation().await != generation {
            bail!("logged out meanwhile");
        }
        Ok(())
    }

    pub(crate) async fn client(&self) -> Result<Client> {
        self.state.lock().await.client.clone().context("not logged in")
    }

    pub(crate) async fn room(&self, id: &str) -> Result<Room> {
        let client = self.client().await?;
        client.get_room(&RoomId::parse(id)?).with_context(|| format!("unknown room {id}"))
    }

    /// Spawns a task that lives as long as this login (aborted on logout).
    pub(crate) async fn spawn_login_task(&'static self, task: impl std::future::Future<Output = ()> + Send + 'static) {
        let handle = self.rt.spawn(task);
        self.state.lock().await.login_tasks.push(handle);
    }

    /// Spawns work that holds a timeline (see `timeline_work`).
    pub(crate) fn spawn_timeline_work(&self, work: impl std::future::Future<Output = ()> + Send + 'static) {
        let handle = self.rt.spawn(work);
        if let Ok(mut all) = self.timeline_work.lock() {
            all.retain(|t| !t.is_finished());
            all.push(handle);
        }
    }

    /// Notes that a timeline on this room (and thread) was made.
    pub(crate) fn note_timeline(&self, room: &RoomId, thread: Option<&EventId>) {
        let Ok(mut rooms) = self.timeline_rooms.lock() else { return };
        let entry = (room.to_owned(), thread.map(ToOwned::to_owned));
        rooms.retain(|e| *e != entry);
        rooms.push_back(entry);
        while rooms.len() > TIMELINE_ROOMS_KEPT {
            rooms.pop_front();
        }
    }

    #[cfg(test)]
    pub(crate) fn timeline_rooms(&self) -> Vec<(OwnedRoomId, Option<OwnedEventId>)> {
        self.timeline_rooms.lock().unwrap().iter().cloned().collect()
    }

    fn error(&self, cmd: &str, err: &anyhow::Error) {
        tracing::warn!(%cmd, "{err:#}");
        self.emit(checks::with_refusal(json!({"ev": "error", "cmd": cmd, "message": format!("{err:#}")}), err));
    }
}
