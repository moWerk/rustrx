// SPDX-License-Identifier: GPL-3.0-or-later
//! The open room: its timeline, sending, receipts, typing, media.
//! (part of `impl Core`, split out of core.rs; the items it uses live there)

use super::*;
use matrix_sdk::room::Receipts;
use matrix_sdk::send_queue::LocalEchoContent;
use crate::serialize::{has_readers, thread_latest, Extras, Reader, TimelineDiff};
use matrix_sdk::attachment::BaseFileInfo;
use matrix_sdk::ruma::events::sticker::{StickerEventContent, StickerMediaSource};
use matrix_sdk_ui::timeline::{AttachmentSource, TimelineEventFocusThreadMode};

impl Core {
    /// A send the server refuses for good stays in its room's send queue, and
    /// the SDK holds back everything sent to that room after it, across
    /// restarts, to keep the order. Refused reactions (sent twice, say) and
    /// sends refused as too large (413: they can never go; a refused video
    /// held back every picture after it on the author's Prawn) are dropped,
    /// at the start and whenever a send is refused; a dropped too-large send
    /// is told to the UI once ("send_too_large"), as the author chose. Other
    /// refused messages stay, shown as not sent, to retry or delete.
    ///
    /// Any send error also switches the room's queue off, and only
    /// set_enabled switches it on again: after a network error everything
    /// sent to that room stayed "sending" until a restart. Such rooms are
    /// switched on again after SEND_RETRY_DELAY, and all of them when the
    /// sync is running again (sync.rs).
    ///
    /// A send that failed at the encryption step (no answer to keys/claim,
    /// keys/query or the key share, `send_error_encryption`) is told to the
    /// UI ("send_encryption") once per room, and again only after a send in
    /// that room went out: the queue tries again every half minute.
    pub(crate) async fn send_queue_watch(&'static self, client: Client) {
        use matrix_sdk::send_queue::{RoomSendQueueUpdate, SendQueueUpdate};
        use tokio::sync::broadcast::error::RecvError;
        let mut errors = client.send_queue().subscribe_errors();
        let mut updates = client.send_queue().subscribe();
        self.drop_refused(&client).await;
        let mut asleep: HashMap<OwnedRoomId, tokio::time::Instant> = HashMap::new();
        let mut told: std::collections::HashSet<OwnedRoomId> = std::collections::HashSet::new();
        // rooms whose queue stops at a picture or file the server answered
        // with an error, and that echo's transaction id (stuck_media)
        let mut stuck: HashMap<OwnedRoomId, matrix_sdk::ruma::OwnedTransactionId> = Self::stuck_at_start(&client).await;
        // the files queued anew behind the rest: they do not count as
        // waiting behind another one (two refused files would else take
        // turns at the head, an upload each, for ever)
        let mut parked: std::collections::HashSet<matrix_sdk::ruma::OwnedTransactionId> = Default::default();
        for room_id in stuck.keys().cloned().collect::<Vec<_>>() {
            if Self::move_failed_media_back(&client, &room_id, &stuck[&room_id], &mut parked).await {
                stuck.remove(&room_id);
            }
        }
        loop {
            let next = asleep.values().min().copied();
            tokio::select! {
                // the SDK tells an error before its update: taken in that order
                biased;
                e = errors.recv() => match e {
                    // a network error, so recoverable: asleep as below
                    Ok(e) if e.is_recoverable && crate::serialize::send_error_encryption(&e.error) => {
                        tracing::info!(room_id = %e.room_id, "send queue: no answer at the encryption step, on again later: {}", e.error);
                        if told.insert(e.room_id.clone()) {
                            self.emit(json!({"ev": "error", "cmd": "send_encryption", "room_id": e.room_id.as_str(),
                                             "message": e.error.to_string()}));
                        }
                        asleep.entry(e.room_id).or_insert_with(|| tokio::time::Instant::now() + SEND_RETRY_DELAY);
                    }
                    // refused for good (413: a file larger than the server
                    // takes): the message is dropped and told (drop_refused);
                    // any other refused message stays, shown as not sent,
                    // and the SDK holds back what was sent after it (the
                    // queue looks at its head only); a picture or file there
                    // goes behind the rest (the update's SendError above)
                    Ok(e) if !e.is_recoverable => {
                        self.drop_refused(&client).await;
                        tracing::info!(room_id = %e.room_id, "send queue: one message refused");
                        if let Some(room) = client.get_room(&e.room_id) {
                            room.send_queue().set_enabled(true);
                        }
                    }
                    Ok(e) => {
                        tracing::info!(room_id = %e.room_id, "send queue: off after an error, on again later");
                        // (not for a picture or file the server answered:
                        // retried there for ever, it held back every later
                        // message; the update's SendError above takes it.
                        // The error comes first, so the update removes it.)
                        asleep.entry(e.room_id).or_insert_with(|| tokio::time::Instant::now() + SEND_RETRY_DELAY);
                    }
                    Err(RecvError::Lagged(_)) => {
                        self.drop_refused(&client).await;
                        client.send_queue().set_enabled(true).await;
                    }
                    Err(RecvError::Closed) => break,
                },
                u = updates.recv() => match u {
                    Ok(SendQueueUpdate { room_id, update: RoomSendQueueUpdate::SentEvent { transaction_id, .. } }) => {
                        told.remove(&room_id);
                        parked.remove(&transaction_id);
                        if stuck.get(&room_id) == Some(&transaction_id) {
                            stuck.remove(&room_id);
                        }
                    }
                    Ok(SendQueueUpdate { room_id, update: RoomSendQueueUpdate::CancelledLocalEvent { transaction_id } })
                    | Ok(SendQueueUpdate { room_id, update: RoomSendQueueUpdate::RetryEvent { transaction_id } }) => {
                        parked.remove(&transaction_id);
                        if stuck.get(&room_id) == Some(&transaction_id) {
                            stuck.remove(&room_id);
                        }
                    }
                    // something new waits behind a picture or file the
                    // server did not take: that one goes behind it
                    Ok(SendQueueUpdate { room_id, update: RoomSendQueueUpdate::NewLocalEvent(_) }) => {
                        if let Some(txn) = stuck.remove(&room_id) {
                            if !Self::move_failed_media_back(&client, &room_id, &txn, &mut parked).await {
                                stuck.insert(room_id, txn);
                            }
                        }
                    }
                    Ok(SendQueueUpdate { room_id, update: RoomSendQueueUpdate::SendError { transaction_id, error, .. } }) => {
                        if crate::serialize::send_error_answered(&error)
                            && Self::is_media_echo(&client, &room_id, &transaction_id).await
                        {
                            tracing::info!(%room_id, "send queue: a picture or file the server did not take, kept as not sent: {error}");
                            asleep.remove(&room_id);
                            if !Self::move_failed_media_back(&client, &room_id, &transaction_id, &mut parked).await {
                                stuck.insert(room_id, transaction_id);
                            }
                        }
                    }
                    Ok(_) => {}
                    Err(RecvError::Lagged(_)) => told.clear(),
                    Err(RecvError::Closed) => break,
                },
                _ = tokio::time::sleep_until(next.unwrap_or_else(tokio::time::Instant::now)), if next.is_some() => {
                    let now = tokio::time::Instant::now();
                    asleep.retain(|room_id, at| {
                        if *at > now {
                            return true;
                        }
                        if let Some(room) = client.get_room(room_id) {
                            room.send_queue().set_enabled(true);
                        }
                        false
                    });
                }
            }
        }
    }

    /// The pictures and files a room's queue stops at after a restart: the
    /// SDK keeps a refused one (wedged) at the head across restarts and
    /// tells nothing again.
    async fn stuck_at_start(client: &Client) -> HashMap<OwnedRoomId, matrix_sdk::ruma::OwnedTransactionId> {
        let mut out = HashMap::new();
        let Ok(echoes) = client.send_queue().local_echoes().await else { return out };
        for (room_id, list) in echoes {
            for echo in list {
                if let LocalEchoContent::Event { serialized_event, send_error: Some(_), .. } = &echo.content {
                    if media_echo(serialized_event) {
                        out.insert(room_id.clone(), echo.transaction_id.clone());
                        break;
                    }
                }
            }
        }
        out
    }

    async fn is_media_echo(client: &Client, room_id: &RoomId, txn: &matrix_sdk::ruma::TransactionId) -> bool {
        let Ok(echoes) = client.send_queue().local_echoes().await else { return false };
        echoes.get(room_id).and_then(|list| list.iter().find(|e| e.transaction_id == *txn)).is_some_and(|e| {
            matches!(&e.content, LocalEchoContent::Event { serialized_event, .. } if media_echo(serialized_event))
        })
    }

    /// A picture or file the server answered with an error (tchncs.de: 500
    /// "Body too small or not provided" to a file of 35 bytes) stays at the
    /// head of its room's queue, and the SDK holds back everything sent
    /// after it to keep the order: one such file held back every message of
    /// the chat until it was discarded by hand. While something waits
    /// behind it, it is queued anew behind the rest (same file, caption,
    /// reply and thread, from the SDK's own copy), so the rest goes out; it
    /// is tried once more after them, and then shows as not sent again,
    /// with its Send again and Discard. Another file moved back this way
    /// does not count as waiting (two refused files took turns at the
    /// head, an upload each, without end). True when it was moved back (or
    /// is gone); false when nothing new waits behind it, or it could not be
    /// read.
    async fn move_failed_media_back(
        client: &Client,
        room_id: &RoomId,
        txn: &matrix_sdk::ruma::TransactionId,
        parked: &mut std::collections::HashSet<matrix_sdk::ruma::OwnedTransactionId>,
    ) -> bool {
        use matrix_sdk::media::{MediaFormat, MediaRequestParameters};
        let Some(room) = client.get_room(room_id) else { return true };
        let echoes = match client.send_queue().local_echoes().await {
            Ok(e) => e,
            Err(e) => {
                tracing::warn!("send queue: no local echoes: {e}");
                return false;
            }
        };
        let list = echoes.get(room_id).map(Vec::as_slice).unwrap_or_default();
        let Some(echo) = list.iter().find(|e| e.transaction_id == *txn) else { return true };
        // only for something new waiting: not for another file moved back
        if !list.iter().any(|e| e.transaction_id != *txn && !parked.contains(&e.transaction_id)) {
            return false;
        }
        let LocalEchoContent::Event { serialized_event, send_handle, .. } = &echo.content else { return true };
        let Some(again) = media_resend(&raw_value(serialized_event.raw().0)) else { return true };
        let fetch = |uri: String| async move {
            let request = MediaRequestParameters { source: MediaSource::Plain(OwnedMxcUri::from(uri)), format: MediaFormat::File };
            client.media().get_media_content(&request, true).await
        };
        let data = match fetch(again.file.clone()).await {
            Ok(d) => d,
            Err(e) => {
                tracing::warn!(%room_id, "send queue: the file not taken is not in the cache, left as it is: {e}");
                return false;
            }
        };
        let thumbnail = match &again.thumb {
            Some(t) => match fetch(t.uri.clone()).await {
                Ok(bytes) => Some(matrix_sdk::attachment::Thumbnail {
                    size: UInt::try_from(bytes.len()).unwrap_or_default(),
                    data: bytes,
                    content_type: t.mime.clone(),
                    height: t.height,
                    width: t.width,
                }),
                Err(_) => None,
            },
            None => None,
        };
        match send_handle.abort().await {
            Ok(true) => {}
            other => {
                tracing::info!(%room_id, ?other, "send queue: the file not taken could not be taken off the queue");
                return false;
            }
        }
        let mut config = matrix_sdk::attachment::AttachmentConfig::new();
        config.info = Some(again.info);
        config.thumbnail = thumbnail;
        config.caption = again.caption;
        config.extra_content = Some(again.extra);
        let queue = room.send_queue();
        parked.remove(txn);
        match queue.send_attachment(again.filename, again.mime, data, config).await {
            Ok(handle) => {
                parked.insert(handle.transaction_id().to_owned());
                tracing::info!(%room_id, "send queue: the file not taken goes behind the rest");
            }
            Err(e) => tracing::warn!(%room_id, "send queue: the file not taken could not be queued again: {e}"),
        }
        queue.set_enabled(true);
        true
    }

    /// A message the server did not take, sent again as it was (its reply,
    /// formatting, picture and all): the echo is unwedged and its room's
    /// queue switched on. "Send again" used to discard it and send the
    /// text anew, into the same switched-off queue.
    pub(crate) async fn retry_send(&self, room_id: &str, txn_id: &str) -> Result<()> {
        let client = self.client().await?;
        let room = self.room(room_id).await?;
        let echoes = client.send_queue().local_echoes().await?;
        let echo = echoes
            .get(room.room_id())
            .and_then(|list| list.iter().find(|e| e.transaction_id.as_str() == txn_id))
            .ok_or_else(|| anyhow!("no unsent message {txn_id}"))?;
        match &echo.content {
            LocalEchoContent::Event { send_handle, .. } => send_handle.unwedge().await?,
            _ => bail!("only a message is sent again"),
        }
        room.send_queue().set_enabled(true);
        Ok(())
    }

    async fn drop_refused(&self, client: &Client) {
        if Self::drop_refused_sends(client).await > 0 {
            self.emit(json!({"ev": "error", "cmd": "send_too_large", "message": "M_TOO_LARGE"}));
        }
    }

    /// Drops the refused reactions and the sends refused as too large;
    /// returns how many of the latter went.
    async fn drop_refused_sends(client: &Client) -> usize {
        let echoes = match client.send_queue().local_echoes().await {
            Ok(echoes) => echoes,
            Err(e) => {
                tracing::warn!("send queue: no local echoes: {e}");
                return 0;
            }
        };
        let mut too_large = 0;
        let mut woken = std::collections::HashSet::new();
        for (room_id, list) in echoes {
            for echo in list {
                let LocalEchoContent::Event { serialized_event, send_handle, send_error: Some(error) } = echo.content else {
                    continue;
                };
                let large = crate::serialize::send_error_too_large(&format!("{error:?} {error}"));
                if serialized_event.raw().1 != "m.reaction" && !large {
                    continue;
                }
                let dropped = send_handle.abort().await;
                if large {
                    too_large += 1;
                    tracing::warn!(%room_id, txn_id = %echo.transaction_id, ?error, ?dropped, "send queue: refused as too large, dropped");
                } else {
                    tracing::warn!(%room_id, txn_id = %echo.transaction_id, ?error, ?dropped, "send queue: refused reaction dropped");
                }
                woken.insert(room_id.clone());
            }
        }
        // the abort wakes the room's sending task; once in a test run the
        // room still slept until the next start, so it is woken once more
        for room_id in woken {
            if let Some(room) = client.get_room(&room_id) {
                room.send_queue().set_enabled(true);
            }
        }
        too_large
    }

    /// Display names and pictures (mxc) for the people whose read receipts
    /// sit on these items; unknown members fall back to the localpart in
    /// the UI. True when one was looked up.
    pub(crate) async fn receipt_names<'a>(
        room: &Room,
        items: impl IntoIterator<Item = &'a Arc<TimelineItem>>,
        names: &mut HashMap<OwnedUserId, Reader>,
    ) -> bool {
        let mut learned = false;
        for item in items {
            let Some(event) = item.as_event() else { continue };
            for user in event.read_receipts().keys() {
                if names.contains_key(user) {
                    continue;
                }
                names.insert(user.clone(), crate::serialize::member_reader(room, user).await);
                learned = true;
            }
        }
        learned
    }

    /// A reply whose original is not loaded (older than the loaded history,
    /// or not yet decrypted when the reply came) gets it fetched, once; the
    /// timeline then updates with the quote. An original fetched in an
    /// earlier open of the room shows from the kept ones and is not asked
    /// again while fresh (state_reactions.rs, KEPT_FRESH).
    pub(crate) fn fetch_replied<'a>(
        &self,
        timeline: &Arc<Timeline>,
        items: impl IntoIterator<Item = &'a Arc<TimelineItem>>,
        asked: &mut std::collections::HashSet<OwnedEventId>,
        kept: &state_reactions::Replies,
    ) {
        for item in items {
            let Some(event) = item.as_event() else { continue };
            let Some(msg) = event.content().as_msglike() else { continue };
            let Some(reply) = &msg.in_reply_to else { continue };
            if !matches!(reply.event, TimelineDetails::Unavailable) || kept.fresh(reply.event_id.as_str()) {
                continue;
            }
            let Some(id) = event.event_id().map(ToOwned::to_owned) else { continue };
            if !asked.insert(id.clone()) {
                continue;
            }
            let tl = timeline.clone();
            self.spawn_timeline_work(async move {
                if let Err(e) = tl.fetch_details_for_event(&id).await {
                    tracing::info!(event = %id, "reply: fetching the original: {e}");
                }
            });
        }
    }

    /// A timeline's items on every change, coalesced per update burst, until
    /// its stream ends: each time the order of all items and those new or
    /// changed since the last (serialize.rs, TimelineDiff), everything on
    /// the first, after a reset by the SDK and when the UI asks (`resync`).
    /// Replies get their originals fetched, read receipts their names,
    /// state rows their reactions where `state_reactions` is given (the
    /// room's timeline). The first items go out before the names and the
    /// threads' unread marks are looked up (store reads), the next with
    /// them. `started` runs once, after the first items are out.
    #[allow(clippy::too_many_arguments)]
    pub(crate) async fn stream_timeline(
        &self,
        room: &Room,
        timeline: &Arc<Timeline>,
        own: &UserId,
        emit: impl Fn(Value) + Send,
        started: impl FnOnce() + Send,
        mut threads_read: tokio::sync::watch::Receiver<u64>,
        state_reactions: Option<Arc<state_reactions::SharedStateReactions>>,
        replies: Arc<std::sync::Mutex<state_reactions::Replies>>,
        resync: Arc<tokio::sync::Notify>,
    ) {
        use matrix_sdk_ui::eyeball_im::VectorDiff;
        static STREAMS: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);
        let mut diff = TimelineDiff::new(STREAMS.fetch_add(1, std::sync::atomic::Ordering::Relaxed) + 1);
        let mut names = HashMap::new();
        let mut replies_asked = std::collections::HashSet::new();
        let mut unread: HashMap<String, bool> = HashMap::new();
        let (mut items, mut stream) = timeline.subscribe().await;
        let mut started = Some(started);
        let mut reactions_changed = state_reactions.as_ref().map(|s| s.subscribe());
        let lock_replies = || replies.lock().unwrap_or_else(|e| e.into_inner());
        let reset = |diffs: &[VectorDiff<Arc<TimelineItem>>]| {
            diffs.iter().any(|d| matches!(d, VectorDiff::Clear | VectorDiff::Reset { .. }))
        };
        loop {
            let pass = std::time::Instant::now();
            let first = started.is_some();
            self.fetch_replied(timeline, &items, &mut replies_asked, &lock_replies());
            if let Some(shared) = &state_reactions {
                Self::fetch_state_reactions(room, shared, &items);
            }
            let threads: Vec<_> = items.iter().filter_map(|i| thread_latest(i, own)).collect();
            if !first {
                Self::receipt_names(room, &items, &mut names).await;
                for (root, latest, ts, mine) in &threads {
                    Self::cached_thread_unread(room, own, root, latest, *ts, *mine, &mut unread).await;
                }
            }
            // the message our own read receipt is on (the SDK keeps our
            // receipts off the items): the room's unread count runs from
            // there, where the unread line (m.fully_read) can lag far behind;
            // the room page opens there, so it is in the first items too
            let own_read = timeline.latest_user_read_receipt_timeline_event_id(own).await;
            let prep = pass.elapsed();
            let pass_us;
            let list: Vec<(String, Arc<TimelineItem>)> = items.iter().map(|i| (i.unique_id().0.clone(), i.clone())).collect();
            // the names members had, for those who left or were banned (0.9.4 F32)
            let known = crate::serialize::names_from_history(items.iter());
            let payload = {
                let counts = state_reactions.as_ref().map(|s| s.lock());
                let mut kept = lock_replies();
                let mut fetched = Vec::new();
                let t = std::time::Instant::now();
                let payload = diff.pass(
                    &list,
                    |i| {
                        let v = crate::serialize::item_json_named(i, own, &names, &known);
                        if v["reply_to"]["sender"].is_string() {
                            fetched.push(v["reply_to"].clone());
                        }
                        (v, has_readers(i, own))
                    },
                    |_, v| {
                        let event_id = v["event_id"].as_str();
                        let thread_unread = v["thread"]["latest_id"].as_str().map(|latest| {
                            let key = format!("{} {latest}", event_id.unwrap_or_default());
                            unread.get(&key).copied().unwrap_or(false)
                        });
                        let reply = (v["reply_to"]["pending"] == Value::Bool(true))
                            .then(|| v["reply_to"]["event_id"].as_str().and_then(|id| kept.get(id)).cloned())
                            .flatten();
                        Extras {
                            own_read: own_read.as_ref().is_some_and(|id| event_id == Some(id.as_str())),
                            thread_unread,
                            reactions: counts.as_ref().and_then(|c| c.of_row(v, own.as_str())),
                            reply,
                        }
                    },
                );
                pass_us = t.elapsed().as_micros() as u64;
                for reply in &fetched {
                    kept.put(reply);
                }
                payload
            };
            let sent = payload.as_ref().map_or(0, |p| p["items"].as_object().map_or(0, |o| o.len()));
            let full = payload.as_ref().is_some_and(|p| p["full"] == Value::Bool(true));
            tracing::debug!(target: "rustrx::perf", items = items.len(), sent, full, made = diff.made(), pass_us, prep_us = prep.as_micros() as u64,
                            json_us = (pass.elapsed() - prep).as_micros() as u64, "timeline_pass");
            if let Some(payload) = payload {
                emit(payload);
            }
            if let Some(started) = started.take() {
                started();
                // what the first items went out without: the next pass
                // follows at once when it changes anything
                let mut again = Self::receipt_names(room, &items, &mut names).await;
                if again {
                    diff.names_changed();
                }
                for (root, latest, ts, mine) in &threads {
                    again |= Self::cached_thread_unread(room, own, root, latest, *ts, *mine, &mut unread).await;
                }
                if again {
                    let mut drained = Vec::new();
                    while let Some(Some(d)) = stream.next().now_or_never() {
                        drained.extend(d);
                    }
                    if reset(&drained) {
                        diff.resync();
                    }
                    items = timeline.items().await;
                    continue;
                }
            }
            tokio::select! {
                next = stream.next() => {
                    match next {
                        None => break,
                        Some(d) => if reset(&d) { diff.resync() },
                    }
                }
                // a thread read here: its receipt is new, nothing else
                changed = threads_read.changed() => {
                    if changed.is_err() {
                        std::future::pending::<()>().await;
                    }
                    unread.clear();
                }
                // a reaction to a state row came, went or was fetched
                changed = async {
                    match reactions_changed.as_mut() {
                        Some(rx) => rx.changed().await,
                        None => std::future::pending().await,
                    }
                } => {
                    if changed.is_err() {
                        std::future::pending::<()>().await;
                    }
                }
                // the UI lost track (timeline_resync)
                _ = resync.notified() => diff.resync(),
            }
            tokio::time::sleep(TIMELINE_COALESCE).await;
            while let Some(Some(d)) = stream.next().now_or_never() {
                if reset(&d) {
                    diff.resync();
                }
            }
            items = timeline.items().await;
        }
    }

    /// `thread_unread`, remembered per thread and latest reply in `known`
    /// (the room's thread lines and the thread list each keep their own).
    pub(crate) async fn cached_thread_unread(room: &Room, own: &UserId, root: &str, latest: &str, latest_ts: u64,
                                             latest_own: bool, known: &mut HashMap<String, bool>) -> bool {
        let key = format!("{root} {latest}");
        if let Some(u) = known.get(&key) {
            return *u;
        }
        let u = Self::thread_unread(room, own, root, latest, latest_ts, latest_own).await;
        known.insert(key, u);
        u
    }

    pub(crate) async fn thread_unread(room: &Room, own: &UserId, root: &str, latest: &str, latest_ts: u64, latest_own: bool) -> bool {
        if latest_own {
            return false;
        }
        let Ok(root) = EventId::parse(root) else { return false };
        use matrix_sdk::ruma::events::receipt::ReceiptType as Kind;
        for kind in [Kind::Read, Kind::ReadPrivate] {
            for thread in [ReceiptThread::Thread(root.clone()), ReceiptThread::Unthreaded] {
                if let Ok(Some((id, receipt))) = room.load_user_receipt(kind.clone(), &thread, own).await {
                    if id.as_str() == latest || receipt.ts.map_or(false, |t| u64::from(t.0) >= latest_ts) {
                        return false;
                    }
                }
            }
        }
        true
    }

    /// Timeline snapshots for the open room, and who is typing there (the
    /// own user left out). Ends when the timeline's stream does.
    /// `rows_out` turns true once items went out (an order not empty).
    pub(crate) async fn timeline_task(&'static self, room: Room, timeline: Arc<Timeline>, own: OwnedUserId,
                                      reactions: Arc<state_reactions::SharedStateReactions>,
                                      rows_out: tokio::sync::watch::Sender<bool>) {
        let room_id = room.room_id().to_owned();
        let emit = |diff: Value| {
            let rows = diff.get("order").and_then(Value::as_array).is_some_and(|o| !o.is_empty());
            let mut ev = json!({"ev": "timeline", "room_id": room_id.as_str()});
            if let (Value::Object(ev), Value::Object(diff)) = (&mut ev, diff) {
                ev.extend(diff);
            }
            self.emit(ev);
            if rows {
                rows_out.send_replace(true);
            }
        };
        // the guard keeps the sync's reactions coming while this task lives
        let _reactions_guard = Self::watch_state_reactions(&room, &reactions);
        let (replies, resync) = (reactions.replies.clone(), reactions.resync.clone());
        let items = self.stream_timeline(&room, &timeline, &own, emit, || {}, self.threads_read.subscribe(),
                                          Some(reactions), replies, resync);
        // what one may here, sent again when the room's power levels change
        // (another's change of our role): the "/" list and the rows' Remove
        // and Pin ask app.roomMay, which the page asks for only when it opens
        let settings_due = Arc::new(tokio::sync::Notify::new());
        let _levels_guard = {
            let due = settings_due.clone();
            let handle = room.add_event_handler(move |raw: matrix_sdk::ruma::serde::Raw<matrix_sdk::ruma::events::AnySyncStateEvent>| {
                let due = due.clone();
                async move {
                    if changes_room_settings(raw.get_field::<String>("type").ok().flatten().as_deref()) {
                        due.notify_one();
                    }
                }
            });
            room.client().event_handler_drop_guard(handle)
        };
        let settings = async {
            loop {
                settings_due.notified().await;
                if let Err(e) = self.room_settings(room_id.as_str()).await {
                    tracing::info!("room settings: not sent again: {e}");
                }
            }
        };
        // the guard keeps the typing handler registered while this task lives
        let (_typing_guard, mut typing) = room.subscribe_to_typing_notifications();
        let typing = async {
            loop {
                let users = match typing.recv().await {
                    Ok(users) => users,
                    Err(tokio::sync::broadcast::error::RecvError::Lagged(_)) => continue,
                    // no more typing news; the timeline goes on
                    Err(tokio::sync::broadcast::error::RecvError::Closed) => std::future::pending().await,
                };
                let mut who = Vec::new();
                let mut ids = Vec::new();
                for u in users.iter().filter(|u| **u != own) {
                    who.push(member_name(&room, u).await);
                    ids.push(u.to_string());
                }
                // the ids beside the names: each name in its person's colour
                self.emit(json!({"ev": "typing", "room_id": room_id.as_str(), "names": who, "user_ids": ids}));
            }
        };
        // who of the members changed identity (trust.rs): a warning above
        // the composer; never ends on its own, so the timeline goes on
        let identities = self.watch_identities(room.clone());
        // none of these ends while the room is open; one that does ends the
        // others and the room's page stops getting news: said in the log
        let ended = tokio::select! {
            _ = items => "timeline stream",
            _ = typing => "typing",
            _ = settings => "settings",
            _ = identities => "identities",
        };
        tracing::warn!(room = %room_id, ended, "open room: a watch ended, the timeline task with it");
    }

    /// A timeline with this focus; `track` follows the read marker and the
    /// receipts (a timeline made only to send into does not need them);
    /// `hidden` leaves out the kinds of change its bits name (`hidden_kind`).
    pub(crate) async fn build_timeline(&self, room: &Room, focus: TimelineFocus, track: bool, hidden: u8) -> Result<Arc<Timeline>> {
        let thread = match &focus {
            TimelineFocus::Thread { thread_id } => Some(thread_id.clone()),
            _ => None,
        };
        self.note_timeline(room.room_id(), thread.as_deref());
        let mut builder = room.timeline_builder().with_focus(focus);
        if track {
            builder = builder.track_read_marker_and_receipts(TimelineReadReceiptTracking::MessageLikeEvents);
        }
        // the SDK's own filter first (edits, reactions and the like are no
        // rows); it drops every msgtype outside the spec's, so a chat
        // effect's message (Element's /confetti with text) is let through
        // here, or it never showed, and one's own vanished once sent
        // a call room's call notifications are no rows (call_room_notice)
        let call_room = room.is_call();
        builder = builder.event_filter(move |ev, rules| row_filter(ev, rules, hidden, call_room));
        Ok(Arc::new(builder.build().await?))
    }

    /// `at_event`: the history around it instead of the newest messages
    /// (a jump to a date): no receipts tracked, newer messages by
    /// paginate_forward.
    pub(crate) async fn open_room(&'static self, room_id: &str, hidden: u8, at_event: Option<&str>) -> Result<()> {
        let t = std::time::Instant::now();
        let seq = {
            let mut st = self.state.lock().await;
            st.open_seq += 1;
            st.open_seq
        };
        let room = self.room(room_id).await?;
        let client = self.client().await?;
        // the room's draft, from the encrypted store: "draft", read while the
        // subscription and the timeline are set up
        let draft = async {
            match room.load_composer_draft(None).await {
                Ok(draft) => self.emit(json!({"ev": "draft", "room_id": room.room_id().as_str(),
                                              "text": draft.map(|d| d.plain_text).unwrap_or_default()})),
                Err(e) => tracing::warn!("draft: not loaded: {e}"),
            }
            t.elapsed()
        };
        let own = client.user_id().context("no user id")?.to_owned();
        let room_id = room.room_id().to_owned();
        let at_event = at_event.map(EventId::parse).transpose()?;
        let built = async {
            // bound first: the lock is not held across the subscription
            let service = self.state.lock().await.sync_service.clone();
            if let Some(service) = service {
                service.room_list_service().set_room_subscriptions(&[&room_id]).await;
            }
            // every message, thread replies too (marked by their thread_root);
            // the thread's page shows a thread alone, its root a summary
            match &at_event {
                Some(target) => {
                    let focus = TimelineFocus::Event {
                        target: target.clone(),
                        num_context_events: FOCUS_CONTEXT,
                        thread_mode: TimelineEventFocusThreadMode::Automatic { hide_threaded_events: false },
                    };
                    self.build_timeline(&room, focus, false, hidden).await
                }
                None => self.build_timeline(&room, TimelineFocus::Live { hide_threaded_events: false }, true, hidden).await,
            }
        };
        let (draft, timeline) = tokio::join!(draft, built);
        let timeline = timeline?;
        tracing::debug!(target: "rustrx::perf", draft_ms = draft.as_millis() as u64,
                        built_ms = t.elapsed().as_millis() as u64, "open_room");
        let mut st = self.state.lock().await;
        if st.open_seq != seq {
            // a close or another open came while this one was building
            return Ok(());
        }
        // the counts and reply originals of an earlier open, if kept
        let state_reactions = state_reactions::SharedStateReactions::kept(&own, &room_id);
        let (rows_tx, rows_rx) = tokio::sync::watch::channel(false);
        let task = self.rt.spawn(self.timeline_task(room.clone(), timeline.clone(), own, state_reactions.clone(), rows_tx));
        if let Some(previous) = st.open.take() {
            previous.task.abort();
        }
        let rid = room_id.to_string();
        st.open = Some(OpenRoom { room_id, timeline: timeline.clone(), task, state_reactions });
        drop(st);
        // a focused timeline comes with the event's surroundings
        if at_event.is_some() {
            self.spawn_timeline_work(async move { self.first_page_done(seq, &rid, true, rows_rx).await });
            return Ok(());
        }
        // Sliding sync brings a short window; fill the first screen, and
        // reach the unread line in the same page where the count says it
        // is further back (the room page's seek went 30 at a time). A room
        // the event cache has nothing of waits here for the sync's token
        // (up to 3 s in the SDK) and then the server: "first_page" says
        // when it is done, so an empty list means an empty room only then;
        // the count that does not fall back to the last chunk's (unread.rs)
        let first = first_page(super::unread::counts(&room).await.counts.unread);
        let tl = timeline.clone();
        self.spawn_timeline_work(async move {
            let ok = match tl.paginate_backwards(first).await {
                Ok(_) => true,
                Err(e) => {
                    tracing::info!(room = %rid, "first page: {e}");
                    false
                }
            };
            self.first_page_done(seq, &rid, ok, rows_rx).await;
        });
        Ok(())
    }

    /// "first_page" for the open `seq`, unless a close or another open
    /// came since (that one answers for itself). It follows the timeline
    /// event that carries the page's rows: the SDK's timeline takes the
    /// page in on a task of its own, so the pagination ends before those
    /// rows go out (136 to 220 ms on the C2); a room with nothing to show
    /// answers after FIRST_ROWS_WAIT.
    async fn first_page_done(&self, seq: u64, room_id: &str, ok: bool, mut rows_out: tokio::sync::watch::Receiver<bool>) {
        let _ = tokio::time::timeout(FIRST_ROWS_WAIT, rows_out.wait_for(|out| *out)).await;
        if self.state.lock().await.open_seq != seq {
            return;
        }
        self.emit(json!({"ev": "first_page", "room_id": room_id, "ok": ok}));
    }

    /// The UI lost track of a timeline stream (an item it does not have, a
    /// skipped update): the open room's, or the open thread's with
    /// `thread_root`, sends everything again.
    pub(crate) async fn timeline_resync(&self, room_id: &str, thread_root: Option<&str>) -> Result<()> {
        let st = self.state.lock().await;
        let notify = match thread_root {
            Some(root) => st.thread.as_ref().filter(|t| t.room_id == room_id && t.root == root).map(|t| t.resync.clone()),
            None => st.open.as_ref().filter(|o| o.room_id == room_id).map(|o| o.state_reactions.resync.clone()),
        };
        match notify {
            Some(n) => n.notify_one(),
            None => tracing::debug!(room_id, "timeline_resync: not open"),
        }
        Ok(())
    }

    /// The text being written in a room, kept in the SDK's store, which is
    /// encrypted where the store is; empty text removes it.
    pub(crate) async fn save_draft(&self, room_id: &str, text: &str, thread_root: Option<&str>) -> Result<()> {
        let room = self.room(room_id).await?;
        let root = thread_root.map(EventId::parse).transpose()?;
        let root = root.as_deref();
        if text.trim().is_empty() {
            room.clear_composer_draft(root).await?;
        } else {
            let draft = matrix_sdk::ComposerDraft {
                plain_text: text.to_owned(),
                html_text: None,
                draft_type: matrix_sdk::ComposerDraftType::NewMessage,
                attachments: Vec::new(),
            };
            room.save_composer_draft(draft, root).await?;
        }
        Ok(())
    }

    pub(crate) async fn close_room(&self) {
        let open = {
            let mut st = self.state.lock().await;
            st.open_seq += 1;
            st.open.take()
        };
        if let Some(open) = open {
            open.task.abort();
        }
    }

    /// A timeline item by event id, or by transaction id for a local echo.
    fn item_id(event_id: Option<String>, txn_id: Option<String>) -> Result<TimelineEventItemId> {
        if let Some(txn) = given(&txn_id) {
            return Ok(TimelineEventItemId::TransactionId(txn.into()));
        }
        let id = given(&event_id).context("missing field `event_id`")?;
        Ok(TimelineEventItemId::EventId(EventId::parse(id)?))
    }

    /// The open room's timeline when it matches, else a throwaway one.
    pub(crate) async fn timeline_for(&self, room: &Room) -> Result<Arc<Timeline>> {
        let open = {
            let st = self.state.lock().await;
            st.open.as_ref().filter(|o| o.room_id == room.room_id()).map(|o| o.timeline.clone())
        };
        match open {
            Some(tl) => Ok(tl),
            None => {
                self.note_timeline(room.room_id(), None);
                Ok(Arc::new(room.timeline().await?))
            }
        }
    }

    /// Older history; answered by "paginated".
    pub(crate) async fn paginate_back(&self, room_id: &str, count: Option<u16>) -> Result<()> {
        let room = self.room(room_id).await?;
        let tl = self.timeline_for(&room).await?;
        let more = tl.paginate_backwards(count.unwrap_or(PAGINATE_DEFAULT)).await?;
        self.emit(json!({"ev": "paginated", "room_id": room.room_id().as_str(), "at_start": more}));
        Ok(())
    }

    /// Newer history of a room opened at an event; answered by
    /// "paginated_forward". A live timeline is at its end already.
    pub(crate) async fn paginate_forward(&self, room_id: &str, count: Option<u16>) -> Result<()> {
        let room = self.room(room_id).await?;
        let tl = self.timeline_for(&room).await?;
        let at_end = tl.paginate_forwards(count.unwrap_or(PAGINATE_DEFAULT)).await?;
        self.emit(json!({"ev": "paginated_forward", "room_id": room.room_id().as_str(), "at_end": at_end}));
        Ok(())
    }

    /// The first event at or after `ts` in the room, from the server
    /// (/timestamp_to_event): "event_at_time" with `event_id` and its `ts`,
    /// or with `found` false and why (`reason`: "none", "unsupported").
    /// A thread's reply would open the thread alone in a focused timeline:
    /// then the last event before `ts`, the room's own timeline around it.
    pub(crate) async fn event_at_time(&self, room_id: &str, ts: u64) -> Result<()> {
        use matrix_sdk::ruma::api::client::room::get_event_by_timestamp::v1::Request;
        use matrix_sdk::ruma::api::Direction;
        let room = self.room(room_id).await?;
        let client = room.client();
        let at = matrix_sdk::ruma::MilliSecondsSinceUnixEpoch(UInt::try_from(ts).context("time out of range")?);
        let answer = |event: Option<(String, u64)>, reason: &str| {
            let mut v = json!({"ev": "event_at_time", "room_id": room.room_id().as_str(), "asked": ts,
                               "found": event.is_some()});
            match event {
                Some((id, when)) => {
                    v["event_id"] = json!(id);
                    v["ts"] = json!(when);
                }
                None => v["reason"] = json!(reason),
            }
            self.emit(v);
        };
        let mut found = None;
        for dir in [Direction::Forward, Direction::Backward] {
            let request = Request::new(room.room_id().to_owned(), at, dir);
            match client.send(request).await {
                Ok(r) => {
                    let in_thread = match room.load_or_fetch_event(&r.event_id, None).await {
                        Ok(ev) => in_thread(&raw_value(ev.raw())),
                        Err(_) => false,
                    };
                    let hit = (r.event_id.to_string(), u64::from(r.origin_server_ts.0));
                    if !in_thread {
                        found = Some(hit);
                        break;
                    }
                    found.get_or_insert(hit);
                }
                Err(e) => {
                    let api = e.as_client_api_error();
                    let errcode = api.and_then(|a| a.error_kind()).map(|k| k.errcode().to_string());
                    let status = api.map(|a| a.status_code.as_u16());
                    // the request could not be made for this server (no
                    // version of it that knows the endpoint)
                    let unbuildable = matches!(e, matrix_sdk::HttpError::IntoHttp(_));
                    match time_lookup_failure(status, errcode.as_deref(), unbuildable) {
                        // nothing after: the one before is no help either
                        Some("none") if dir == Direction::Forward && found.is_none() => {
                            return Ok(answer(None, "none"));
                        }
                        Some("none") => break,
                        Some(reason) => return Ok(answer(None, reason)),
                        None => return Err(e.into()),
                    }
                }
            }
        }
        answer(found, "none");
        Ok(())
    }

    pub(crate) async fn send_text(
        &self,
        room_id: &str,
        body: &str,
        reply_to: Option<&str>,
        markdown: bool,
        emotes: Option<&HashMap<String, String>>,
        thread_root: Option<&str>,
        kind: TextKind,
        mentions: &[crate::protocol::MentionArg],
        rooms: &[crate::protocol::RoomPillArg],
    ) -> Result<()> {
        let room = self.room(room_id).await?;
        let tl = self.timeline_target(&room, thread_root).await?;
        let rooms = self.room_pills(rooms).await;
        let content = message_content(body, markdown, kind == TextKind::Emote, emotes, mentions, &rooms);
        let content = if kind == TextKind::Notice { into_notice(content) } else { content };
        send_or_reply(&tl, content, reply_to).await
    }

    /// A chat effect's message (/confetti and the like): its msgtype and
    /// the body plain, nothing else, as Element sends it (its
    /// SlashCommands.tsx), so Element and nheko play the effect. Into the
    /// room, never a thread (Element offers them in the room alone, and
    /// its threads play none); a reply stays one.
    pub(crate) async fn send_effect(&self, room_id: &str, body: &str, msgtype: &str, reply_to: Option<&str>) -> Result<()> {
        let content = effect_content(msgtype, body)?;
        let room = self.room(room_id).await?;
        let tl = self.timeline_target(&room, None).await?;
        send_or_reply(&tl, content, reply_to).await
    }

    /// A file; a picture carries its size and a thumbnail made by the UI,
    /// a video its size, duration and a frame as thumbnail, a voice message
    /// its duration. With `gallery`, a picture or video is kept as an item
    /// of that gallery message (MSC4274) until send_gallery sends it.
    #[allow(clippy::too_many_arguments)]
    pub(crate) async fn send_file(
        &self,
        room_id: &str,
        path: String,
        mime: Option<&str>,
        caption: Option<&str>,
        w: Option<u64>,
        h: Option<u64>,
        thumb_path: Option<String>,
        thumb_w: Option<u64>,
        thumb_h: Option<u64>,
        blurhash: Option<String>,
        voice: bool,
        duration_ms: Option<u64>,
        thread_root: Option<&str>,
        spoiler: bool,
        reply_to: Option<&str>,
        gallery: Option<(&str, usize)>,
    ) -> Result<()> {
        let room = self.room(room_id).await?;
        let prepared = prepared_attachment(path, mime, w, h, thumb_path, thumb_w, thumb_h, blurhash, voice, duration_ms, spoiler).await;
        // a gallery's item that cannot go: marked failed, so send_gallery
        // does not wait for it
        let (path, mime, mut config) = match prepared {
            Ok(p) => p,
            Err(e) => {
                if let Some((id, at)) = gallery {
                    if let Ok(mut pending) = pending_galleries().lock() {
                        pending.entry(gallery_key(room.room_id().as_str(), id)).or_default().insert(at, None);
                    }
                }
                return Err(e);
            }
        };
        if let Some((id, at)) = gallery {
            if voice || !(mime.type_() == mime::IMAGE || mime.type_() == mime::VIDEO) {
                if let Ok(mut pending) = pending_galleries().lock() {
                    pending.entry(gallery_key(room.room_id().as_str(), id)).or_default().insert(at, None);
                }
                bail!("a gallery holds pictures and videos only");
            }
            let info = config.info.take().unwrap_or_else(|| {
                if mime.type_() == mime::VIDEO {
                    AttachmentInfo::Video(BaseVideoInfo::default())
                } else {
                    AttachmentInfo::Image(BaseImageInfo::default())
                }
            });
            let item = matrix_sdk_ui::timeline::GalleryItemInfo {
                source: AttachmentSource::File(path),
                content_type: mime,
                attachment_info: info,
                caption: None,
                thumbnail: config.thumbnail.take(),
                extra_content: config.extra_content.take(),
            };
            let mut pending = pending_galleries().lock().map_err(|_| anyhow!("gallery: poisoned"))?;
            let items = pending.entry(gallery_key(room.room_id().as_str(), id)).or_default();
            if at >= crate::consts::GALLERY_MESSAGE_MAX_ITEMS {
                items.insert(at, None);
                bail!("a gallery holds at most {} items", crate::consts::GALLERY_MESSAGE_MAX_ITEMS);
            }
            items.insert(at, Some(item));
            return Ok(());
        }
        let tl = self.timeline_target(&room, thread_root).await?;
        if let Some(caption) = caption {
            config.caption = Some(TextMessageEventContent::markdown(caption));
        }
        // a reply (a voice message recorded while replying)
        if let Some(reply) = reply_to {
            config.in_reply_to = Some(EventId::parse(reply)?);
        }
        // through the send queue: the message shows at once as a local
        // echo with its upload progress, instead of only once uploaded
        tl.send_attachment(path, mime, config).use_send_queue().await?;
        Ok(())
    }

    /// The items send_file kept for this gallery, as one gallery message
    /// with the caption (several pictures in one message, MSC4274); one
    /// item alone goes as a picture or video of its own, as other clients
    /// show that one best. None kept (each refused before): an error.
    pub(crate) async fn send_gallery(
        &self,
        room_id: &str,
        gallery: &str,
        caption: Option<&str>,
        thread_root: Option<&str>,
        count: Option<usize>,
    ) -> Result<()> {
        let room = self.room(room_id).await?;
        let key = gallery_key(room.room_id().as_str(), gallery);
        // the items' send_file commands run beside this one: wait until
        // each has come (prepared or failed), at most GALLERY_WAIT
        let started = std::time::Instant::now();
        loop {
            let done = {
                let pending = pending_galleries().lock().map_err(|_| anyhow!("gallery: poisoned"))?;
                gallery_complete(pending.get(&key), count)
            };
            if done || started.elapsed() >= crate::consts::GALLERY_WAIT {
                break;
            }
            tokio::time::sleep(std::time::Duration::from_millis(50)).await;
        }
        let items = gallery_items(
            pending_galleries().lock().map_err(|_| anyhow!("gallery: poisoned"))?.remove(&key).unwrap_or_default(),
        );
        let tl = self.timeline_target(&room, thread_root).await?;
        let caption = caption.map(TextMessageEventContent::markdown);
        let count = items.len();
        let mut items = items.into_iter();
        match (items.next(), count) {
            (None, _) => bail!("the gallery has no items"),
            (Some(one), 1) => {
                let AttachmentSource::File(path) = one.source else { bail!("gallery: no file") };
                let mut config = AttachmentConfig::default();
                config.info = Some(one.attachment_info);
                config.thumbnail = one.thumbnail;
                config.extra_content = one.extra_content;
                config.caption = caption;
                tl.send_attachment(path, one.content_type, config).use_send_queue().await?;
            }
            (Some(first), _) => {
                let mut config = matrix_sdk_ui::timeline::GalleryConfig::new().add_item(first).caption(caption);
                for item in items {
                    config = config.add_item(item);
                }
                tracing::info!(items = count, "send_gallery");
                tl.send_gallery(config).await?;
            }
        }
        Ok(())
    }

    pub(crate) async fn react(&self, room_id: &str, event_id: &str, key: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let event = EventId::parse(event_id)?;
        // a state row of the open room: counted here, not by the timeline
        if let Some(shared) = self.open_state_reactions(&room).await.filter(|s| s.tracks(event.as_str())) {
            return Self::toggle_state_reaction(&room, &shared, &event, key).await;
        }
        let id = TimelineEventItemId::EventId(event.clone());
        let toggled = match self.timeline_holding(&room, Some(event_id)).await {
            Ok(tl) => tl.toggle_reaction(&id, key).await.map_err(|e| anyhow!("{e}")),
            Err(e) => Err(e),
        };
        if let Err(e) = toggled {
            // not in a timeline here: a notification's reaction, perhaps in
            // the process woken for a push, which syncs nothing. Sent as it
            // is, through the room's send queue.
            tracing::info!("react: {e}; sent without the timeline");
            use matrix_sdk::ruma::events::{reaction::ReactionEventContent, relation::Annotation};
            let content = ReactionEventContent::new(Annotation::new(event, key.to_owned()));
            room.send_queue().send(content.into()).await?;
        }
        Ok(())
    }

    /// A sent event is redacted; a local echo (txn_id) is discarded.
    pub(crate) async fn redact(
        &self,
        room_id: &str,
        event_id: Option<String>,
        txn_id: Option<String>,
        reason: Option<&str>,
    ) -> Result<()> {
        let room = self.room(room_id).await?;
        let tl = self.timeline_holding(&room, event_id.as_deref()).await?;
        let echo = given(&txn_id).is_some();
        tl.redact(&Self::item_id(event_id, txn_id)?, reason).await?;
        // a discarded echo may be the one its room's queue stopped at
        if echo {
            room.send_queue().set_enabled(true);
        }
        Ok(())
    }

    /// A message changed. Made as a new message is (an edited "||secret||"
    /// lost its spoiler and other clients showed it in the clear; pills
    /// and custom emoji fell back to plain text): with the custom emoji
    /// and people the UI names, and those of the message as it was whose
    /// shortcode or name is still in the text.
    #[allow(clippy::too_many_arguments)]
    pub(crate) async fn edit(&self, room_id: &str, event_id: Option<String>, txn_id: Option<String>, body: &str,
                             emotes: Option<&HashMap<String, String>>, mentions: &[crate::protocol::MentionArg],
                             rooms: &[crate::protocol::RoomPillArg]) -> Result<()> {
        let room = self.room(room_id).await?;
        let rooms = self.room_pills(rooms).await;
        let tl = self.timeline_holding(&room, event_id.as_deref()).await?;
        let id = Self::item_id(event_id, txn_id)?;
        // a picture's, video's or file's edit is its caption: the file
        // stays; an /me stays an /me (it became plain text)
        let item = match &id {
            TimelineEventItemId::EventId(e) => tl.item_by_event_id(e).await,
            TimelineEventItemId::TransactionId(_) => {
                tl.items().await.iter().rev().filter_map(|i| i.as_event()).find(|e| e.identifier() == id).cloned()
            }
        };
        let msgtype = item.as_ref().and_then(|i| i.content().as_message()).map(|m| m.msgtype());
        // the SDK edits a caption of one file only (the UI offers no edit)
        if matches!(msgtype, Some(MessageType::Gallery(_))) {
            bail!("a gallery cannot be edited");
        }
        let target = EditTarget::of(msgtype);
        let edited = edit_of(&target, body, emotes, mentions, &rooms);
        tl.edit(&id, edited).await?;
        Ok(())
    }

    /// A message's earlier versions, newest first, each with its time:
    /// "edit_history". The timeline keeps the latest edit only, so the
    /// edits are asked of the server (relations of type m.replace, by type
    /// only: in an encrypted room it sees m.room.encrypted), decrypted by
    /// the SDK, a bounded number of pages.
    pub(crate) async fn edit_history(&self, room_id: &str, event_id: &str) -> Result<()> {
        use matrix_sdk::room::{IncludeRelations, RelationsOptions};
        use matrix_sdk::ruma::events::relation::RelationType;
        let room = self.room(room_id).await?;
        let id = EventId::parse(event_id)?;
        let tl = self.timeline_holding(&room, Some(event_id)).await?;
        let item = tl.item_by_event_id(&id).await.context("the message is not in the loaded timeline")?;
        let mut original = item.original_json().map(raw_value).context("no source for this message yet")?;
        // the target and its sender as the timeline knows them, not as the JSON may lack them
        original["event_id"] = json!(event_id);
        original["sender"] = json!(item.sender().as_str());
        let mut opts = RelationsOptions {
            include_relations: IncludeRelations::RelationsOfType(RelationType::Replacement),
            limit: Some(UInt::from(EDIT_HISTORY_PAGE)),
            ..Default::default()
        };
        let mut edits = Vec::new();
        let mut more = false;
        for page in 1..=EDIT_HISTORY_PAGES {
            let found = room.relations(id.clone(), opts.clone()).await?;
            edits.extend(found.chunk.iter().map(|ev| raw_value(ev.raw())));
            match found.next_batch_token {
                Some(token) if page < EDIT_HISTORY_PAGES => opts.from = Some(token),
                Some(_) => more = true,
                None => break,
            }
        }
        let versions = edit_versions(&original, &edits);
        self.emit(json!({"ev": "edit_history", "event_id": event_id, "versions": versions, "more": more}));
        Ok(())
    }


    /// A message sent again into another room of this account (matrix-sdk
    /// has no helper for it): the content as it reads now, its latest edit
    /// in, without its reply, thread or mentions (they meant the other
    /// room). A file's or picture's address and key are in the content, so
    /// nothing is uploaded again. "forwarded" once it is in the target's
    /// send queue.
    pub(crate) async fn forward(&self, room_id: &str, event_id: &str, to_room: &str) -> Result<()> {
        use matrix_sdk::ruma::events::AnyMessageLikeEventContent;
        use matrix_sdk_ui::timeline::MsgLikeKind;
        let room = self.room(room_id).await?;
        let target = self.room(to_room).await?;
        if target.state() != RoomState::Joined {
            bail!("only a joined room can be forwarded to");
        }
        let tl = self.timeline_holding(&room, Some(event_id)).await?;
        let item = tl
            .item_by_event_id(&EventId::parse(event_id)?)
            .await
            .context("the message is not in the loaded timeline")?;
        let kind = item.content().as_msglike().map(|m| &m.kind);
        // into a room that is not (known to be) encrypted, a file from an
        // encrypted one goes as a fresh unencrypted upload: the original's
        // reference would put its key and address into that room's history
        // (content audit). The upload shows as any other.
        let plain_target = !target.encryption_state().is_encrypted();
        let content: AnyMessageLikeEventContent = match kind {
            // a place's map picture is no file of its own: left out
            Some(MsgLikeKind::Message(message)) if plain_target && carries_key(message.msgtype())
                && matches!(message.msgtype(), MessageType::Location(_)) => {
                let mut msgtype = message.msgtype().clone();
                if let MessageType::Location(l) = &mut msgtype {
                    if let Some(info) = l.info.as_mut() {
                        info.thumbnail_source = None;
                        info.thumbnail_info = None;
                    }
                }
                RoomMessageEventContent::new(msgtype).into()
            }
            Some(MsgLikeKind::Message(message)) if plain_target && carries_key(message.msgtype()) => {
                self.forward_copy(&target, message.msgtype()).await?;
                self.emit(json!({"ev": "forwarded", "room_id": room_id, "event_id": event_id, "to_room": target.room_id().as_str()}));
                return Ok(());
            }
            Some(MsgLikeKind::Message(message)) => RoomMessageEventContent::new(message.msgtype().clone()).into(),
            Some(MsgLikeKind::Sticker(sticker)) if plain_target && sticker_carries_key(sticker.content()) => {
                let st = sticker.content();
                let client = self.client().await?;
                let bytes = Self::fetch_media(&client, st, false).await?.context("media not available")?;
                let mime = st.info.mimetype.as_deref().and_then(|m| m.parse().ok()).unwrap_or(mime::IMAGE_PNG);
                let url = client.media().upload(&mime, bytes, None).await?.content_uri;
                let mut info = st.info.clone();
                info.thumbnail_source = None;
                info.thumbnail_info = None;
                StickerEventContent::new(st.body.clone(), info, url).into()
            }
            Some(MsgLikeKind::Sticker(sticker)) => {
                let mut content = sticker.content().clone();
                content.relates_to = None;
                content.into()
            }
            Some(MsgLikeKind::Poll(_)) => bail!("polls cannot be forwarded"),
            Some(MsgLikeKind::LiveLocation(_)) => bail!("a live location cannot be forwarded"),
            Some(MsgLikeKind::UnableToDecrypt(_)) => bail!("a message that cannot be read here cannot be forwarded"),
            Some(MsgLikeKind::Redacted) => bail!("a removed message cannot be forwarded"),
            _ => bail!("only messages, files, pictures and stickers can be forwarded"),
        };
        target.send_queue().send(content).await?;
        self.emit(json!({"ev": "forwarded", "room_id": room_id, "event_id": event_id, "to_room": target.room_id().as_str()}));
        Ok(())
    }

    /// A forwarded file sent anew, unencrypted: its bytes (decrypted), its
    /// name, caption, size and dimensions, and its thumbnail as data, all
    /// through the send queue as send_file does. No reference of the
    /// original goes out.
    async fn forward_copy(&self, target: &Room, msgtype: &MessageType) -> Result<()> {
        let client = self.client().await?;
        let (bytes, name, mime, info, thumb, caption, formatted) = match msgtype {
            MessageType::Image(c) => (
                Self::fetch_media(&client, c, false).await?,
                c.filename(),
                c.info.as_ref().and_then(|i| i.mimetype.clone()),
                c.info.as_ref().map(|i| AttachmentInfo::Image(BaseImageInfo {
                    width: i.width, height: i.height, size: i.size,
                    blurhash: i.blurhash.clone().filter(|b| crate::serialize::blurhash_ok(b)),
                    ..Default::default()
                })),
                c.info.as_ref().and_then(|i| i.thumbnail_source.clone().zip(i.thumbnail_info.clone())),
                c.caption(),
                c.formatted_caption(),
            ),
            MessageType::Video(c) => (
                Self::fetch_media(&client, c, false).await?,
                c.filename(),
                c.info.as_ref().and_then(|i| i.mimetype.clone()),
                c.info.as_ref().map(|i| AttachmentInfo::Video(BaseVideoInfo {
                    width: i.width, height: i.height, size: i.size, duration: i.duration,
                    blurhash: i.blurhash.clone().filter(|b| crate::serialize::blurhash_ok(b)),
                    ..Default::default()
                })),
                c.info.as_ref().and_then(|i| i.thumbnail_source.clone().zip(i.thumbnail_info.clone())),
                c.caption(),
                c.formatted_caption(),
            ),
            MessageType::Audio(c) => (
                Self::fetch_media(&client, c, false).await?,
                c.filename(),
                c.info.as_ref().and_then(|i| i.mimetype.clone()),
                c.info.as_ref().map(|i| {
                    let base = BaseAudioInfo { duration: i.duration, size: i.size, ..Default::default() };
                    if c.voice.is_some() { AttachmentInfo::Voice(base) } else { AttachmentInfo::Audio(base) }
                }),
                None,
                c.caption(),
                c.formatted_caption(),
            ),
            MessageType::File(c) => (
                Self::fetch_media(&client, c, false).await?,
                c.filename(),
                c.info.as_ref().and_then(|i| i.mimetype.clone()),
                c.info.as_ref().map(|i| AttachmentInfo::File(BaseFileInfo { size: i.size })),
                c.info.as_ref().and_then(|i| i.thumbnail_source.clone().zip(i.thumbnail_info.clone())),
                c.caption(),
                c.formatted_caption(),
            ),
            _ => bail!("only files, pictures, videos and sounds are sent anew"),
        };
        let bytes = bytes.context("media not available")?;
        let mime = mime
            .and_then(|m| m.parse::<mime::Mime>().ok())
            .unwrap_or_else(|| mime_guess::from_path(name).first_or_octet_stream());
        let mut config = AttachmentConfig::default();
        config.info = info;
        // the thumbnail as data too, where it says its size (else none:
        // the other side draws the file itself)
        if let Some((source, ti)) = thumb {
            if let (Some(w), Some(h)) = (ti.width, ti.height) {
                let request = MediaRequestParameters { source, format: MediaFormat::File };
                if let Ok(data) = client.media().get_media_content(&request, true).await {
                    let content_type = ti.mimetype.as_deref().and_then(|m| m.parse().ok()).unwrap_or(mime::IMAGE_JPEG);
                    let size = UInt::try_from(data.len() as u64).unwrap_or_default();
                    config.thumbnail = Some(Thumbnail { data, content_type, width: w, height: h, size });
                }
            }
        }
        if let Some(caption) = caption {
            config.caption = Some(match formatted {
                Some(f) => TextMessageEventContent::html(caption, f.body.clone()),
                None => TextMessageEventContent::plain(caption),
            });
        }
        let tl = self.timeline_target(target, None).await?;
        let source = AttachmentSource::Data { bytes, filename: name.to_owned() };
        tl.send_attachment(source, mime, config).use_send_queue().await?;
        Ok(())
    }

    /// A reply typed into a notification, sent through the room's send
    /// queue and followed until the server took it: "reply_sent". A process
    /// woken for a push is gone soon after, and an error then showed nowhere
    /// and the text was lost (0.8 audit). So a refusal, no answer within
    /// NOTIFICATION_REPLY_WAIT, or any error before is "reply_failed": the
    /// message is taken back out of the queue (it would otherwise go out
    /// later, unseen, after the user typed it again) and its text added to
    /// the room's draft. Errors never come as "error" here.
    pub(crate) async fn notification_reply(&self, room_id: &str, body: &str) {
        match self.send_and_wait(room_id, body).await {
            Ok(()) => self.emit(json!({"ev": "reply_sent", "room_id": room_id})),
            Err(e) => {
                tracing::warn!(room = %room_id, "notification reply not sent: {e:#}");
                let kept = self.keep_as_draft(room_id, body).await;
                if let Err(d) = &kept {
                    tracing::warn!(room = %room_id, "notification reply: not kept as draft: {d:#}");
                }
                self.emit(json!({"ev": "reply_failed", "room_id": room_id, "kept": kept.is_ok(),
                                 "message": format!("{e:#}")}));
            }
        }
    }

    async fn send_and_wait(&self, room_id: &str, body: &str) -> Result<()> {
        use matrix_sdk::send_queue::RoomSendQueueUpdate;
        // restricted mode's hold (trust.rs): a failed reply, kept as draft
        self.refuse_held_send(room_id).await?;
        let room = self.room(room_id).await?;
        let queue = room.send_queue();
        // subscribed before the send: its echo and its outcome come after
        let (_, mut updates) = queue.subscribe().await?;
        // a queue an earlier network error switched off would hold it back
        queue.set_enabled(true);
        let handle = queue.send(message_content(body, true, false, None, &[], &[]).into()).await?;
        let outcome = tokio::time::timeout(NOTIFICATION_REPLY_WAIT, async {
            // the send handle does not say its transaction id: the first new
            // echo after the send is ours (nothing else sends here meanwhile)
            let mut ours = None;
            loop {
                match updates.recv().await {
                    Ok(RoomSendQueueUpdate::NewLocalEvent(echo)) if ours.is_none() => ours = Some(echo.transaction_id),
                    Ok(RoomSendQueueUpdate::SentEvent { transaction_id, .. }) if ours.as_ref() == Some(&transaction_id) => {
                        return Ok(());
                    }
                    Ok(RoomSendQueueUpdate::SendError { transaction_id, error, .. }) if ours.as_ref() == Some(&transaction_id) => {
                        return Err(anyhow!("{error}"));
                    }
                    Ok(_) => {}
                    Err(e) => return Err(anyhow!("send queue: {e}")),
                }
            }
        })
        .await
        .unwrap_or_else(|_| Err(anyhow!("no answer from the server in time")));
        if let Err(e) = outcome {
            // sent after all in the meantime: then it counts as sent
            match handle.abort().await {
                Ok(true) => {}
                Ok(false) => {
                    tracing::info!("notification reply: went out while it was given up");
                    return Ok(());
                }
                Err(a) => tracing::warn!(room = %room_id, "notification reply: not taken back out of the queue: {a}"),
            }
            // the error switched the room's queue off: on again for the rest
            queue.set_enabled(true);
            return Err(e);
        }
        Ok(())
    }

    /// A reply that was not sent goes into the room's draft, after what was
    /// there; "draft" tells the bridge.
    async fn keep_as_draft(&self, room_id: &str, body: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let old = room.load_composer_draft(None).await?.map(|d| d.plain_text).unwrap_or_default();
        let text = if old.trim().is_empty() { body.to_owned() } else { format!("{}\n{body}", old.trim_end()) };
        self.save_draft(room_id, &text, None).await?;
        self.emit(json!({"ev": "draft", "room_id": room.room_id().as_str(), "text": text}));
        Ok(())
    }

    pub(crate) async fn poll_vote(&self, room_id: &str, event_id: &str, answers: Vec<String>) -> Result<()> {
        let room = self.room(room_id).await?;
        let poll = EventId::parse(event_id)?;
        room.send(UnstablePollResponseEventContent::new(answers, poll)).await?;
        Ok(())
    }

    pub(crate) async fn report(&self, room_id: &str, event_id: &str, reason: Option<&str>) -> Result<()> {
        let room = self.room(room_id).await?;
        let event_id = EventId::parse(event_id)?;
        room.report_content(event_id, reason.map(str::to_owned)).await?;
        Ok(())
    }

    /// The event's JSON as received, and its latest edit: "event_source".
    pub(crate) async fn event_source(&self, room_id: &str, event_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let tl = self.timeline_holding(&room, Some(event_id)).await?;
        let item = tl
            .item_by_event_id(&EventId::parse(event_id)?)
            .await
            .context("the message is not in the loaded timeline")?;
        // as received where it cannot be read
        let pretty = |raw: &matrix_sdk::ruma::serde::Raw<_>| match raw_value(raw) {
            Value::Null => raw.json().get().to_owned(),
            v => serde_json::to_string_pretty(&v).unwrap_or_else(|_| raw.json().get().to_owned()),
        };
        let original = item.original_json().map(&pretty).context("no source for this message yet")?;
        let edit = item.latest_edit_json().map(&pretty);
        self.emit(json!({"ev": "event_source", "event_id": event_id, "json": original, "edit": edit}));
        Ok(())
    }

    pub(crate) async fn mark_read(&self, room_id: &str, private: bool, marker: bool, event_id: Option<&str>) -> Result<()> {
        let room = self.room(room_id).await?;
        // read up to one message, the one the reader saw last
        if let Some(event_id) = event_id {
            let receipts = read_receipts(EventId::parse(event_id)?, private, marker);
            // the open room's timeline refuses a receipt older than ours;
            // a flush can arrive after the room was closed (commands run
            // side by side): then straight to the room, never the whole
            // room's newest, which would mark unseen messages read
            let tl = {
                let st = self.state.lock().await;
                st.open.as_ref().filter(|o| o.room_id == room.room_id()).map(|o| o.timeline.clone())
            };
            match tl {
                Some(tl) => tl.send_multiple_receipts(receipts).await?,
                // the timeline's order check, by the events' times: a late
                // flush must not move the receipt back past what was read
                // since (in another client, or in this room reopened)
                None => {
                    let target = EventId::parse(event_id)?;
                    if receipt_moves_back(Self::own_receipt_ts(&room).await, Self::event_ts(&room, &target).await) {
                        tracing::info!(room = %room.room_id(), "mark_read: older than the receipt there, not sent");
                        return Ok(());
                    }
                    room.send_multiple_receipts(receipts).await?
                }
            }
            // "Mark as unread" ends with any reading; the timeline sends
            // no receipt it has sent before, and then clears nothing
            let _ = room.set_unread_flag(false).await;
            return Ok(());
        }
        // the open room's timeline knows its newest item; any other room
        // gets the receipt on its latest event (a throwaway timeline is
        // empty and marked nothing, so "Mark as read" in the list did nothing)
        let is_open = {
            let st = self.state.lock().await;
            st.open.as_ref().map(|o| o.room_id == room.room_id()).unwrap_or(false)
        };
        // a private receipt moves our marker without telling the room
        let kind = if private { ReceiptType::ReadPrivate } else { ReceiptType::Read };
        // The fully-read marker is where a room opens: only our own
        // account sees it, so it moves with "receipts off" too.
        // Without it a room opened where another client left it.
        // Without `marker` (read on opening) it stays where the messages
        // were last shown, so the unread line is still there to read from.
        if is_open {
            let tl = self.timeline_for(&room).await?;
            tl.mark_as_read(kind).await?;
            if marker {
                tl.mark_as_read(ReceiptType::FullyRead).await?;
            }
        } else if let Some(event_id) = crate::serialize::latest_event_id(&room) {
            room.send_single_receipt(kind, ReceiptThread::Unthreaded, event_id.clone()).await?;
            if marker {
                room.send_single_receipt(ReceiptType::FullyRead, ReceiptThread::Unthreaded, event_id).await?;
            }
        }
        let _ = room.set_unread_flag(false).await;
        Ok(())
    }

    /// When an event was sent (ms), from the event cache or the server.
    async fn event_ts(room: &Room, event_id: &EventId) -> Option<u64> {
        let config = matrix_sdk::config::RequestConfig::short_retry();
        let event = room.load_or_fetch_event(event_id, Some(config)).await.ok()?;
        event.timestamp().map(|t| u64::from(t.0))
    }

    /// When the event under our newest read receipt (public or private,
    /// not in a thread) was sent; None when there is none or it is unknown.
    async fn own_receipt_ts(room: &Room) -> Option<u64> {
        use matrix_sdk::ruma::events::receipt::ReceiptType as Kind;
        let own = room.own_user_id().to_owned();
        let mut newest = None;
        for kind in [Kind::Read, Kind::ReadPrivate] {
            if let Ok(Some((id, _))) = room.load_user_receipt(kind, &ReceiptThread::Unthreaded, &own).await {
                newest = newest.max(Self::event_ts(room, &id).await);
            }
        }
        newest
    }

    pub(crate) async fn typing(&self, room_id: &str, typing: bool) -> Result<()> {
        let room = self.room(room_id).await?;
        room.typing_notice(typing).await?;
        Ok(())
    }

    pub(crate) async fn fetch_media<C: MediaEventContent>(
        client: &Client,
        content: &C,
        thumb: bool,
    ) -> Result<Option<Vec<u8>>> {
        if thumb {
            let settings = MediaThumbnailSettings::new(MEDIA_THUMB_PX.into(), MEDIA_THUMB_PX.into());
            Ok(client.media().get_thumbnail(content, settings, true).await?)
        } else {
            Ok(client.media().get_file(content, true).await?)
        }
    }

    /// A file whose encrypted form came without its checksum (a bridge's,
    /// serialize.rs `lenient_message`): the SDK refuses to decrypt it
    /// (MissingHash), so its bytes are fetched as they are and decrypted
    /// here, unchecked; the chat says so. The thumbnail where one is asked
    /// and there, else the file.
    pub(crate) async fn fetch_unhashed<C: MediaEventContent>(client: &Client, content: &C, thumb: bool) -> Result<Option<Vec<u8>>> {
        let source = if thumb { content.thumbnail_source().or_else(|| content.source()) } else { content.source() };
        let Some(source) = source else { return Ok(None) };
        let (url, file) = match &source {
            MediaSource::Plain(url) => (url.clone(), None),
            MediaSource::Encrypted(f) => (f.url.clone(), Some(f.as_ref())),
        };
        let request = MediaRequestParameters { source: MediaSource::Plain(url), format: MediaFormat::File };
        let mut bytes = client.media().get_media_content(&request, true).await?;
        if let Some(f) = file {
            decrypt_unhashed(f, &mut bytes)?;
        }
        Ok(Some(bytes))
    }

    /// `index`: the item of a gallery message (MSC4274), fetched, cached
    /// and exported as that picture alone would be; its own cache name.
    pub(crate) async fn get_media(&'static self, room_id: &str, event_id: &str, thumb: bool, dest_dir: Option<String>,
                                  index: Option<usize>) -> Result<()> {
        let t = std::time::Instant::now();
        let generation = self.generation().await;
        let room = self.room(room_id).await?;
        let client = self.client().await?;
        let tl = self.timeline_holding(&room, Some(event_id)).await?;
        let event = EventId::parse(event_id)?;
        let mut item = tl.item_by_event_id(&event).await;
        // a picture or file of the media page older than the chat's history
        if item.is_none() {
            if let Some(gallery) = self.gallery_timeline(room.room_id()).await {
                item = gallery.item_by_event_id(&event).await;
            }
        }
        let item = item.context("event not in timeline")?;
        // what the event says of its file: the type, and the size where the
        // file itself is asked (a thumbnail's own size is not known)
        // a file without its checksum (serialize.rs lenient_message): read
        // here as the chat reads it, fetched and decrypted without the SDK
        let lenient = match item.content() {
            matrix_sdk_ui::timeline::TimelineItemContent::FailedToParseMessageLike { .. } => item
                .original_json()
                .and_then(|raw| serde_json::from_str::<Value>(raw.json().get()).ok())
                .as_ref()
                .and_then(crate::serialize::lenient_message),
            _ => None,
        };
        let msgtype = item.content().as_message().map(|m| m.msgtype()).or(lenient.as_ref());
        let one = match index {
            Some(i) => Some(msgtype.and_then(|m| crate::serialize::gallery_item(m, i)).context("no such gallery item")?),
            None => None,
        };
        let msgtype = if one.is_some() { one.as_ref() } else { msgtype };
        let (mime, size) = match msgtype {
            Some(MessageType::Image(c)) => (c.info.as_ref().and_then(|i| i.mimetype.clone()),
                                            c.info.as_ref().and_then(|i| i.size).filter(|_| !thumb)),
            Some(MessageType::Video(c)) => (c.info.as_ref().and_then(|i| i.mimetype.clone()),
                                            c.info.as_ref().and_then(|i| i.size).filter(|_| !thumb)),
            Some(MessageType::File(c)) => (c.info.as_ref().and_then(|i| i.mimetype.clone()), c.info.as_ref().and_then(|i| i.size)),
            Some(MessageType::Audio(c)) => (c.info.as_ref().and_then(|i| i.mimetype.clone()), c.info.as_ref().and_then(|i| i.size)),
            _ => match item.content().as_sticker() {
                Some(st) => (None, st.content().info.size),
                None => bail!("no media in this event"),
            },
        };
        let mime_ext = mime.as_deref().and_then(|m| mime_guess::get_mime_extensions_str(m).and_then(|e| e.first().copied()));
        let media_dir = self.data_dir.join(MEDIA_DIR);
        // the cache's name by room and event, which no other pair shares
        // (files of 0.8.3 and before, by the event id's letters and digits,
        // are no longer looked for and go with the sweep)
        let item_no = index.map(|i| i.to_string());
        let mut name_parts = vec![room.room_id().as_str(), event_id];
        name_parts.extend(item_no.as_deref());
        let stem = format!("{}{}", crate::serialize::cache_name(&name_parts), if thumb { "-thumb" } else { "" });
        // the file from an earlier run, under any name this function gives
        // (below); not for an edited message whose file may be another one
        // (one whose caption alone changed keeps its file)
        media_cache::swept(&media_dir).await;
        let drawn = thumb || matches!(msgtype, Some(MessageType::Image(_))) || item.content().as_sticker().is_some();
        let edited = item.content().as_message().is_some_and(|m| m.is_edited());
        let cached = if edited && !same_media_after_edit(item.original_json().map(raw_value).as_ref(),
                                                         item.latest_edit_json().map(raw_value).as_ref()) {
            None
        } else {
            let mut exts: Vec<&str> = MEDIA_EXTENSIONS.to_vec();
            // (a drawn one never has the sender's type as its name)
            exts.extend(mime_ext.filter(|_| !drawn).into_iter().chain(Some("bin")).filter(|e| !MEDIA_EXTENSIONS.contains(e)));
            let (dir, stem) = (media_dir.clone(), stem.clone());
            tokio::task::spawn_blocking(move || media_cache::find_existing(&dir, &stem, &exts, size.map(u64::from)))
                .await
                .unwrap_or(None)
        };
        let exported = dest_dir.is_some();
        if let (Some(p), false) = (&cached, exported) {
            let touched = p.clone();
            tokio::task::spawn_blocking(move || media_cache::touch(&touched));
            tracing::debug!(target: "rustrx::perf", cached = true, ms = t.elapsed().as_millis() as u64, "get_media");
            self.emit(json!({"ev": "media", "room_id": room.room_id().as_str(), "event_id": event_id,
                             "index": index, "thumb": thumb, "exported": false, "path": p.to_string_lossy()}));
            return Ok(());
        }
        let bytes = match &cached {
            // a copy for other apps of a file already here (a video above
            // the SDK cache's 20 MB was downloaded again for each)
            Some(p) => tokio::fs::read(p).await?,
            None if lenient.is_some() => match msgtype {
                Some(MessageType::Image(c)) => Self::fetch_unhashed(&client, c, thumb).await?,
                Some(MessageType::File(c)) => Self::fetch_unhashed(&client, c, false).await?,
                Some(MessageType::Audio(c)) => Self::fetch_unhashed(&client, c, false).await?,
                Some(MessageType::Video(c)) => Self::fetch_unhashed(&client, c, thumb).await?,
                _ => bail!("no media in this event"),
            }
            .context("media not available")?,
            None => match msgtype {
                Some(MessageType::Image(c)) => Self::fetch_media(&client, c, thumb).await?,
                Some(MessageType::File(c)) => Self::fetch_media(&client, c, false).await?,
                Some(MessageType::Audio(c)) => Self::fetch_media(&client, c, false).await?,
                Some(MessageType::Video(c)) => Self::fetch_media(&client, c, thumb).await?,
                _ => match item.content().as_sticker() {
                    Some(st) => Self::fetch_media(&client, st.content(), false).await?,
                    None => bail!("no media in this event"),
                },
            }
            .context("media not available")?,
        };
        // the extension from what the file is: a thumbnail is a JPEG or PNG
        // whatever the original was, and Qt picks its image reader by the
        // extension (a JPEG named .webp or .mp4 showed nothing); else the
        // message's type. What the chat draws as a picture (a thumbnail, a
        // picture, a sticker) is named only by its bytes: anything but
        // JPEG, PNG, GIF and WebP is .bin and shows as a file (audit UC2:
        // the sender's type picked Qt's decoder, SVG and TIFF included)
        let ext = if drawn && !exported {
            picture_extension(&bytes).unwrap_or("bin")
        } else {
            export_extension(&bytes, mime.as_deref())
        };
        // "dest_dir": a copy for other apps (the data dir is private to the
        // sandbox; the UI's staging folder, from where it places the copy),
        // named after the file where the message has a name
        let export = dest_dir.map(|dir| {
            let (original, second) = export_names(msgtype, event_id, ext);
            (PathBuf::from(dir), original, second)
        });
        let voice = matches!(msgtype, Some(MessageType::Audio(c)) if c.voice.is_some());
        let mut path = media_dir.join(format!("{stem}.{ext}"));
        self.same_login(generation).await?;
        let len = bytes.len();
        if let Some((dir, original, second)) = export {
            path = tokio::task::spawn_blocking(move || export_new_file(&dir, &[&original, &second], &bytes))
                .await
                .map_err(|e| anyhow!("export: {e}"))??;
        } else {
            // whole or not at all: a write cut short (the app closed, the
            // disk full) must not leave a file the lookup above would serve
            let tmp = media_cache::temp_path(&path);
            let written = tokio::fs::write(&tmp, &bytes).await;
            // and not into a folder a logout emptied meanwhile
            let written = match written {
                Ok(()) => self.same_login(generation).await,
                Err(e) => Err(e.into()),
            };
            if let Err(e) = written {
                tokio::fs::remove_file(&tmp).await.ok();
                return Err(e);
            }
            if let Err(e) = tokio::fs::rename(&tmp, &path).await {
                tokio::fs::remove_file(&tmp).await.ok();
                return Err(e.into());
            }
            media_cache::written(&media_dir, len as u64);
        }
        tracing::debug!(target: "rustrx::perf", cached = cached.is_some(), bytes = len,
                        ms = t.elapsed().as_millis() as u64, "get_media");
        self.emit(json!({"ev": "media", "room_id": room.room_id().as_str(), "event_id": event_id,
                         "index": index, "thumb": thumb, "exported": exported, "voice": voice,
                         "path": path.to_string_lossy()}));
        Ok(())
    }
}

impl Core {
    /// A custom emoji's picture, cached by its address in media/emotes (one
    /// file per address, kept: an mxc address never changes its content).
    /// A cached one is answered without the network.
    pub(crate) async fn fetch_emote(&'static self, mxc: &str) -> Result<()> {
        let dir = self.data_dir.join(MEDIA_DIR).join(EMOTE_DIR);
        // swept (with media/) before the first path of this run goes out
        media_cache::swept(&self.data_dir.join(MEDIA_DIR)).await;
        let safe = emote_stem(mxc);
        // the cached file has one of the extensions picture_extension gives:
        // looked up by name, without listing the folder per emoji
        let mut cached = None;
        for ext in PICTURE_EXTENSIONS {
            let p = dir.join(format!("{safe}.{ext}"));
            if tokio::fs::try_exists(&p).await.unwrap_or(false) {
                cached = Some(p);
                break;
            }
        }
        let path = match cached {
            Some(p) => {
                // the sweep goes by date (media_cache): what is shown stays
                let touched = p.clone();
                tokio::task::spawn_blocking(move || media_cache::touch(&touched));
                p
            }
            None => {
                // one refused (too large, no picture) is not fetched again in
                // this run; at most EMOTE_FETCHES_AT_ONCE at a time (FFI-2: one
                // message could start some 2000 requests at once)
                if emotes_refused().lock().is_ok_and(|r| r.contains(mxc)) {
                    return Ok(());
                }
                let _slot = emote_slots().acquire().await?;
                let generation = self.generation().await;
                let client = self.client().await?;
                let url = OwnedMxcUri::from(mxc);
                if url.validate().is_err() {
                    tracing::info!("emote: not an mxc address");
                    return Ok(());
                }
                // small: it is drawn at the height of a line
                let request = MediaRequestParameters {
                    source: MediaSource::Plain(url),
                    format: MediaFormat::Thumbnail(MediaThumbnailSettings::new(EMOTE_PX.into(), EMOTE_PX.into())),
                };
                // a picture that cannot be had stays its name: logged, no error
                // (a room with one would otherwise complain at every opening)
                let bytes = match client.media().get_media_content(&request, true).await {
                    Ok(b) => b,
                    Err(e) => {
                        tracing::info!("emote: {e}");
                        return Ok(());
                    }
                };
                // too large to keep, or no picture Rustrx draws (UC2): it
                // stays its name
                let ext = match picture_extension(&bytes) {
                    Some(ext) if bytes.len() <= EMOTE_MAX_BYTES => ext,
                    found => {
                        tracing::info!(bytes = bytes.len(), picture = found.is_some(), "emote: not kept");
                        if let Ok(mut r) = emotes_refused().lock() {
                            r.insert(mxc.to_owned());
                        }
                        return Ok(());
                    }
                };
                self.same_login(generation).await?;
                tokio::fs::create_dir_all(&dir).await?;
                let path = dir.join(format!("{safe}.{ext}"));
                // whole or not at all, as get_media writes
                media_cache::write_whole(&path, &bytes, &media_cache::temp_path(&path)).await?;
                media_cache::written(&self.data_dir.join(MEDIA_DIR), bytes.len() as u64);
                // the file of 0.8.3 and before, named by the address with
                // every other character `_` (two addresses could share it),
                // goes once this one is here
                let old: String = mxc.trim_start_matches("mxc://").chars()
                    .map(|c| if c.is_ascii_alphanumeric() { c } else { '_' }).collect();
                for ext in MEDIA_EXTENSIONS {
                    tokio::fs::remove_file(dir.join(format!("{old}.{ext}"))).await.ok();
                }
                path
            }
        };
        self.emit(json!({"ev": "emote", "mxc": mxc, "path": path.to_string_lossy()}));
        Ok(())
    }
}

/// The custom emoji not kept in this run (too large, or no picture).
fn emotes_refused() -> &'static std::sync::Mutex<std::collections::HashSet<String>> {
    static REFUSED: std::sync::OnceLock<std::sync::Mutex<std::collections::HashSet<String>>> = std::sync::OnceLock::new();
    REFUSED.get_or_init(Default::default)
}

/// The custom emoji downloads that may run at once, for every account.
fn emote_slots() -> &'static tokio::sync::Semaphore {
    static SLOTS: std::sync::OnceLock<tokio::sync::Semaphore> = std::sync::OnceLock::new();
    SLOTS.get_or_init(|| tokio::sync::Semaphore::new(EMOTE_FETCHES_AT_ONCE))
}

/// A custom emoji's file name without extension, by its whole address
/// (cache_name): no two addresses share a file.
pub(crate) fn emote_stem(mxc: &str) -> String {
    crate::serialize::cache_name(&[mxc])
}

/// Writes `bytes` to a new file in `dir` (made if missing) under the first
/// of `names` that is free, and gives its path. The folder is opened once
/// without following a link and the file made relative to it, new only
/// (O_EXCL) and never through a link: another app with Downloads cannot
/// swap the folder for a link between a check and the write and so lead
/// the copy into Rustrx's own files (the name is the sender's choice).
pub(crate) fn export_new_file(dir: &std::path::Path, names: &[&str], bytes: &[u8]) -> Result<PathBuf> {
    export_new_file_mode(dir, names, bytes, 0o666)
}

/// export_new_file with the new file's permissions (before the umask):
/// 0o600 for what only its owner should read (an exported chat).
pub(crate) fn export_new_file_mode(dir: &std::path::Path, names: &[&str], bytes: &[u8], mode: u32) -> Result<PathBuf> {
    use std::io::Write;
    use std::os::fd::{AsRawFd, FromRawFd};
    use std::os::unix::fs::OpenOptionsExt;
    std::fs::create_dir_all(dir)?;
    let folder = std::fs::OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC)
        .open(dir)
        .map_err(|e| anyhow!("{}: not a folder ({e})", dir.display()))?;
    for name in names {
        let c_name = std::ffi::CString::new(*name).map_err(|_| anyhow!("a file name with a NUL"))?;
        let flags = libc::O_WRONLY | libc::O_CREAT | libc::O_EXCL | libc::O_NOFOLLOW | libc::O_CLOEXEC;
        let fd = unsafe { libc::openat(folder.as_raw_fd(), c_name.as_ptr(), flags, mode as libc::c_uint) };
        if fd < 0 {
            let err = std::io::Error::last_os_error();
            if err.kind() == std::io::ErrorKind::AlreadyExists {
                continue;
            }
            return Err(err.into());
        }
        let mut f = unsafe { std::fs::File::from_raw_fd(fd) };
        f.write_all(bytes)?;
        return Ok(dir.join(name));
    }
    Err(std::io::Error::from(std::io::ErrorKind::AlreadyExists).into())
}

/// export_new_file for a saved copy (place_saved): under the first of
/// `names` that is free or already holds these very bytes, a file saved
/// before (a second tap, or Save after the tap), which is then kept and
/// named instead of a new copy. The same guards as export_new_file: the
/// folder opened once without following a link, a new file made new only
/// and never through a link; a name looked at is opened without following
/// a link and without waiting (a FIFO) and counts only as a regular file
/// of the same size and bytes. One placing at a time, so a tap and a Save
/// at once do not see each other's half-written file as another one.
pub(crate) fn place_same_or_new_file(dir: &std::path::Path, names: &[String], bytes: &[u8]) -> Result<PathBuf> {
    use std::io::Write;
    use std::os::fd::{AsRawFd, FromRawFd};
    use std::os::unix::fs::OpenOptionsExt;
    static PLACING: std::sync::Mutex<()> = std::sync::Mutex::new(());
    let _one = PLACING.lock().unwrap_or_else(|e| e.into_inner());
    std::fs::create_dir_all(dir)?;
    let folder = std::fs::OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC)
        .open(dir)
        .map_err(|e| anyhow!("{}: not a folder ({e})", dir.display()))?;
    for name in names {
        let c_name = std::ffi::CString::new(name.as_str()).map_err(|_| anyhow!("a file name with a NUL"))?;
        let flags = libc::O_WRONLY | libc::O_CREAT | libc::O_EXCL | libc::O_NOFOLLOW | libc::O_CLOEXEC;
        let fd = unsafe { libc::openat(folder.as_raw_fd(), c_name.as_ptr(), flags, 0o666 as libc::c_uint) };
        if fd < 0 {
            let err = std::io::Error::last_os_error();
            if err.kind() != std::io::ErrorKind::AlreadyExists {
                return Err(err.into());
            }
            if holds_these_bytes(&folder, &c_name, bytes) {
                return Ok(dir.join(name));
            }
            continue;
        }
        let mut f = unsafe { std::fs::File::from_raw_fd(fd) };
        if let Err(e) = f.write_all(bytes) {
            // no half file left under the name
            unsafe { libc::unlinkat(folder.as_raw_fd(), c_name.as_ptr(), 0) };
            return Err(e.into());
        }
        return Ok(dir.join(name));
    }
    bail!("{}: no free name left for the file", dir.display())
}

/// Whether `name` in `folder` is a regular file with exactly `bytes`;
/// opened without following a link and without waiting, never written.
fn holds_these_bytes(folder: &std::fs::File, name: &std::ffi::CStr, bytes: &[u8]) -> bool {
    use std::io::Read;
    use std::os::fd::{AsRawFd, FromRawFd};
    let flags = libc::O_RDONLY | libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_CLOEXEC;
    let fd = unsafe { libc::openat(folder.as_raw_fd(), name.as_ptr(), flags) };
    if fd < 0 {
        return false;
    }
    let mut f = unsafe { std::fs::File::from_raw_fd(fd) };
    match f.metadata() {
        Ok(m) if m.file_type().is_file() && m.len() == bytes.len() as u64 => {}
        _ => return false,
    }
    let mut buf = vec![0u8; 64 * 1024];
    let mut at = 0usize;
    loop {
        let n = match f.read(&mut buf) {
            Ok(n) => n,
            Err(_) => return false,
        };
        if n == 0 {
            return at == bytes.len();
        }
        if at + n > bytes.len() || buf[..n] != bytes[at..at + n] {
            return false;
        }
        at += n;
    }
}

/// Every extension sniff_extension gives.
const MEDIA_EXTENSIONS: [&str; 7] = ["png", "jpg", "gif", "webp", "mp4", "webm", "ogg"];
/// The ones picture_extension gives.
const PICTURE_EXTENSIONS: [&str; 4] = ["png", "jpg", "gif", "webp"];

/// The kinds of change "Hide joins, leaves and changes" can hide, each on
/// its own (0.9.2, the author's 12-07 choice), as bits of a mask; the
/// names are the UI's (`open_room`'s `hide`).
pub(crate) const HIDE_JOINS: u8 = 1;
pub(crate) const HIDE_INVITES: u8 = 2;
pub(crate) const HIDE_KNOCKS: u8 = 4;
pub(crate) const HIDE_PROFILES: u8 = 8;
pub(crate) const HIDE_ROOM: u8 = 16;
pub(crate) const HIDE_ALL: u8 = HIDE_JOINS | HIDE_INVITES | HIDE_KNOCKS | HIDE_PROFILES | HIDE_ROOM;

/// `hide_changes` true hides every kind; `hide` names kinds ("joins",
/// "invites", "knocks", "profiles", "room"); a name not known is left out.
pub(crate) fn hidden_mask(hide_changes: bool, hide: &[String]) -> u8 {
    if hide_changes {
        return HIDE_ALL;
    }
    hide.iter().fold(0, |mask, kind| {
        mask | match kind.as_str() {
            "joins" => HIDE_JOINS,
            "invites" => HIDE_INVITES,
            "knocks" => HIDE_KNOCKS,
            "profiles" => HIDE_PROFILES,
            "room" => HIDE_ROOM,
            _ => 0,
        }
    })
}

/// Which kind of hideable change the event is (one bit), 0 for none.
/// "Hide joins, leaves and changes" (Settings > App > Chat view) hides
/// the membership rows (joins, leaves, invitations, requests to join, a
/// member's new name or picture) and the room's name, picture and topic.
/// Kicks, bans and unbans stay, so does a membership whose change is
/// unknown (a redacted one, an error): who was put out is a moderator's
/// act, and Element Web's switch of this kind leaves them shown too.
/// Everything else always stays.
pub(crate) fn hidden_kind(ev: &matrix_sdk::ruma::events::AnySyncTimelineEvent) -> u8 {
    use matrix_sdk::ruma::events::room::member::MembershipChange as M;
    use matrix_sdk::ruma::events::{AnySyncStateEvent as S, AnySyncTimelineEvent, SyncStateEvent};
    match ev {
        AnySyncTimelineEvent::State(S::RoomMember(SyncStateEvent::Original(m))) => match m.membership_change() {
            M::Joined | M::Left => HIDE_JOINS,
            M::Invited | M::InvitationAccepted | M::InvitationRejected | M::InvitationRevoked => HIDE_INVITES,
            M::Knocked | M::KnockAccepted | M::KnockRetracted | M::KnockDenied => HIDE_KNOCKS,
            M::None | M::ProfileChanged { .. } => HIDE_PROFILES,
            _ => 0,
        },
        AnySyncTimelineEvent::State(S::RoomName(_) | S::RoomAvatar(_) | S::RoomTopic(_)) => HIDE_ROOM,
        _ => 0,
    }
}

/// A state event of the open room after which `room_settings` is sent
/// again: the power levels, which hold what one may there.
fn changes_room_settings(kind: Option<&str>) -> bool {
    kind == Some("m.room.power_levels")
}

/// The first page of a room opened: enough to reach the unread line
/// (`unread` messages back, state rows and dates among them), within reason.
fn first_page(unread: u64) -> u16 {
    let wanted = unread.saturating_mul(3) / 2 + 20;
    wanted.clamp(PAGINATE_DEFAULT as u64, FIRST_PAGE_MAX) as u16
}

/// How long "first_page" waits for the page's rows to go out (they came
/// 136 to 220 ms after the pagination on the C2); an empty room waits it.
const FIRST_ROWS_WAIT: std::time::Duration = std::time::Duration::from_secs(1);

/// The largest first page (`first_page`).
const FIRST_PAGE_MAX: u64 = 200;

/// The file type from its first bytes, for the types the UI shows or plays.
fn sniff_extension(bytes: &[u8]) -> Option<&'static str> {
    let b = bytes;
    if b.starts_with(&[0xFF, 0xD8, 0xFF]) {
        Some("jpg")
    } else if b.starts_with(&[0x89, b'P', b'N', b'G']) {
        Some("png")
    } else if b.starts_with(b"GIF8") {
        Some("gif")
    } else if b.len() >= 12 && &b[0..4] == b"RIFF" && &b[8..12] == b"WEBP" {
        Some("webp")
    } else if b.len() >= 12 && &b[4..8] == b"ftyp" {
        Some("mp4")
    } else if b.starts_with(&[0x1A, 0x45, 0xDF, 0xA3]) {
        Some("webm")
    } else if b.starts_with(b"OggS") {
        Some("ogg")
    } else {
        None
    }
}

/// Whether a message's file or thumbnail is an encrypted one, whose
/// reference holds its key.
fn carries_key(msgtype: &MessageType) -> bool {
    let enc = |s: &MediaSource| matches!(s, MediaSource::Encrypted(_));
    let thumb = |s: Option<&MediaSource>| s.is_some_and(enc);
    match msgtype {
        MessageType::Image(c) => enc(&c.source) || thumb(c.info.as_ref().and_then(|i| i.thumbnail_source.as_ref())),
        MessageType::Video(c) => enc(&c.source) || thumb(c.info.as_ref().and_then(|i| i.thumbnail_source.as_ref())),
        MessageType::File(c) => enc(&c.source) || thumb(c.info.as_ref().and_then(|i| i.thumbnail_source.as_ref())),
        MessageType::Audio(c) => enc(&c.source),
        MessageType::Location(l) => thumb(l.info.as_ref().and_then(|i| i.thumbnail_source.as_ref())),
        MessageType::Gallery(g) => (0..g.itemtypes.len())
            .any(|i| crate::serialize::gallery_item(msgtype, i).is_some_and(|m| carries_key(&m))),
        _ => false,
    }
}

/// The same for a sticker.
fn sticker_carries_key(st: &StickerEventContent) -> bool {
    !matches!(st.source, StickerMediaSource::Plain(_))
        || st.info.thumbnail_source.as_ref().is_some_and(|s| matches!(s, MediaSource::Encrypted(_)))
}

/// The extension of a picture the chat may decode: JPEG, PNG, GIF or WebP
/// by its first bytes, else none (audit UC2).
pub(crate) fn picture_extension(bytes: &[u8]) -> Option<&'static str> {
    sniff_extension(bytes).filter(|e| matches!(*e, "jpg" | "png" | "gif" | "webp"))
}

/// The file name a message gives its file (`filename`, else the body when
/// that is no caption), not the caption a sender may put in the body.
fn file_name_of(msgtype: &MessageType) -> Option<&str> {
    match msgtype {
        MessageType::Image(c) => Some(c.filename()),
        MessageType::File(c) => Some(c.filename()),
        MessageType::Audio(c) => Some(c.filename()),
        MessageType::Video(c) => Some(c.filename()),
        _ => None,
    }
}

/// A message's file type as the sender gave it.
pub(crate) fn mime_of(msgtype: &MessageType) -> Option<&str> {
    match msgtype {
        MessageType::Image(c) => c.info.as_ref().and_then(|i| i.mimetype.as_deref()),
        MessageType::Video(c) => c.info.as_ref().and_then(|i| i.mimetype.as_deref()),
        MessageType::File(c) => c.info.as_ref().and_then(|i| i.mimetype.as_deref()),
        MessageType::Audio(c) => c.info.as_ref().and_then(|i| i.mimetype.as_deref()),
        _ => None,
    }
}

/// An exported file's extension: what its bytes are where they say it,
/// else the type the sender gave, else "bin".
pub(crate) fn export_extension(bytes: &[u8], mime: Option<&str>) -> &'static str {
    let by_type = mime.and_then(|m| mime_guess::get_mime_extensions_str(m).and_then(|e| e.first().copied()));
    sniff_extension(bytes).or(by_type).unwrap_or("bin")
}

/// An exported file's two names, the second for when the first is taken:
/// the message's file name, cleaned (export_name), else the event id's
/// letters and digits with `ext`; the second with the event id before it.
pub(crate) fn export_names(msgtype: Option<&MessageType>, event_id: &str, ext: &str) -> (String, String) {
    let safe: String = event_id.chars().filter(|c| c.is_ascii_alphanumeric()).collect();
    let original = msgtype
        .and_then(file_name_of)
        .and_then(export_name)
        .unwrap_or_else(|| format!("{safe}.{ext}"));
    let second = format!("{safe}-{original}");
    (original, second)
}

/// A sender's file name as a name in Downloads (audit UC5): no folder
/// parts or control characters, no bidi or zero-width characters (they
/// can turn "gpj.rpm" into what reads as "mpr.jpg"), and no trailing dots
/// or spaces (which hid ".rpm" from the type by name). None when nothing
/// is left, or it is too long.
pub(crate) fn export_name(name: &str) -> Option<String> {
    let invisible = |c: char| matches!(c, '\u{200B}'..='\u{200F}' | '\u{202A}'..='\u{202E}' | '\u{2066}'..='\u{2069}' | '\u{FEFF}');
    let cleaned: String = name
        .chars()
        .filter(|&c| !invisible(c))
        .map(|c| if c == '/' || c == '\\' || c.is_control() { '_' } else { c })
        .collect();
    let cleaned = cleaned.trim_end_matches(['.', ' ']).trim_start();
    if cleaned.is_empty() || cleaned.len() >= MAX_FILENAME_FROM_BODY || cleaned.chars().all(|c| c == '.') {
        return None;
    }
    Some(cleaned.to_owned())
}

/// A room picked while typing (#), as its link: the name written in the
/// body and the matrix.to address it links to.
#[derive(Debug, Clone, PartialEq)]
pub(crate) struct RoomPill {
    pub(crate) link: String,
    pub(crate) name: String,
}

impl Core {
    /// The rooms the UI picked, as links; a room this account is not in,
    /// or whose link cannot be made, stays plain text.
    async fn room_pills(&self, rooms: &[crate::protocol::RoomPillArg]) -> Vec<RoomPill> {
        let mut out = Vec::new();
        for r in rooms {
            let name = r.name.trim();
            if name.is_empty() {
                continue;
            }
            let Ok(room) = self.room(r.room_id.trim()).await else { continue };
            match Self::permalink(&room).await {
                Ok(link) => out.push(RoomPill { link, name: name.to_owned() }),
                Err(e) => tracing::warn!(room = %room.room_id(), "room pill: no link: {e}"),
            }
        }
        out
    }
}

/// A message as the composer's text makes it: markdown or not, an emote
/// (/me) or not, its custom emoji, pills and spoilers.
/// The chat effects' msgtypes as Element sends them (its src/effects/
/// index.ts); irregular names, kept exactly. The UI's table is
/// qml/effects.js.
pub(crate) const EFFECT_MSGTYPES: [&str; 6] = [
    "nic.custom.confetti",
    "nic.custom.fireworks",
    "io.element.effect.rainfall",
    "io.element.effect.snowfall",
    "io.element.effects.space_invaders",
    "io.element.effect.hearts",
];

/// Which events are rows: the SDK's, a chat effect's message, and without
/// the membership and room changes `hide_changes` hides, the technical
/// state no one reads (technical_state), and in a call room its call
/// notifications (`call_room`, call.rs call_room_notice).
pub(crate) fn row_filter(ev: &matrix_sdk::ruma::events::AnySyncTimelineEvent,
                         rules: &matrix_sdk::ruma::room_version_rules::RoomVersionRules, hidden: u8, call_room: bool) -> bool {
    (matrix_sdk_ui::timeline::default_event_filter(ev, rules) || effect_message(ev))
        && hidden & hidden_kind(ev) == 0
        && !technical_state(ev)
        && !super::call::call_room_notice(&ev.event_type().to_string(), call_room)
}

/// State that is never a row: a room's m.space.parent (every room made in
/// a space carries one, and it showed as "m.space.parent changed", 0.9.3).
/// The space's own m.space.child keeps its line ("The space's rooms changed").
pub(crate) fn technical_state(ev: &matrix_sdk::ruma::events::AnySyncTimelineEvent) -> bool {
    matches!(ev, matrix_sdk::ruma::events::AnySyncTimelineEvent::State(_)) && ev.event_type().to_string() == "m.space.parent"
}

/// A message of one of the chat effects' msgtypes, not an edit: a row of
/// its own, as a text (serialize.rs custom_msgtype names its msgtype).
pub(crate) fn effect_message(ev: &matrix_sdk::ruma::events::AnySyncTimelineEvent) -> bool {
    use matrix_sdk::ruma::events::room::message::Relation;
    use matrix_sdk::ruma::events::{AnySyncMessageLikeEvent, AnySyncTimelineEvent, SyncMessageLikeEvent};
    match ev {
        AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::RoomMessage(SyncMessageLikeEvent::Original(m))) => {
            EFFECT_MSGTYPES.contains(&m.content.msgtype.msgtype())
                && !matches!(m.content.relates_to, Some(Relation::Replacement(_)))
        }
        _ => false,
    }
}

/// The message into the timeline, as a reply to `reply_to` when given.
async fn send_or_reply(tl: &Timeline, content: RoomMessageEventContent, reply_to: Option<&str>) -> Result<()> {
    match reply_to {
        Some(reply) => {
            let without: RoomMessageEventContentWithoutRelation = content.into();
            tl.send_reply(without, EventId::parse(reply)?).await?;
        }
        None => {
            tl.send(content.into()).await?;
        }
    }
    Ok(())
}

/// A chat effect's message: `{msgtype, body}`, no formatted body, no
/// mentions (Element's runFn). Only the six; anything else is refused, so
/// the UI cannot send an arbitrary msgtype through it.
fn effect_content(msgtype: &str, body: &str) -> Result<RoomMessageEventContent> {
    if !EFFECT_MSGTYPES.contains(&msgtype) {
        bail!("not a chat effect: {msgtype}");
    }
    let msgtype = MessageType::new(msgtype, body.to_owned(), serde_json::Map::new())?;
    Ok(RoomMessageEventContent::new(msgtype))
}

/// What a typed message goes out as: m.text, m.emote (/me) or m.notice
/// (/notice; an /me wins over it).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum TextKind {
    Text,
    Emote,
    Notice,
}

impl TextKind {
    pub(crate) fn of(emote: bool, notice: bool) -> Self {
        if emote {
            TextKind::Emote
        } else if notice {
            TextKind::Notice
        } else {
            TextKind::Text
        }
    }
}

/// A text message made a notice, everything else kept: its formatted body
/// (markdown, pills, custom emoji, spoilers), mentions and relation.
fn into_notice(mut content: RoomMessageEventContent) -> RoomMessageEventContent {
    if let MessageType::Text(t) = content.msgtype {
        let mut n = matrix_sdk::ruma::events::room::message::NoticeMessageEventContent::plain(t.body);
        n.formatted = t.formatted;
        content.msgtype = MessageType::Notice(n);
    }
    content
}

fn message_content(body: &str, markdown: bool, emote: bool, emotes: Option<&HashMap<String, String>>,
                   mentions: &[crate::protocol::MentionArg], rooms: &[RoomPill]) -> RoomMessageEventContent {
    let mut content = match (emote, markdown) {
        (true, true) => RoomMessageEventContent::emote_markdown(body),
        (true, false) => RoomMessageEventContent::emote_plain(body),
        (false, true) => RoomMessageEventContent::text_markdown(body),
        (false, false) => RoomMessageEventContent::text_plain(body),
    };
    if let Some(emotes) = emotes {
        packs::with_emotes(&mut content, emotes);
    }
    with_mentions(&mut content, body, mentions);
    with_room_pills(&mut content, body, rooms);
    if markdown {
        with_spoilers(&mut content, body);
    }
    content
}

/// What an edit keeps of the message as it is: its HTML (pills, custom
/// emoji), whether it is a caption (a file's edit keeps the file) and
/// whether it is an /me.
struct EditTarget {
    old_html: Option<String>,
    media: bool,
    emote: bool,
    notice: bool,
}

impl EditTarget {
    fn of(msgtype: Option<&MessageType>) -> Self {
        let html = |f: Option<&matrix_sdk::ruma::events::room::message::FormattedBody>| f.map(|f| f.body.clone());
        let notice = matches!(msgtype, Some(MessageType::Notice(_)));
        let (old_html, media, emote) = match msgtype {
            Some(MessageType::Text(t)) => (html(t.formatted.as_ref()), false, false),
            Some(MessageType::Notice(t)) => (html(t.formatted.as_ref()), false, false),
            Some(MessageType::Emote(t)) => (html(t.formatted.as_ref()), false, true),
            Some(MessageType::Image(c)) => (html(c.formatted_caption()), true, false),
            Some(MessageType::Video(c)) => (html(c.formatted_caption()), true, false),
            Some(MessageType::File(c)) => (html(c.formatted_caption()), true, false),
            Some(MessageType::Audio(c)) => (html(c.formatted_caption()), true, false),
            _ => (None, false, false),
        };
        EditTarget { old_html, media, emote, notice }
    }
}

/// An edit's new content: as a new message, with the custom emoji and
/// people given, plus those of the message as it was (`old_html`) whose
/// shortcode or name the new text still has. The edit field picks no
/// people, so without this every pill of the message was lost.
/// A caption's edit from the content an edit of a text would have (its
/// markdown, pills and custom emoji, its mentions): the SDK puts it into
/// the message as sent, so the file stays.
fn caption_edit(content: RoomMessageEventContent) -> EditedContent {
    let (caption, formatted_caption) = match content.msgtype {
        MessageType::Text(t) => (t.body, t.formatted),
        other => (other.body().to_owned(), None),
    };
    EditedContent::MediaCaption { caption: Some(caption), formatted_caption, mentions: content.mentions }
}

/// The content a picture or video marked as a spoiler carries (MSC4193,
/// under the name Cinny sends; crate::serialize::raw_spoiler reads it and
/// the stable `m.spoiler`); nothing for other files or without the mark.
pub(crate) fn spoiler_content(mime: &mime::Mime, spoiler: bool) -> Option<serde_json::Map<String, Value>> {
    if !spoiler || !(mime.type_() == mime::IMAGE || mime.type_() == mime::VIDEO) {
        return None;
    }
    let mut m = serde_json::Map::new();
    m.insert(crate::serialize::SPOILER_KEY.to_owned(), Value::Bool(true));
    Some(m)
}

/// An edit as the SDK takes it: a text's new text; a picture's, video's
/// or file's caption (an empty one is none: the SDK puts the file's name
/// back as the body, and the file shows by its name again).
fn edit_of(target: &EditTarget, body: &str, emotes: Option<&HashMap<String, String>>,
           mentions: &[crate::protocol::MentionArg], rooms: &[RoomPill]) -> EditedContent {
    if target.media && body.trim().is_empty() {
        return EditedContent::MediaCaption { caption: None, formatted_caption: None, mentions: None };
    }
    let content = edit_content(body, target.old_html.as_deref(), target.emote, emotes, mentions, rooms);
    // a notice stays a notice (it became m.text)
    let content = if target.notice { into_notice(content) } else { content };
    if target.media { caption_edit(content) } else { EditedContent::RoomMessage(content.into()) }
}

/// What one version of a message reads: a text's body; a picture's,
/// video's or file's caption, or its file name where it has none.
fn version_text(content: &Value) -> String {
    let body = content["body"].as_str().unwrap_or("");
    match content["msgtype"].as_str() {
        Some("m.image" | "m.video" | "m.file" | "m.audio") => match content["filename"].as_str() {
            Some(name) if name != body => body.to_owned(),
            Some(name) => name.to_owned(),
            None => body.to_owned(),
        },
        _ => body.to_owned(),
    }
}

/// A message's versions for its edit history, newest first: the edits
/// (`edits`, events relating to it, as the server and the SDK gave them)
/// and `original` last, each `{ts, body}`, or `{ts, utd: true}` for an
/// edit that could not be decrypted. Only what the timeline itself counts
/// as an edit: a replacement of this event by its own sender, with new
/// content, not removed, each once; its text is the new content's, never
/// the "* ..." fallback body.
fn edit_versions(original: &Value, edits: &[Value]) -> Vec<Value> {
    let target = original["event_id"].as_str().unwrap_or("");
    let sender = original["sender"].as_str().unwrap_or("");
    let mut seen = std::collections::HashSet::new();
    let mut out: Vec<(u64, Value)> = Vec::new();
    for e in edits {
        let relates = &e["content"]["m.relates_to"];
        if e["sender"].as_str() != Some(sender) || sender.is_empty()
            || relates["rel_type"].as_str() != Some("m.replace") || relates["event_id"].as_str() != Some(target)
            || !e["unsigned"]["redacted_because"].is_null()
        {
            continue;
        }
        let Some(id) = e["event_id"].as_str() else { continue };
        let ts = e["origin_server_ts"].as_u64().unwrap_or(0);
        let version = match e["type"].as_str() {
            Some("m.room.message") if e["content"]["m.new_content"].is_object() => {
                json!({"ts": ts, "body": version_text(&e["content"]["m.new_content"])})
            }
            Some("m.room.encrypted") => json!({"ts": ts, "utd": true}),
            _ => continue,
        };
        if seen.insert(id.to_owned()) {
            out.push((ts, version));
        }
    }
    out.sort_by(|a, b| b.0.cmp(&a.0));
    let mut versions: Vec<Value> = out.into_iter().map(|(_, v)| v).collect();
    versions.push(json!({"ts": original["origin_server_ts"].as_u64().unwrap_or(0), "body": version_text(&original["content"])}));
    versions
}


/// The addresses of a message's file and of its thumbnail (encrypted or
/// not), from its content as JSON.
fn media_refs(content: &Value) -> (Option<&str>, Option<&str>) {
    let main = content["url"].as_str().or_else(|| content["file"]["url"].as_str());
    let info = &content["info"];
    let thumb = info["thumbnail_url"].as_str().or_else(|| info["thumbnail_file"]["url"].as_str());
    (main, thumb)
}

/// An edited message whose file and thumbnail are still those it was sent
/// with (a caption edit): its copy in the cache is still the right one.
fn same_media_after_edit(original: Option<&Value>, latest_edit: Option<&Value>) -> bool {
    match (original, latest_edit) {
        (Some(o), Some(e)) => {
            let before = media_refs(&o["content"]);
            before.0.is_some() && before == media_refs(&e["content"]["m.new_content"])
        }
        _ => false,
    }
}

fn edit_content(body: &str, old_html: Option<&str>, emote: bool, emotes: Option<&HashMap<String, String>>,
                mentions: &[crate::protocol::MentionArg], rooms: &[RoomPill]) -> RoomMessageEventContent {
    let mut all_emotes: HashMap<String, String> = old_html.map(emotes_in_html).unwrap_or_default();
    if let Some(given) = emotes {
        all_emotes.extend(given.iter().map(|(k, v)| (k.clone(), v.clone())));
    }
    let mut all_mentions = mentions.to_vec();
    for pill in old_html.map(pills_in_html).unwrap_or_default() {
        if body.contains(&pill.name) && !all_mentions.iter().any(|m| m.user_id == pill.user_id) {
            all_mentions.push(pill);
        }
    }
    let mut all_rooms = rooms.to_vec();
    for pill in old_html.map(room_pills_in_html).unwrap_or_default() {
        if body.contains(&pill.name) && !all_rooms.iter().any(|r| r.name == pill.name) {
            all_rooms.push(pill);
        }
    }
    message_content(body, true, emote, Some(&all_emotes), &all_mentions, &all_rooms)
}

/// An attribute's value in one HTML tag (double or single quotes).
fn html_attr<'a>(tag: &'a str, name: &str) -> Option<&'a str> {
    for quote in ['"', '\''] {
        let key = format!("{name}={quote}");
        if let Some(start) = tag.find(&key).map(|i| i + key.len()) {
            return tag[start..].find(quote).map(|end| &tag[start..start + end]);
        }
    }
    None
}

/// Text from HTML: the entities escape_html writes, and the apostrophe.
fn unescape_html(text: &str) -> String {
    text.replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&#39;", "'").replace("&amp;", "&")
}

/// The custom emoji in a message's HTML, shortcode to mxc address
/// (`<img data-mx-emoticon src="mxc://..." alt=":code:">`).
fn emotes_in_html(html: &str) -> HashMap<String, String> {
    let mut out = HashMap::new();
    for part in html.split("<img").skip(1) {
        let tag = &part[..part.find('>').unwrap_or(part.len())];
        if !tag.contains("data-mx-emoticon") {
            continue;
        }
        let (Some(src), Some(alt)) = (html_attr(tag, "src"), html_attr(tag, "alt")) else { continue };
        let code = unescape_html(alt.trim().trim_matches(':'));
        if src.starts_with("mxc://") && !code.is_empty() {
            out.insert(code, src.to_owned());
        }
    }
    out
}

/// The people a message's HTML links as pills (`<a
/// href="https://matrix.to/#/@user:server">name</a>`), with their names.
fn pills_in_html(html: &str) -> Vec<crate::protocol::MentionArg> {
    let mut out = Vec::new();
    for part in html.split("<a ").skip(1) {
        let Some(close) = part.find('>') else { continue };
        let Some(href) = html_attr(&part[..close], "href") else { continue };
        let Some(target) = href.strip_prefix("https://matrix.to/#/") else { continue };
        let target = target.split('?').next().unwrap_or("").replace("%40", "@").replace("%3A", ":").replace("%3a", ":");
        let Ok(user) = UserId::parse(target.as_str()) else { continue };
        let Some(end) = part[close + 1..].find("</a>") else { continue };
        let name = unescape_html(&part[close + 1..close + 1 + end]);
        if !name.trim().is_empty() && !name.contains('<') {
            out.push(crate::protocol::MentionArg { user_id: user.to_string(), name });
        }
    }
    out
}

/// The rooms a message's HTML links (`<a href="https://matrix.to/#/#room:server">`
/// or `!id`, encoded or not), with their names; the links stay as they were.
fn room_pills_in_html(html: &str) -> Vec<RoomPill> {
    let mut out = Vec::new();
    for part in html.split("<a ").skip(1) {
        let Some(close) = part.find('>') else { continue };
        let Some(href) = html_attr(&part[..close], "href") else { continue };
        let Some(target) = href.strip_prefix("https://matrix.to/#/") else { continue };
        let target = target.split('?').next().unwrap_or("").replace("%23", "#").replace("%21", "!")
            .replace("%3A", ":").replace("%3a", ":");
        let room = if target.starts_with('#') {
            matrix_sdk::ruma::RoomAliasId::parse(target.as_str()).is_ok()
        } else {
            target.starts_with('!') && RoomId::parse(target.as_str()).is_ok()
        };
        if !room {
            continue;
        }
        let Some(end) = part[close + 1..].find("</a>") else { continue };
        let name = unescape_html(&part[close + 1..close + 1 + end]);
        if !name.trim().is_empty() && !name.contains('<') {
            out.push(RoomPill { link: unescape_html(href), name });
        }
    }
    out
}

/// `needle` replaced once in an HTML's text: not inside a tag, nor in a
/// link's text already (a room named "matrix" must not break the pill of
/// someone on matrix.org).
fn replace_once_in_text(html: &str, needle: &str, with: &str) -> Option<String> {
    let mut at = 0;
    let mut in_link = false;
    while at < html.len() {
        let rest = &html[at..];
        if rest.starts_with('<') {
            let end = rest.find('>').map(|e| at + e + 1).unwrap_or(html.len());
            let tag = html[at..end].to_ascii_lowercase();
            if tag.starts_with("<a ") || tag == "<a>" {
                in_link = true;
            } else if tag.starts_with("</a") {
                in_link = false;
            }
            at = end;
            continue;
        }
        let end = rest.find('<').map(|e| at + e).unwrap_or(html.len());
        if !in_link {
            if let Some(i) = html[at..end].find(needle) {
                let i = at + i;
                return Some(format!("{}{}{}", &html[..i], with, &html[i + needle.len()..]));
            }
        }
        at = end;
    }
    None
}

/// The rooms picked while typing: the first place each one's name is
/// written becomes a link to the room (a matrix.to link, as Element writes
/// room pills). Nobody is mentioned by it; the plain body keeps the names.
fn with_room_pills(content: &mut RoomMessageEventContent, body: &str, rooms: &[RoomPill]) {
    use matrix_sdk::ruma::events::room::message::FormattedBody;
    if rooms.is_empty() {
        return;
    }
    let escape = crate::serialize::escape_html;
    let link = |formatted: &mut Option<FormattedBody>| {
        let mut html = formatted.as_ref().map(|f| f.body.clone()).unwrap_or_else(|| escape(body).replace('\n', "<br>"));
        let mut linked = false;
        for r in rooms {
            let name = escape(r.name.trim());
            if name.is_empty() || !r.link.starts_with("https://matrix.to/#/") {
                continue;
            }
            let pill = format!("<a href=\"{}\">{}</a>", escape(&r.link), name);
            if let Some(changed) = replace_once_in_text(&html, &name, &pill) {
                html = changed;
                linked = true;
            }
        }
        if linked {
            *formatted = Some(FormattedBody::html(html));
        }
    };
    match &mut content.msgtype {
        MessageType::Text(t) => link(&mut t.formatted),
        MessageType::Emote(t) => link(&mut t.formatted),
        _ => {}
    }
}

/// The people picked while typing: the first place each one's name is
/// written becomes a pill (a matrix.to link, as Element writes them), and
/// the message says whom it mentions, "@room" the whole room (m.mentions:
/// their clients notify on it). The plain body keeps the names.
fn with_mentions(content: &mut RoomMessageEventContent, body: &str, mentions: &[crate::protocol::MentionArg]) {
    use matrix_sdk::ruma::events::room::message::FormattedBody;
    use matrix_sdk::ruma::events::Mentions;
    let room = body.contains("@room");
    if mentions.is_empty() && !room {
        return;
    }
    let escape = crate::serialize::escape_html;
    let mut ids = Vec::new();
    let link = |formatted: &mut Option<FormattedBody>, ids: &mut Vec<OwnedUserId>| {
        let mut html = formatted.take().map(|f| f.body).unwrap_or_else(|| escape(body).replace('\n', "<br>"));
        for m in mentions {
            let Ok(user) = UserId::parse(m.user_id.trim()) else { continue };
            let name = escape(m.name.trim());
            if !name.is_empty() && html.contains(&name) {
                let pill = format!("<a href=\"https://matrix.to/#/{}\">{}</a>", user, name);
                html = html.replacen(&name, &pill, 1);
            }
            ids.push(user);
        }
        *formatted = Some(FormattedBody::html(html));
    };
    match &mut content.msgtype {
        MessageType::Text(t) => link(&mut t.formatted, &mut ids),
        MessageType::Emote(t) => link(&mut t.formatted, &mut ids),
        _ => {}
    }
    let mut m = Mentions::with_user_ids(ids);
    m.room = room;
    content.mentions = Some(m);
}

/// Text between two "||" in one paragraph (line breaks allowed) becomes a spoiler in the HTML
/// (not inside code); the plain body keeps the "||" as it was typed.
fn with_spoilers(content: &mut RoomMessageEventContent, body: &str) {
    use matrix_sdk::ruma::events::room::message::FormattedBody;
    if !body.contains("||") {
        return;
    }
    let escape = crate::serialize::escape_html;
    let mark =|formatted: &mut Option<FormattedBody>| {
        let html = formatted.as_ref().map(|f| f.body.clone()).unwrap_or_else(|| escape(body).replace('\n', "<br>"));
        if let Some(out) = spoilers_in_html(&html) {
            *formatted = Some(FormattedBody::html(out));
        }
    };
    match &mut content.msgtype {
        MessageType::Text(t) => mark(&mut t.formatted),
        MessageType::Emote(t) => mark(&mut t.formatted),
        _ => {}
    }
}

/// The HTML with each pair of "||" in the text made a spoiler span, or
/// None when there is no pair. A pair must be in one paragraph (no block
/// tag between; line breaks are fine) and hold something; code is left alone.
fn spoilers_in_html(html: &str) -> Option<String> {
    const BLOCK: [&str; 12] = ["p", "li", "ul", "ol", "blockquote", "h1", "h2", "h3", "h4", "h5", "h6", "hr"];
    // the "||" outside code, each with the paragraph it is in
    let mut marks: Vec<(usize, usize)> = Vec::new();
    let (mut para, mut code, mut i) = (0usize, 0usize, 0usize);
    // bytes only: every index kept is an ASCII "<", ">" or "|", so the
    // slices below always fall on a character boundary (string slicing
    // at byte steps panicked on "ä" or an emoji)
    let b = html.as_bytes();
    while i < b.len() {
        if b[i] == b'<' {
            let end = b[i..].iter().position(|&c| c == b'>').map_or(b.len(), |e| i + e + 1);
            let closing = b.get(i + 1) == Some(&b'/');
            let start = if closing { i + 2 } else { i + 1 };
            let name: String = b[start.min(b.len())..]
                .iter()
                .take_while(|c| c.is_ascii_alphanumeric())
                .map(|&c| (c as char).to_ascii_lowercase())
                .collect();
            if name == "code" || name == "pre" {
                if closing { code = code.saturating_sub(1) } else { code += 1 }
            }
            if BLOCK.contains(&name.as_str()) || name == "pre" {
                para += 1;
            }
            i = end;
        } else if code == 0 && b[i..].starts_with(b"||") {
            marks.push((i, para));
            i += 2;
        } else {
            i += 1;
        }
    }
    let mut pairs = Vec::new();
    let mut k = 0;
    while k + 1 < marks.len() {
        let (a, pa) = marks[k];
        let (z, pz) = marks[k + 1];
        if pa == pz && z > a + 2 {
            pairs.push((a, z));
            k += 2;
        } else {
            k += 1;
        }
    }
    if pairs.is_empty() {
        return None;
    }
    let mut out = String::with_capacity(html.len() + pairs.len() * 32);
    let mut at = 0;
    for (a, z) in pairs {
        out.push_str(&html[at..a]);
        out.push_str("<span data-mx-spoiler>");
        out.push_str(&html[a + 2..z]);
        out.push_str("</span>");
        at = z + 2;
    }
    out.push_str(&html[at..]);
    Some(out)
}

/// Whether a receipt on an event sent at `target` would move ours (on an
/// event sent at `current`) back. Only when both are known: a receipt that
/// cannot be placed goes out, as it did before.
fn receipt_moves_back(current: Option<u64>, target: Option<u64>) -> bool {
    matches!((current, target), (Some(c), Some(t)) if t < c)
}

/// The receipts for "read up to this message": the read receipt, private
/// with "Send read receipts" off, and with `marker` the unread line too
fn read_receipts(event_id: OwnedEventId, private: bool, marker: bool) -> Receipts {
    let read = Some(event_id.clone());
    let receipts = if private {
        Receipts::new().private_read_receipt(read)
    } else {
        Receipts::new().public_read_receipt(read)
    };
    receipts.fully_read_marker(marker.then_some(event_id))
}

/// Why the server found no event for a time, from its answer: "none"
/// (nothing there, M_NOT_FOUND), "unsupported" (a server without
/// /timestamp_to_event: M_UNRECOGNIZED, a bare 404 or 405, or no version
/// of the request it knows); None: another failure, an error as any.
pub(crate) fn time_lookup_failure(status: Option<u16>, errcode: Option<&str>, unbuildable: bool) -> Option<&'static str> {
    if unbuildable {
        return Some("unsupported");
    }
    match (status, errcode) {
        (_, Some("M_NOT_FOUND")) => Some("none"),
        (_, Some("M_UNRECOGNIZED")) => Some("unsupported"),
        (Some(404 | 405), None) => Some("unsupported"),
        _ => None,
    }
}

/// The event is a reply in a thread (its relation says so; an encrypted
/// event carries it outside the ciphertext).
pub(crate) fn in_thread(event: &Value) -> bool {
    event.pointer("/content/m.relates_to/rel_type").and_then(Value::as_str) == Some("m.thread")
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::protocol::MentionArg;

    /// send_gallery and its items' send_file run side by side (the C2,
    /// 12-08: three pictures picked, the gallery sent with two). It waits
    /// until `count` have come, prepared or failed, and keeps their order
    /// whatever order they came in. Planted-bugs: complete on the first
    /// item; a failed item counted as missing (a wait for ever); the
    /// items in arrival order.
    #[test]
    fn a_gallery_waits_for_its_items_and_keeps_their_order() {
        let mut slots: std::collections::BTreeMap<usize, Option<&str>> = Default::default();
        assert!(!gallery_complete(None::<&std::collections::BTreeMap<usize, Option<&str>>>, Some(3)));
        slots.insert(2, Some("c"));
        slots.insert(0, Some("a"));
        assert!(!gallery_complete(Some(&slots), Some(3)));
        slots.insert(1, None);
        assert!(gallery_complete(Some(&slots), Some(3)));
        // without a count (an older UI): what is there
        assert!(gallery_complete(Some(&slots), None));
        assert_eq!(gallery_items(slots), vec!["a", "c"]);
    }

    /// A picture or file not taken is queued again as it was: the SDK's
    /// local copies (file and thumbnail), name, type and size, the caption
    /// with its formatting, and the reply and thread as extra content
    /// without the local sources; a gallery, a sent file (a remote mxc)
    /// or a text is none of it. Planted-bugs: the caption lost (the file
    /// name as body); the local thumbnail_url left in the extra content.
    #[test]
    fn a_file_not_taken_is_sent_again_as_it_was() {
        use matrix_sdk::attachment::AttachmentInfo;
        let local = "mxc://send-queue.localhost/";
        let picture = json!({
            "msgtype": "m.image", "body": "look *here*", "filename": "p.jpg", "url": format!("{local}f1"),
            "format": "org.matrix.custom.html", "formatted_body": "look <em>here</em>",
            "info": {"mimetype": "image/jpeg", "size": 1234, "w": 40, "h": 30,
                     "thumbnail_url": format!("{local}t1"), "thumbnail_info": {"mimetype": "image/jpeg", "w": 20, "h": 15, "size": 99}},
            "m.relates_to": {"rel_type": "m.thread", "event_id": "$root", "is_falling_back": true, "m.in_reply_to": {"event_id": "$root"}},
            "m.mentions": {},
        });
        let r = media_resend(&picture).expect("a picture");
        assert_eq!(r.file, format!("{local}f1"));
        assert_eq!(r.filename, "p.jpg");
        assert_eq!(r.mime, mime::IMAGE_JPEG);
        let caption = r.caption.expect("the caption");
        assert_eq!(caption.body, "look *here*");
        assert_eq!(caption.formatted.expect("formatted").body, "look <em>here</em>");
        let AttachmentInfo::Image(i) = r.info else { panic!("an image's info") };
        assert_eq!((i.width, i.height, i.size), (Some(40u32.into()), Some(30u32.into()), Some(1234u32.into())));
        let t = r.thumb.expect("the thumbnail");
        assert_eq!((t.uri.as_str(), t.width, t.height), (format!("{local}t1").as_str(), 20u32.into(), 15u32.into()));
        assert_eq!(r.extra["m.relates_to"]["event_id"], "$root");
        assert!(r.extra.get("url").is_none() && r.extra.get("body").is_none() && r.extra.get("filename").is_none());
        assert!(r.extra["info"].get("thumbnail_url").is_none() && r.extra["info"].get("thumbnail_info").is_none());
        // a file without a caption: its name as the body, no caption
        let file = json!({"msgtype": "m.file", "body": "tiny.txt", "url": format!("{local}f2"), "info": {"mimetype": "text/plain", "size": 35}});
        let r = media_resend(&file).expect("a file");
        assert!(r.caption.is_none());
        assert_eq!((r.filename.as_str(), r.mime.essence_str()), ("tiny.txt", "text/plain"));
        // a picture sent as a file stays a file
        let as_file = json!({"msgtype": "m.file", "body": "p.png", "url": format!("{local}f3"), "info": {"mimetype": "image/png"}});
        assert_eq!(media_resend(&as_file).expect("a file").mime, mime::APPLICATION_OCTET_STREAM);
        // a voice message keeps its marks (extra content)
        let voice = json!({"msgtype": "m.audio", "body": "v.ogg", "url": format!("{local}f4"), "info": {"mimetype": "audio/ogg", "duration": 2000},
                           "org.matrix.msc3245.voice": {}, "org.matrix.msc1767.audio": {"duration": 2000, "waveform": [1, 2]}});
        let r = media_resend(&voice).expect("a voice message");
        assert!(matches!(r.info, AttachmentInfo::Voice(_)));
        assert!(r.extra.contains_key("org.matrix.msc1767.audio"));
        // none of these
        assert!(media_resend(&json!({"msgtype": "m.file", "body": "x", "url": "mxc://example.org/sent"})).is_none());
        assert!(media_resend(&json!({"msgtype": "m.text", "body": "hi"})).is_none());
        assert!(media_resend(&json!({"msgtype": "dm.filament.gallery", "body": "g", "itemtypes": []})).is_none());
    }

    /// What the date jump tells the user when the server finds nothing.
    /// Planted-bug: call M_NOT_FOUND "unsupported" (a room with no
    /// messages after the date would blame the server), or take every 404
    /// for a missing endpoint (a 404 with M_NOT_FOUND is "none").
    #[test]
    fn a_time_lookup_failure_is_named() {
        assert_eq!(time_lookup_failure(Some(404), Some("M_NOT_FOUND"), false), Some("none"));
        assert_eq!(time_lookup_failure(Some(404), Some("M_UNRECOGNIZED"), false), Some("unsupported"));
        assert_eq!(time_lookup_failure(Some(400), Some("M_UNRECOGNIZED"), false), Some("unsupported"));
        assert_eq!(time_lookup_failure(Some(404), None, false), Some("unsupported"));
        assert_eq!(time_lookup_failure(Some(405), None, false), Some("unsupported"));
        assert_eq!(time_lookup_failure(None, None, true), Some("unsupported"));
        assert_eq!(time_lookup_failure(Some(403), Some("M_FORBIDDEN"), false), None);
        assert_eq!(time_lookup_failure(Some(500), None, false), None);
        assert_eq!(time_lookup_failure(None, None, false), None);
    }

    /// Planted-bug: look for the relation at the top level, or take any
    /// relation (a reply, an edit) for a thread.
    #[test]
    fn a_thread_reply_is_known_by_its_relation() {
        assert!(in_thread(&json!({"content": {"m.relates_to": {"rel_type": "m.thread", "event_id": "$r"}}})));
        assert!(!in_thread(&json!({"content": {"m.relates_to": {"m.in_reply_to": {"event_id": "$r"}}}})));
        assert!(!in_thread(&json!({"content": {"m.relates_to": {"rel_type": "m.replace", "event_id": "$r"}}})));
        assert!(!in_thread(&json!({"m.relates_to": {"rel_type": "m.thread"}})));
        assert!(!in_thread(&Value::Null));
    }

    /// A chat effect's message passes the timeline's filter (the SDK's
    /// drops custom msgtypes), an edit of one and other custom ones do not.
    /// Planted-bug: leave `|| effect_message(ev)` out of row_filter
    /// (others' /confetti with text never shows, one's own vanishes once sent).
    #[test]
    fn effect_messages_are_rows() {
        let ev = |content: serde_json::Value| -> matrix_sdk::ruma::events::AnySyncTimelineEvent {
            serde_json::from_value(json!({"type": "m.room.message", "event_id": "$e", "sender": "@a:b",
                                          "origin_server_ts": 1, "content": content})).unwrap()
        };
        let rules = matrix_sdk::ruma::room_version_rules::RoomVersionRules::V11;
        for t in EFFECT_MSGTYPES {
            let e = ev(json!({"msgtype": t, "body": "hi"}));
            assert!(!matrix_sdk_ui::timeline::default_event_filter(&e, &rules), "the SDK lets {t} through now");
            assert!(effect_message(&e), "{t}");
            assert!(row_filter(&e, &rules, 0, false) && row_filter(&e, &rules, HIDE_ALL, false), "{t}");
        }
        assert!(row_filter(&ev(json!({"msgtype": "m.text", "body": "hi"})), &rules, HIDE_ALL, false));
        assert!(!row_filter(&ev(json!({"msgtype": "org.example.custom", "body": "x"})), &rules, 0, false));
        assert!(!effect_message(&ev(json!({"msgtype": "org.example.custom", "body": "x"}))));
        assert!(!effect_message(&ev(json!({"msgtype": "m.text", "body": "🎉"}))));
        let edit = ev(json!({"msgtype": "nic.custom.confetti", "body": "* hi",
                             "m.new_content": {"msgtype": "nic.custom.confetti", "body": "hi"},
                             "m.relates_to": {"rel_type": "m.replace", "event_id": "$x"}}));
        assert!(!effect_message(&edit));
    }

    /// A chat effect goes out as Element sends it: its msgtype, the body
    /// plain, nothing else; an msgtype outside the six is refused.
    /// Planted-bugs: a typo in one msgtype ("io.element.effect.space_invaders"),
    /// the body sent as markdown (a formatted body added), m.text let through.
    #[test]
    fn effect_messages_as_element_sends_them() {
        for t in EFFECT_MSGTYPES {
            let c = effect_content(t, "happy *new* year").unwrap();
            let v = serde_json::to_value(&c).unwrap();
            assert_eq!(v, json!({"msgtype": t, "body": "happy *new* year"}), "{t}");
        }
        assert_eq!(EFFECT_MSGTYPES[4], "io.element.effects.space_invaders");
        assert_eq!(EFFECT_MSGTYPES[0], "nic.custom.confetti");
        for bad in ["m.text", "m.emote", "nic.custom.confetti2", "", "m.image"] {
            assert!(effect_content(bad, "x").is_err(), "{bad}");
        }
    }

    fn state_event(kind: &str, sender: &str, state_key: &str, content: serde_json::Value,
                   prev: Option<serde_json::Value>) -> matrix_sdk::ruma::events::AnySyncTimelineEvent {
        let mut ev = json!({
            "type": kind, "event_id": "$e", "sender": sender, "state_key": state_key,
            "origin_server_ts": 1, "content": content,
        });
        if let Some(p) = prev {
            ev["unsigned"] = json!({ "prev_content": p });
        }
        serde_json::from_value(ev).expect("a state event")
    }

    /// A room's m.space.parent is no row, whatever is hidden; a space's
    /// m.space.child and other state stay. In a call room its call
    /// notifications are no rows, a message is; elsewhere the notification
    /// is the "Call" row. Planted-bugs: leave technical_state out of
    /// row_filter; match "m.space." (the child goes too); pass call_room
    /// as true for every room.
    #[test]
    fn technical_state_and_call_room_notices_are_no_rows() {
        let rules = matrix_sdk::ruma::room_version_rules::RoomVersionRules::V11;
        let a = "@a:x";
        let parent = state_event("m.space.parent", a, "!s:x", json!({ "via": ["x"], "canonical": true }), None);
        assert!(technical_state(&parent));
        assert!(!row_filter(&parent, &rules, 0, false));
        let child = state_event("m.space.child", a, "!r:x", json!({ "via": ["x"] }), None);
        assert!(!technical_state(&child));
        assert!(row_filter(&child, &rules, 0, false));
        assert!(row_filter(&state_event("m.room.topic", a, "", json!({ "topic": "T" }), None), &rules, 0, false));
        let notice: matrix_sdk::ruma::events::AnySyncTimelineEvent = serde_json::from_value(json!({
            "type": "org.matrix.msc4075.rtc.notification", "event_id": "$n", "sender": a, "origin_server_ts": 1,
            "content": { "notification_type": "notification", "sender_ts": 1, "lifetime": 30000,
                         "m.relation": { "rel_type": "m.reference", "event_id": "$c" } },
        })).unwrap();
        assert!(!row_filter(&notice, &rules, 0, true));
        assert!(row_filter(&notice, &rules, 0, false), "elsewhere the notification is the Call row");
        let text: matrix_sdk::ruma::events::AnySyncTimelineEvent = serde_json::from_value(json!({
            "type": "m.room.message", "event_id": "$m", "sender": a, "origin_server_ts": 1,
            "content": { "msgtype": "m.text", "body": "hi" },
        })).unwrap();
        assert!(row_filter(&text, &rules, 0, true));
    }

    /// "Hide joins, leaves and changes": joins, leaves, invitations, knocks,
    /// profile changes and the room's name, picture and topic go; kicks,
    /// bans, unbans, a call's membership, encryption and power levels stay.
    /// Planted-bug: hide every m.room.member (a ban goes), or match the
    /// room changes by `ends_with` (call.member would go with them).
    #[test]
    fn hiding_changes_keeps_kicks_bans_and_the_rest() {
        let a = "@a:x";
        let b = "@b:x";
        let member = |m: &str| json!({ "membership": m });
        let hidden = |ev| hidden_kind(&ev) != 0;
        assert!(hidden(state_event("m.room.member", a, a, member("join"), None)));
        assert!(hidden(state_event("m.room.member", a, a, member("leave"), Some(member("join")))));
        assert!(hidden(state_event("m.room.member", a, b, member("invite"), None)));
        assert!(hidden(state_event("m.room.member", b, b, member("join"), Some(member("invite")))));
        assert!(hidden(state_event("m.room.member", b, b, member("knock"), None)));
        assert!(hidden(state_event("m.room.member", a, a,
            json!({ "membership": "join", "displayname": "New" }),
            Some(json!({ "membership": "join", "displayname": "Old" })))));
        assert!(hidden(state_event("m.room.name", a, "", json!({ "name": "R" }), None)));
        assert!(hidden(state_event("m.room.topic", a, "", json!({ "topic": "T" }), None)));
        assert!(hidden(state_event("m.room.avatar", a, "", json!({ "url": "mxc://x/y" }), None)));

        assert!(!hidden(state_event("m.room.member", a, b, member("leave"), Some(member("join")))), "a kick stays");
        assert!(!hidden(state_event("m.room.member", a, b, member("ban"), Some(member("join")))), "a ban stays");
        assert!(!hidden(state_event("m.room.member", a, b, member("leave"), Some(member("ban")))), "an unban stays");
        assert!(!hidden(state_event("m.room.encryption", a, "", json!({ "algorithm": "m.megolm.v1.aes-sha2" }), None)));
        assert!(!hidden(state_event("m.room.power_levels", a, "", json!({}), None)));
        assert!(!hidden(state_event("org.matrix.msc3401.call.member", a, "_@a:x_D", json!({}), None)));
        let text: matrix_sdk::ruma::events::AnySyncTimelineEvent = serde_json::from_value(json!({
            "type": "m.room.message", "event_id": "$m", "sender": a, "origin_server_ts": 1,
            "content": { "msgtype": "m.text", "body": "hi" },
        })).unwrap();
        assert_eq!(hidden_kind(&text), 0);
    }

    /// Each kind on its own (0.9.2): a join is "joins", an invitation and
    /// its answer "invites", a knock "knocks", a name or picture change
    /// "profiles", the room's name, picture and topic "room"; the mask
    /// from open_room's fields, hide_changes as all of them, unknown names
    /// left out. Planted-bugs: put M::None with the joins (an avatar-only
    /// member event then went with "joins"); let an unknown name set a bit.
    #[test]
    fn hidden_kinds_one_by_one() {
        let a = "@a:x";
        let b = "@b:x";
        let member = |m: &str| json!({ "membership": m });
        let kind = |ev| hidden_kind(&ev);
        assert_eq!(kind(state_event("m.room.member", a, a, member("join"), None)), HIDE_JOINS);
        assert_eq!(kind(state_event("m.room.member", a, a, member("leave"), Some(member("join")))), HIDE_JOINS);
        assert_eq!(kind(state_event("m.room.member", a, b, member("invite"), None)), HIDE_INVITES);
        assert_eq!(kind(state_event("m.room.member", b, b, member("join"), Some(member("invite")))), HIDE_INVITES);
        assert_eq!(kind(state_event("m.room.member", b, b, member("knock"), None)), HIDE_KNOCKS);
        assert_eq!(kind(state_event("m.room.member", a, a,
            json!({ "membership": "join", "avatar_url": "mxc://x/n" }),
            Some(json!({ "membership": "join", "avatar_url": "mxc://x/o" })))), HIDE_PROFILES);
        assert_eq!(kind(state_event("m.room.topic", a, "", json!({ "topic": "T" }), None)), HIDE_ROOM);
        assert_eq!(kind(state_event("m.room.member", a, b, member("ban"), Some(member("join")))), 0);
        assert_eq!(hidden_mask(true, &[]), HIDE_ALL);
        assert_eq!(hidden_mask(false, &[]), 0);
        assert_eq!(hidden_mask(false, &["joins".into(), "room".into(), "everything".into()]), HIDE_JOINS | HIDE_ROOM);
        let rules = matrix_sdk::ruma::room_version_rules::RoomVersionRules::V11;
        let join = state_event("m.room.member", a, a, member("join"), None);
        assert!(row_filter(&join, &rules, HIDE_ROOM, false));
        assert!(!row_filter(&join, &rules, HIDE_JOINS, false));
    }

    /// A power levels event in the open room sends room_settings again
    /// (the "/" list kept /ban after a role change until the room was
    /// opened anew), other state does not. Planted-bug: match on
    /// `contains("power")`, or on m.room.member.
    #[test]
    fn power_levels_send_room_settings_again() {
        assert!(changes_room_settings(Some("m.room.power_levels")));
        for kind in [Some("m.room.member"), Some("m.room.topic"), Some("m.room.power_levels_x"), Some("power_levels"), None] {
            assert!(!changes_room_settings(kind), "{kind:?}");
        }
    }

    /// Only JPEG, PNG, GIF and WebP by their bytes are drawn (audit UC2).
    /// Planted-bug: picture_extension passes sniff_extension on whole (an
    /// mp4 or ogg would be named a picture), or SVG gets through.
    #[test]
    fn only_four_picture_types_are_drawn() {
        assert_eq!(picture_extension(&[0xFF, 0xD8, 0xFF, 0xE0]), Some("jpg"));
        assert_eq!(picture_extension(b"\x89PNG\r\n\x1a\n"), Some("png"));
        assert_eq!(picture_extension(b"GIF89a"), Some("gif"));
        assert_eq!(picture_extension(b"RIFF\0\0\0\0WEBPVP8 "), Some("webp"));
        assert_eq!(picture_extension(b"<?xml version=\"1.0\"?><svg"), None);
        assert_eq!(picture_extension(b"<svg xmlns="), None);
        assert_eq!(picture_extension(b"BM\0\0\0\0"), None);
        assert_eq!(picture_extension(b"II*\0"), None);
        assert_eq!(picture_extension(b"\0\0\0\x18ftypmp42"), None);
        assert_eq!(picture_extension(b"OggS"), None);
        assert_eq!(picture_extension(b""), None);
    }

    fn edit_event(id: &str, sender: &str, ts: u64, new_body: &str) -> serde_json::Value {
        json!({"type": "m.room.message", "event_id": id, "sender": sender, "origin_server_ts": ts,
               "content": {"msgtype": "m.text", "body": format!("* {new_body}"),
                           "m.new_content": {"msgtype": "m.text", "body": new_body},
                           "m.relates_to": {"rel_type": "m.replace", "event_id": "$orig"}}})
    }

    /// The edit history: newest first, the original last, each edit's new
    /// content (not its "* " fallback), only its own sender's replacements
    /// of this event, each once, removed ones left out, an unreadable one
    /// marked. Planted-bugs: read the edit's top-level body (the page shows
    /// "* new"); drop the sender check (anyone's "edit" would be listed as
    /// the author's words); sort oldest first.
    #[test]
    fn edit_history_lists_the_authors_versions_newest_first() {
        let original = json!({"type": "m.room.message", "event_id": "$orig", "sender": "@me:s", "origin_server_ts": 100,
                              "content": {"msgtype": "m.text", "body": "first"}});
        let mut removed = edit_event("$r", "@me:s", 400, "gone");
        removed["unsigned"] = json!({"redacted_because": {"type": "m.room.redaction"}});
        let mut other_target = edit_event("$t", "@me:s", 500, "elsewhere");
        other_target["content"]["m.relates_to"]["event_id"] = json!("$another");
        let utd = json!({"type": "m.room.encrypted", "event_id": "$u", "sender": "@me:s", "origin_server_ts": 250,
                         "content": {"algorithm": "m.megolm.v1.aes-sha2", "m.relates_to": {"rel_type": "m.replace", "event_id": "$orig"}}});
        let edits = vec![
            edit_event("$a", "@me:s", 200, "second"),
            edit_event("$b", "@me:s", 300, "third"),
            edit_event("$b", "@me:s", 300, "third"),
            edit_event("$x", "@troll:s", 350, "not mine"),
            removed,
            other_target,
            utd,
        ];
        let v = edit_versions(&original, &edits);
        assert_eq!(v, vec![
            json!({"ts": 300, "body": "third"}),
            json!({"ts": 250, "utd": true}),
            json!({"ts": 200, "body": "second"}),
            json!({"ts": 100, "body": "first"}),
        ]);
        // no edits at all: the message as sent
        assert_eq!(edit_versions(&original, &[]), vec![json!({"ts": 100, "body": "first"})]);
    }

    /// A picture's version reads as its caption, or its file name without
    /// one. Planted-bug: give the body alone (a picture without caption
    /// would read as its file name only by luck of the sender's client).
    #[test]
    fn a_media_version_is_its_caption() {
        assert_eq!(version_text(&json!({"msgtype": "m.image", "body": "look", "filename": "cat.jpg"})), "look");
        assert_eq!(version_text(&json!({"msgtype": "m.image", "body": "cat.jpg", "filename": "cat.jpg"})), "cat.jpg");
        assert_eq!(version_text(&json!({"msgtype": "m.file", "body": "r.pdf"})), "r.pdf");
        assert_eq!(version_text(&json!({"msgtype": "m.text", "body": "hi", "filename": "x"})), "hi");
    }

    /// A caption's edit keeps its markdown, the pills and the mentions,
    /// and is a caption edit, never a text message in the picture's place.
    /// Planted-bugs: send EditedContent::RoomMessage for media (the SDK
    /// sends a text edit, other clients show the picture as text); drop
    /// the mentions (MediaCaption's None removes them).
    #[test]
    fn a_caption_edit_keeps_its_formatting_and_mentions() {
        let ann = vec![MentionArg { user_id: "@ann:s".into(), name: "Ann".into() }];
        match caption_edit(edit_content("hi **Ann**", None, false, None, &ann, &[])) {
            EditedContent::MediaCaption { caption, formatted_caption, mentions } => {
                assert_eq!(caption.as_deref(), Some("hi **Ann**"));
                let html = formatted_caption.expect("formatted").body;
                assert!(html.contains("<strong>") && html.contains("https://matrix.to/#/@ann:s"), "{html}");
                assert!(mentions.expect("mentions").user_ids.iter().any(|u| u.as_str() == "@ann:s"));
            }
            other => panic!("not a caption edit: {other:?}"),
        }
    }

    /// The spoiler mark goes on pictures and videos only, under the name
    /// the reading side knows. Planted-bugs: mark every file (a PDF
    /// "covered" no client covers); a key the reader does not read.
    #[test]
    fn spoiler_mark_on_pictures_and_videos_only() {
        let jpeg: mime::Mime = "image/jpeg".parse().unwrap();
        let mp4: mime::Mime = "video/mp4".parse().unwrap();
        let pdf: mime::Mime = "application/pdf".parse().unwrap();
        let c = spoiler_content(&jpeg, true).expect("a picture is marked");
        assert_eq!(c.get(crate::serialize::SPOILER_KEY), Some(&Value::Bool(true)));
        assert!(spoiler_content(&mp4, true).is_some());
        assert!(spoiler_content(&pdf, true).is_none());
        assert!(spoiler_content(&jpeg, false).is_none());
    }

    /// An empty caption removes the caption (MediaCaption with none, which
    /// the SDK turns back into the file's name); a text is never that.
    /// Planted-bugs: send an empty caption (Some("")): other clients show
    /// an empty line under the picture and lose its name; take the media
    /// check out (an emptied text becomes a caption edit the SDK refuses).
    #[test]
    fn an_empty_caption_removes_it() {
        let media = EditTarget { old_html: None, media: true, emote: false, notice: false };
        match edit_of(&media, "  ", None, &[], &[]) {
            EditedContent::MediaCaption { caption, formatted_caption, .. } => {
                assert_eq!(caption, None);
                assert!(formatted_caption.is_none());
            }
            other => panic!("not a caption edit: {other:?}"),
        }
        let text = EditTarget { old_html: None, media: false, emote: false, notice: false };
        assert!(matches!(edit_of(&text, "", None, &[], &[]), EditedContent::RoomMessage(_)));
        match edit_of(&media, "new", None, &[], &[]) {
            EditedContent::MediaCaption { caption, .. } => assert_eq!(caption.as_deref(), Some("new")),
            other => panic!("not a caption edit: {other:?}"),
        }
    }

    /// A caption edit keeps the file and its thumbnail, so the cached copy
    /// is used again; a new file is fetched. Planted-bug: compare the
    /// edit's top-level content (the fallback has no url: never cached).
    #[test]
    fn only_a_changed_file_is_fetched_again_after_an_edit() {
        let original = json!({"content": {"msgtype": "m.image", "body": "a", "url": "mxc://s/1",
                                           "info": {"thumbnail_url": "mxc://s/t"}}});
        let caption = json!({"content": {"body": "* b", "m.new_content": {"msgtype": "m.image", "body": "b", "url": "mxc://s/1",
                                                                          "info": {"thumbnail_url": "mxc://s/t"}}}});
        let new_file = json!({"content": {"m.new_content": {"msgtype": "m.image", "body": "b", "url": "mxc://s/2",
                                                            "info": {"thumbnail_url": "mxc://s/t"}}}});
        assert!(same_media_after_edit(Some(&original), Some(&caption)));
        assert!(!same_media_after_edit(Some(&original), Some(&new_file)));
        assert!(!same_media_after_edit(Some(&original), None));
        let encrypted = json!({"content": {"msgtype": "m.file", "body": "a", "file": {"url": "mxc://s/e"}}});
        let enc_edit = json!({"content": {"m.new_content": {"msgtype": "m.file", "body": "b", "file": {"url": "mxc://s/e"}}}});
        assert!(same_media_after_edit(Some(&encrypted), Some(&enc_edit)));
    }


    /// A private export (the session note) is readable by its owner only,
    /// and never replaces a file. Planted-bug: write it with
    /// export_new_file's 0o666.
    #[test]
    fn a_private_export_is_private() {
        use std::os::unix::fs::PermissionsExt;
        let dir = crate::testutil::test_path("private-export");
        let names = super::super::account::numbered_names("rustrx-session-2026-11-30.txt", 3);
        let names: Vec<&str> = names.iter().map(String::as_str).collect();
        let first = export_new_file_mode(&dir, &names, b"one", 0o600).unwrap();
        let second = export_new_file_mode(&dir, &names, b"two", 0o600).unwrap();
        assert_ne!(first, second);
        assert_eq!(std::fs::read(&first).unwrap(), b"one");
        assert_eq!(std::fs::metadata(&first).unwrap().permissions().mode() & 0o777, 0o600);
        std::fs::remove_dir_all(&dir).unwrap();
    }

    /// A sender's file name as saved (audit UC5).
    /// Planted-bug: keep the bidi/zero-width characters, or the trailing
    /// dots and spaces that hid ".rpm" from the type by name.
    #[test]
    fn export_names_are_cleaned() {
        assert_eq!(export_name("photo.jpg").as_deref(), Some("photo.jpg"));
        assert_eq!(export_name("setup.rpm ").as_deref(), Some("setup.rpm"));
        assert_eq!(export_name("setup.rpm. . ").as_deref(), Some("setup.rpm"));
        assert_eq!(export_name("setup.rpm\u{200B}").as_deref(), Some("setup.rpm"));
        assert_eq!(export_name("photo\u{202E}gpj.rpm").as_deref(), Some("photogpj.rpm"));
        assert_eq!(export_name("\u{FEFF}a\u{2066}b\u{200F}.pdf").as_deref(), Some("ab.pdf"));
        assert_eq!(export_name("../../x/y.txt").as_deref(), Some(".._.._x_y.txt"));
        assert_eq!(export_name("a\nb").as_deref(), Some("a_b"));
        assert_eq!(export_name("..."), None);
        assert_eq!(export_name("  "), None);
        assert_eq!(export_name("\u{200B}"), None);
        assert_eq!(export_name(&"x".repeat(MAX_FILENAME_FROM_BODY)), None);
    }

    /// The saved name is the file's, not the caption the body holds when
    /// they differ (audit UC5: "setup.rpm" captioned "photo" was saved as
    /// "photo" and opened). Planted-bug: name the export by m.body() again.
    #[test]
    fn export_is_named_after_the_file_not_the_caption() {
        let file = msgtype(json!({"msgtype": "m.file", "body": "photo", "filename": "setup.rpm", "url": "mxc://s/f"}));
        assert_eq!(file_name_of(&file), Some("setup.rpm"));
        let plain = msgtype(json!({"msgtype": "m.image", "body": "cat.jpg", "url": "mxc://s/i"}));
        assert_eq!(file_name_of(&plain), Some("cat.jpg"));
        assert_eq!(file_name_of(&msgtype(json!({"msgtype": "m.text", "body": "x.rpm"}))), None);
    }

    fn msgtype(v: serde_json::Value) -> MessageType {
        serde_json::from_value::<RoomMessageEventContent>(v).unwrap().msgtype
    }

    fn encrypted_file(url: &str) -> serde_json::Value {
        json!({"url": url, "v": "v2", "iv": "AAAAAAAAAAAAAAAAAAAAAA",
               "hashes": {"sha256": "47DEQpj8HBSa+/TImW+5JCeuQeRkm5NMpJWZG3hSuFU"},
               "key": {"kty": "oct", "key_ops": ["encrypt", "decrypt"], "alg": "A256CTR", "ext": true,
                       "k": "qcHVMSgYg-71CauWBezXI5qkaRb0LuIy-Wx5kIaHMIA"}})
    }

    /// Forwarded into an unencrypted room, a file whose reference holds a
    /// key (the file's or its thumbnail's) is uploaded anew instead of
    /// being sent as it is (content audit). Planted-bug: carries_key looks
    /// at the file only, not at the thumbnail (a picture's thumbnail key
    /// went out), or at nothing for a video.
    #[test]
    fn forwarded_files_with_a_key_are_sent_anew() {
        let enc = encrypted_file("mxc://s/enc");
        assert!(carries_key(&msgtype(json!({"msgtype": "m.file", "body": "a.pdf", "file": enc}))));
        assert!(carries_key(&msgtype(json!({"msgtype": "m.video", "body": "v.mp4", "file": enc}))));
        assert!(carries_key(&msgtype(json!({"msgtype": "m.audio", "body": "a.ogg", "file": enc}))));
        assert!(carries_key(&msgtype(json!({"msgtype": "m.image", "body": "p.jpg", "url": "mxc://s/plain",
                                            "info": {"thumbnail_file": enc}}))));
        assert!(!carries_key(&msgtype(json!({"msgtype": "m.image", "body": "p.jpg", "url": "mxc://s/plain",
                                             "info": {"thumbnail_url": "mxc://s/t"}}))));
        assert!(!carries_key(&msgtype(json!({"msgtype": "m.text", "body": "hi"}))));
        assert!(carries_key(&msgtype(json!({"msgtype": "m.location", "body": "here", "geo_uri": "geo:1,2",
                                            "info": {"thumbnail_file": enc}}))));
        assert!(!carries_key(&msgtype(json!({"msgtype": "m.location", "body": "here", "geo_uri": "geo:1,2"}))));
        let sticker: StickerEventContent = serde_json::from_value(json!({"body": "s", "info": {}, "url": "mxc://s/st"})).unwrap();
        assert!(!sticker_carries_key(&sticker));
        let sticker: StickerEventContent = serde_json::from_value(json!({"body": "s", "info": {"thumbnail_file": enc},
                                                                          "url": "mxc://s/st"})).unwrap();
        assert!(sticker_carries_key(&sticker));
    }

    /// Addresses that differ only in a `.` and a `-` (or `-` and `_`) get
    /// two emote files; the name never leaves the folder.
    /// Planted-bug: map every other character to `_` again, as up to 0.8.3.
    #[test]
    fn emote_names_are_one_per_address() {
        let a = emote_stem("mxc://chat.example.org/ID");
        assert_ne!(a, emote_stem("mxc://chat-example.org/ID"));
        assert_ne!(emote_stem("mxc://s.org/a-b"), emote_stem("mxc://s.org/a_b"));
        assert_eq!(a, emote_stem("mxc://chat.example.org/ID"));
        assert!(a.len() == 64 && a.chars().all(|c| c.is_ascii_hexdigit()), "{a}");
    }

    /// The export writes a new file in the folder, the second name when the
    /// first is taken, never over a file and never through a link: not as
    /// the folder (a link put in its place, as another app with Downloads
    /// could between a check and the write), not as the file name.
    /// (The race itself needs a swap between two calls; here the folder's
    /// open is the only check, so a link there at any time is refused.)
    /// Planted-bug: drop O_NOFOLLOW from the folder's open (session.json
    /// lands in the private folder). (O_EXCL alone already refuses a link
    /// at the file's name; O_NOFOLLOW there is a second guard.)
    #[test]
    fn export_never_follows_a_link() {
        let base = crate::testutil::test_path("export");
        let (downloads, private) = (base.join("Downloads"), base.join("private"));
        std::fs::create_dir_all(&downloads).unwrap();
        std::fs::create_dir_all(&private).unwrap();
        let dir = downloads.join("Rustrx");
        let first = export_new_file(&dir, &["a.txt", "e-a.txt"], b"one").unwrap();
        assert_eq!(first, dir.join("a.txt"));
        let second = export_new_file(&dir, &["a.txt", "e-a.txt"], b"two").unwrap();
        assert_eq!(second, dir.join("e-a.txt"));
        assert_eq!(std::fs::read(&first).unwrap(), b"one");
        assert!(export_new_file(&dir, &["a.txt", "e-a.txt"], b"three").is_err());
        // a dangling link at the name: taken, not followed
        std::os::unix::fs::symlink(private.join("dev-commands"), dir.join("b.txt")).unwrap();
        assert_eq!(export_new_file(&dir, &["b.txt", "e-b.txt"], b"x").unwrap(), dir.join("e-b.txt"));
        assert!(!private.join("dev-commands").exists());
        // the folder swapped for a link to the private one
        std::fs::remove_dir_all(&dir).unwrap();
        std::os::unix::fs::symlink(&private, &dir).unwrap();
        assert!(export_new_file(&dir, &["session.json"], b"x").is_err());
        assert!(!private.join("session.json").exists());
        std::fs::remove_dir_all(&base).ok();
    }

    fn mention(user_id: &str, name: &str) -> MentionArg {
        MentionArg { user_id: user_id.to_owned(), name: name.to_owned() }
    }

    fn html(c: &RoomMessageEventContent) -> String {
        match &c.msgtype {
            MessageType::Text(t) => t.formatted.as_ref().map(|f| f.body.clone()).unwrap_or_default(),
            MessageType::Emote(t) => t.formatted.as_ref().map(|f| f.body.clone()).unwrap_or_default(),
            _ => String::new(),
        }
    }

    /// The first place a picked name is written becomes a pill, the plain
    /// body keeps the name, the message mentions the person.
    /// Planted-bug: skip the replacement (`html.contains` never true).
    #[test]
    fn a_picked_name_becomes_a_pill() {
        let body = "hi Ann, and Ann again";
        let mut c = RoomMessageEventContent::text_markdown(body);
        with_mentions(&mut c, body, &[mention("@ann:example.org", "Ann")]);
        assert_eq!(html(&c), "hi <a href=\"https://matrix.to/#/@ann:example.org\">Ann</a>, and Ann again");
        assert_eq!(c.body(), body);
        let m = c.mentions.expect("mentions");
        assert!(m.user_ids.contains(&UserId::parse("@ann:example.org").unwrap()));
        assert!(!m.room);
    }

    /// "||" pairs become spoilers, in plain text and around markdown, one
    /// paragraph at a time, never in code; the body stays as typed.
    /// Planted-bug: pair across paragraphs (the second test's span opens
    /// in one <p> and closes in the next).
    #[test]
    fn spoilers() {
        let sp = |s: &str| spoilers_in_html(s);
        assert_eq!(sp("a ||b|| c").as_deref(), Some("a <span data-mx-spoiler>b</span> c"));
        assert_eq!(sp("<p>||a</p>\n<p>b||</p>"), None);
        assert_eq!(sp("||<strong>x</strong>|| and ||y||").as_deref(),
                   Some("<span data-mx-spoiler><strong>x</strong></span> and <span data-mx-spoiler>y</span>"));
        assert_eq!(sp("<code>||x||</code>"), None);
        assert_eq!(sp("a |||| b"), None);
        assert_eq!(sp("odd ||one|| ||"), Some("odd <span data-mx-spoiler>one</span> ||".to_string()));
        assert_eq!(sp("no pair || here"), None);
        // not ASCII, and broken tags: no panic, the right pairs
        // Planted-bug: slice the str at byte steps (panics on "ä").
        assert_eq!(sp("||x|| ä").as_deref(), Some("<span data-mx-spoiler>x</span> ä"));
        assert_eq!(sp("ä ||ü😀|| 😀").as_deref(), Some("ä <span data-mx-spoiler>ü😀</span> 😀"));
        assert_eq!(sp("<p>||a||</p><").as_deref(), Some("<p><span data-mx-spoiler>a</span></p><"));
        assert_eq!(sp("||a|| <ä"), Some("<span data-mx-spoiler>a</span> <ä".to_string()));
        assert_eq!(sp("<ä||a||"), None);
        assert_eq!(sp("||My first<br>Multiline<br />Spoiler||").as_deref(),
                   Some("<span data-mx-spoiler>My first<br>Multiline<br />Spoiler</span>"));

        let body = "look ||it was him||";
        let mut c = RoomMessageEventContent::text_markdown(body);
        with_spoilers(&mut c, body);
        assert_eq!(html(&c), "look <span data-mx-spoiler>it was him</span>");
        assert_eq!(c.body(), body);
        let body = "**loud** ||quiet||";
        let mut c = RoomMessageEventContent::text_markdown(body);
        with_spoilers(&mut c, body);
        assert!(html(&c).contains("<strong>loud</strong> <span data-mx-spoiler>quiet</span>"), "{}", html(&c));
        // as typed in the screenshot: three lines, one spoiler
        let body = "||My first\nMultilone\nSpoiler||";
        let mut c = RoomMessageEventContent::text_markdown(body);
        with_spoilers(&mut c, body);
        assert_eq!(html(&c), "<span data-mx-spoiler>My first<br>Multilone<br>Spoiler</span>");
    }

    /// Markdown keeps its formatting around the pill; new lines in a plain
    /// message become <br>. Planted-bug: build the HTML from the body
    /// always (the bold goes).
    #[test]
    fn formatting_stays() {
        let body = "**look** Bob";
        let mut c = RoomMessageEventContent::text_markdown(body);
        with_mentions(&mut c, body, &[mention("@bob:b.org", "Bob")]);
        assert!(html(&c).contains("<strong>look</strong>"), "{}", html(&c));
        assert!(html(&c).contains("<a href=\"https://matrix.to/#/@bob:b.org\">Bob</a>"));
        let body = "line one\nBob";
        let mut c = RoomMessageEventContent::text_plain(body);
        with_mentions(&mut c, body, &[mention("@bob:b.org", "Bob")]);
        assert_eq!(html(&c), "line one<br><a href=\"https://matrix.to/#/@bob:b.org\">Bob</a>");
    }

    /// A name with markup in it is escaped in the pill, an id that is no
    /// user id is left out, a name not in the text still mentions, "@room"
    /// mentions the room, and nothing picked and no @room changes nothing.
    /// Planted-bug: no escaping of the name.
    #[test]
    fn edges() {
        let body = "x <b>ad</b> y";
        let mut c = RoomMessageEventContent::text_plain(body);
        with_mentions(&mut c, body, &[mention("@a:b.org", "<b>ad</b>"), mention("not an id", "y")]);
        assert_eq!(html(&c), "x <a href=\"https://matrix.to/#/@a:b.org\">&lt;b&gt;ad&lt;/b&gt;</a> y");
        assert_eq!(c.mentions.as_ref().unwrap().user_ids.len(), 1);

        let body = "no name here";
        let mut c = RoomMessageEventContent::text_plain(body);
        with_mentions(&mut c, body, &[mention("@a:b.org", "Zed")]);
        assert_eq!(c.mentions.as_ref().unwrap().user_ids.len(), 1);

        let body = "@room look";
        let mut c = RoomMessageEventContent::text_plain(body);
        with_mentions(&mut c, body, &[]);
        assert!(c.mentions.as_ref().unwrap().room);

        let body = "plain";
        let mut c = RoomMessageEventContent::text_plain(body);
        with_mentions(&mut c, body, &[]);
        assert!(c.mentions.is_none());
        assert_eq!(html(&c), "");
    }

    /// An emote gets its pills too. Planted-bug: handle Text only.
    #[test]
    fn emotes_too() {
        let body = "waves at Ann";
        let mut c = RoomMessageEventContent::emote_plain(body);
        with_mentions(&mut c, body, &[mention("@ann:a.org", "Ann")]);
        assert!(html(&c).contains("matrix.to/#/@ann:a.org"));
    }

    /// One receipt, of the kind asked for; the unread line only with
    /// `marker`. Planted-bug: send the public receipt with receipts off.
    #[test]
    fn read_receipts_kinds() {
        let id = OwnedEventId::try_from("$a:x.org").unwrap();
        let r = read_receipts(id.clone(), true, false);
        assert_eq!(r.private_read_receipt.as_ref(), Some(&id));
        assert!(r.public_read_receipt.is_none() && r.fully_read.is_none());
        let r = read_receipts(id.clone(), false, true);
        assert_eq!(r.public_read_receipt.as_ref(), Some(&id));
        assert!(r.private_read_receipt.is_none());
        assert_eq!(r.fully_read.as_ref(), Some(&id));
    }

    /// An edit keeps the message's pills and custom emoji where the new
    /// text still has the name or shortcode, drops those it no longer has,
    /// and adds the ones the UI gives, as a new message would.
    /// Planted-bugs: skip the old pills in edit_content (`for pill in
    /// Vec::new()`): Ann is no longer linked or mentioned; skip the old
    /// emoji (`HashMap::new()` for all_emotes): :wave: stays text.
    #[test]
    fn an_edit_keeps_pills_and_custom_emoji() {
        let old = "hi <a href=\"https://matrix.to/#/@ann:a.org\">Ann</a> and \
                   <a href='https://matrix.to/#/%40bob%3Ab.org?via=b.org'>Bob &amp; co</a> \
                   <img data-mx-emoticon src=\"mxc://a.org/w\" alt=\":wave:\" title=\":wave:\" height=\"32\">";
        assert_eq!(emotes_in_html(old).get("wave").map(String::as_str), Some("mxc://a.org/w"));
        let pills = pills_in_html(old);
        assert_eq!(pills.iter().map(|p| (p.user_id.as_str(), p.name.as_str())).collect::<Vec<_>>(),
                   vec![("@ann:a.org", "Ann"), ("@bob:b.org", "Bob & co")]);

        let given: HashMap<String, String> = [("cat".to_owned(), "mxc://a.org/c".to_owned())].into();
        let c = edit_content("hi Ann :wave: :cat:", Some(old), false, Some(&given), &[], &[]);
        let h = html(&c);
        assert!(h.contains("<a href=\"https://matrix.to/#/@ann:a.org\">Ann</a>"), "{h}");
        assert!(h.contains("src=\"mxc://a.org/w\""), "{h}");
        assert!(h.contains("src=\"mxc://a.org/c\""), "{h}");
        assert!(!h.contains("@bob:b.org"), "{h}");
        let m = c.mentions.expect("mentions");
        assert!(m.user_ids.contains(&UserId::parse("@ann:a.org").unwrap()));
        assert!(!m.user_ids.contains(&UserId::parse("@bob:b.org").unwrap()), "Bob is no longer in the text");
        // a message without HTML of its own is edited as a new one
        let plain = edit_content("plain ||x||", None, false, None, &[], &[]);
        assert!(html(&plain).contains("data-mx-spoiler"));
        assert!(plain.mentions.is_none());
    }

    /// An /me stays an /me when edited: m.new_content (and the edit's
    /// fallback body) is m.emote with the new text, markdown and custom
    /// emoji as for a text; a text stays a text. Planted-bugs: pass `false`
    /// for emote in edit_content (the edit went out as m.text and the
    /// message showed as plain text); match MessageType::Emote as a text
    /// in EditTarget::of; drop the Emote arm in packs::with_emotes (an
    /// /me's custom emoji stayed shortcodes).
    #[test]
    fn an_edited_emote_stays_an_emote() {
        use matrix_sdk::ruma::events::room::message::ReplacementMetadata;
        let was = RoomMessageEventContent::emote_markdown("waves at <b>Ann</b>").msgtype;
        let target = EditTarget::of(Some(&was));
        assert!(target.emote && !target.media);
        assert!(!EditTarget::of(Some(&RoomMessageEventContent::text_plain("x").msgtype)).emote);
        assert!(!EditTarget::of(None).emote);
        let given: HashMap<String, String> = [("wave".to_owned(), "mxc://a.org/w".to_owned())].into();
        let c = edit_content("waves **twice** :wave:", target.old_html.as_deref(), target.emote, Some(&given), &[], &[]);
        let id = matrix_sdk::ruma::event_id!("$orig:a.org").to_owned();
        let sent = serde_json::to_value(c.make_replacement(ReplacementMetadata::new(id, None))).unwrap();
        assert_eq!(sent["msgtype"], "m.emote", "{sent}");
        assert_eq!(sent["m.new_content"]["msgtype"], "m.emote", "{sent}");
        assert_eq!(sent["m.new_content"]["body"], "waves **twice** :wave:", "{sent}");
        let html = sent["m.new_content"]["formatted_body"].as_str().unwrap_or("");
        assert!(html.contains("<strong>twice</strong>") && html.contains("mxc://a.org/w"), "{sent}");
        assert_eq!(sent["m.relates_to"]["rel_type"], "m.replace");
        let text = edit_content("plain", None, false, None, &[], &[]);
        assert_eq!(text.msgtype.msgtype(), "m.text");
    }

    /// /notice sends m.notice with what a text has (markdown, pills,
    /// mentions), an /me with it stays an /me, and an edited notice stays
    /// a notice. Planted-bugs: return `TextKind::Notice` first in
    /// TextKind::of; drop `n.formatted = t.formatted` in into_notice (the
    /// notice's markdown was lost); leave the Notice arm out of
    /// EditTarget::of (an edit made it m.text).
    #[test]
    fn a_notice_keeps_its_formatting_and_stays_one_when_edited() {
        assert_eq!(TextKind::of(false, false), TextKind::Text);
        assert_eq!(TextKind::of(true, false), TextKind::Emote);
        assert_eq!(TextKind::of(false, true), TextKind::Notice);
        assert_eq!(TextKind::of(true, true), TextKind::Emote);
        let ann = crate::protocol::MentionArg { user_id: "@ann:a.org".into(), name: "Ann".into() };
        let c = into_notice(message_content("hi **Ann**", true, false, None, std::slice::from_ref(&ann), &[]));
        let sent = serde_json::to_value(&c).unwrap();
        assert_eq!(sent["msgtype"], "m.notice", "{sent}");
        assert_eq!(sent["body"], "hi **Ann**", "{sent}");
        let html = sent["formatted_body"].as_str().unwrap_or("");
        assert!(html.contains("<strong>"), "{sent}");
        assert!(c.mentions.is_some(), "{sent}");
        // only a text becomes one
        let emote = into_notice(RoomMessageEventContent::emote_plain("waves"));
        assert_eq!(emote.msgtype.msgtype(), "m.emote");
        let was = RoomMessageEventContent::notice_markdown("bot **says**").msgtype;
        let target = EditTarget::of(Some(&was));
        assert!(target.notice && !target.emote && !target.media);
        assert!(target.old_html.is_some());
        assert!(!EditTarget::of(Some(&RoomMessageEventContent::text_plain("x").msgtype)).notice);
        // edit_of, the edit as sent: still m.notice (planted-bug: drop the
        // into_notice line in edit_of)
        match edit_of(&target, "bot **said**", None, &[], &[]) {
            EditedContent::RoomMessage(c) => assert_eq!(c.msgtype.msgtype(), "m.notice"),
            _ => panic!("a notice's edit is a message"),
        }
    }

    /// A room picked with # becomes a link to it where its name is first
    /// written outside a link, mentions nobody, and an edit keeps it while
    /// the name stays in the text. Planted-bugs: replace with `replacen` on
    /// the whole HTML (the room "matrix" breaks Ann's pill on matrix.org);
    /// set `content.mentions` in with_room_pills (a message with only a
    /// room would mention); skip room_pills_in_html in edit_content (the
    /// edit loses the link).
    #[test]
    fn a_room_pill_links_and_mentions_nobody() {
        let pill = |link: &str, name: &str| RoomPill { link: link.to_owned(), name: name.to_owned() };
        let body = "see #sfos:matrix.org and Lounge";
        let c = message_content(body, true, false, None, &[],
                                &[pill("https://matrix.to/#/%23sfos%3Amatrix.org", "#sfos:matrix.org"),
                                  pill("https://matrix.to/#/!x?via=a.org&via=b.org", "Lounge")]);
        let h = html(&c);
        assert!(h.contains("<a href=\"https://matrix.to/#/%23sfos%3Amatrix.org\">#sfos:matrix.org</a>"), "{h}");
        assert!(h.contains("<a href=\"https://matrix.to/#/!x?via=a.org&amp;via=b.org\">Lounge</a>"), "{h}");
        assert!(c.mentions.is_none(), "a room is no mention");
        if let MessageType::Text(t) = &c.msgtype {
            assert_eq!(t.body, body, "the plain body keeps the names");
        }

        // a room named like a part of a person's pill: only the text is linked
        let c = message_content("Ann on matrix", true, false, None,
                                &[MentionArg { user_id: "@ann:matrix.org".into(), name: "Ann".into() }],
                                &[pill("https://matrix.to/#/!m", "matrix")]);
        let h = html(&c);
        assert!(h.contains("<a href=\"https://matrix.to/#/@ann:matrix.org\">Ann</a>"), "{h}");
        assert!(h.ends_with("on <a href=\"https://matrix.to/#/!m\">matrix</a>"), "{h}");
        // a name not in the text, or a link that is not matrix.to, changes nothing
        let c = message_content("hello", true, false, None, &[], &[pill("https://matrix.to/#/!m", "Lounge"),
                                                                  pill("https://evil.example/x", "hello")]);
        assert!(!html(&c).contains("<a "), "{}", html(&c));

        // an edit keeps the room's link while the name is still written
        let old = "see <a href=\"https://matrix.to/#/%23sfos%3Amatrix.org\">#sfos:matrix.org</a> and \
                   <a href=\"https://matrix.to/#/!x?via=a.org&amp;via=b.org\">Lounge</a> \
                   <a href=\"https://matrix.to/#/@ann:a.org\">Ann</a>";
        let rooms = room_pills_in_html(old);
        assert_eq!(rooms, vec![pill("https://matrix.to/#/%23sfos%3Amatrix.org", "#sfos:matrix.org"),
                               pill("https://matrix.to/#/!x?via=a.org&via=b.org", "Lounge")]);
        let c = edit_content("now #sfos:matrix.org only", Some(old), false, None, &[], &[]);
        let h = html(&c);
        assert!(h.contains(">#sfos:matrix.org</a>"), "{h}");
        assert!(!h.contains("!x"), "{h}");
        assert!(c.mentions.is_none(), "{:?}", c.mentions);
    }

    /// A receipt for a closed room is held back only when it would move
    /// ours back to an older message; one that cannot be placed goes out.
    /// Planted-bug: compare the other way (`t > c`): every newer receipt
    /// is held back and an older one moves ours back.
    #[test]
    fn closed_room_receipts_never_go_back() {
        assert!(receipt_moves_back(Some(2_000), Some(1_000)));
        assert!(!receipt_moves_back(Some(1_000), Some(2_000)));
        assert!(!receipt_moves_back(Some(1_000), Some(1_000)));
        assert!(!receipt_moves_back(None, Some(1_000)));
        assert!(!receipt_moves_back(Some(1_000), None));
        assert!(!receipt_moves_back(None, None));
    }

    /// The first page reaches the unread line: half as much again for
    /// state rows and dates, never less than a usual page, at most 200.
    /// Planted-bug: drop the clamp's lower end (a room read to its end
    /// loads 20).
    #[test]
    fn the_first_page_covers_the_unread() {
        assert_eq!(first_page(0), PAGINATE_DEFAULT);
        assert_eq!(first_page(6), PAGINATE_DEFAULT);
        assert_eq!(first_page(40), 80);
        assert_eq!(first_page(100), 170);
        assert_eq!(first_page(1000), 200);
        assert_eq!(first_page(u64::MAX), 200);
    }
}

/// A file as send_file sends it: its path, its type (the UI's, from the
/// content, else guessed from the name) and its attachment config (size,
/// thumbnail, blurhash, spoiler, voice); no caption or reply yet.
#[allow(clippy::too_many_arguments)]
async fn prepared_attachment(
    path: String,
    mime: Option<&str>,
    w: Option<u64>,
    h: Option<u64>,
    thumb_path: Option<String>,
    thumb_w: Option<u64>,
    thumb_h: Option<u64>,
    blurhash: Option<String>,
    voice: bool,
    duration_ms: Option<u64>,
    spoiler: bool,
) -> Result<(PathBuf, mime::Mime, AttachmentConfig)> {
    let path = PathBuf::from(path);
    // the UI's type (from the content) first: a shared photo whose name had
    // no known extension went out as an unknown file, not as a picture
    let mime = mime
        .and_then(|m| m.parse::<mime::Mime>().ok())
        .filter(|m| *m != mime::APPLICATION_OCTET_STREAM)
        .unwrap_or_else(|| mime_guess::from_path(&path).first_or_octet_stream());
    let dim = |n: Option<u64>| n.and_then(|n| UInt::try_from(n).ok());
    let mut config = AttachmentConfig::default();
    // a file the app may not read (a memory card outside its sandbox)
    // or an empty one goes out as nothing anyone can open: said here
    let len = async { tokio::fs::File::open(&path).await?.metadata().await }
        .await
        .with_context(|| format!("cannot read {}", path.display()))?
        .len();
    if len == 0 {
        bail!("{} is empty", path.display());
    }
    let size = UInt::try_from(len).ok();
    if mime.type_() == mime::VIDEO {
        // other clients size the player and show the length before loading
        config.info = Some(AttachmentInfo::Video(BaseVideoInfo {
            width: dim(w),
            height: dim(h),
            duration: duration_ms.map(Duration::from_millis),
            size,
            blurhash,
            ..Default::default()
        }));
    } else if let (Some(w), Some(h)) = (dim(w), dim(h)) {
        config.info = Some(AttachmentInfo::Image(BaseImageInfo {
            width: Some(w),
            height: Some(h),
            size,
            blurhash,
            ..Default::default()
        }));
    }
    if let (Some(tp), Some(w), Some(h)) = (thumb_path, dim(thumb_w), dim(thumb_h)) {
        if let Ok(data) = tokio::fs::read(&tp).await {
            let size = UInt::try_from(data.len() as u64).unwrap_or_default();
            config.thumbnail = Some(Thumbnail {
                data,
                content_type: mime::IMAGE_JPEG,
                width: w,
                height: h,
                size,
            });
        }
        super::checks::remove_if_made_for_sending(std::path::Path::new(&tp)).await;
    }
    // a voice message: other clients show it as one (a player, not a file)
    if voice {
        let duration = duration_ms.map(Duration::from_millis);
        config.info = Some(AttachmentInfo::Voice(BaseAudioInfo { duration, size, ..Default::default() }));
    }
    config.extra_content = spoiler_content(&mime, spoiler);
    Ok((path, mime, config))
}

/// The gallery items send_file keeps until send_gallery, by room and the
/// UI's id for the gallery.
/// Each item by its place in the gallery; None: it failed (left out).
type PendingGallery = std::collections::BTreeMap<usize, Option<matrix_sdk_ui::timeline::GalleryItemInfo>>;

fn pending_galleries() -> &'static std::sync::Mutex<HashMap<String, PendingGallery>> {
    static PENDING: std::sync::OnceLock<std::sync::Mutex<HashMap<String, PendingGallery>>> = std::sync::OnceLock::new();
    PENDING.get_or_init(Default::default)
}

fn gallery_key(room_id: &str, id: &str) -> String {
    format!("{room_id} {id}")
}

/// A gallery's items in their order, the failed ones left out; once
/// `count` of them have come (or without a count, those there are).
fn gallery_items<T>(slots: std::collections::BTreeMap<usize, Option<T>>) -> Vec<T> {
    slots.into_values().flatten().collect()
}

/// Whether every item send_gallery waits for has come (prepared or failed).
fn gallery_complete<T>(slots: Option<&std::collections::BTreeMap<usize, Option<T>>>, count: Option<usize>) -> bool {
    match count {
        Some(n) => slots.map_or(0, |s| s.len()) >= n,
        None => true,
    }
}

/// A local echo of a picture, video, sound or file (one, not a gallery):
/// its file is still the SDK's local copy, not yet on the server.
fn media_echo(event: &matrix_sdk_base::store::SerializableEventContent) -> bool {
    let (raw, kind) = event.raw();
    kind == "m.room.message" && media_resend(&raw_value(raw)).is_some()
}

/// The thumbnail of a picture or file not taken, from the SDK's copy.
struct ResendThumb {
    uri: String,
    mime: mime::Mime,
    width: UInt,
    height: UInt,
}

/// What it takes to queue a picture or file again as it was sent: the
/// SDK's local copy of the file (and thumbnail) by their local mxc, its
/// name and type, what the event said of it, the caption, and everything
/// else of the event (reply and thread, mentions, a voice message's
/// marks) as extra content, which the SDK adds where its own event has
/// no such field.
struct MediaResend {
    file: String,
    thumb: Option<ResendThumb>,
    filename: String,
    mime: mime::Mime,
    info: matrix_sdk::attachment::AttachmentInfo,
    caption: Option<TextMessageEventContent>,
    extra: serde_json::Map<String, Value>,
}

/// The local echo's content as a new send (move_failed_media_back); none
/// for anything but one picture, video, sound or file whose file is the
/// SDK's local copy.
fn media_resend(content: &Value) -> Option<MediaResend> {
    use matrix_sdk::attachment::{AttachmentInfo, BaseAudioInfo, BaseImageInfo, BaseVideoInfo};
    let msgtype = content.get("msgtype")?.as_str()?;
    let local = |v: Option<&Value>| v.and_then(Value::as_str).filter(|u| u.starts_with("mxc://send-queue.localhost/")).map(str::to_owned);
    let file = local(content.get("url")).or_else(|| local(content.pointer("/file/url")))?;
    let info = content.get("info").cloned().unwrap_or(Value::Null);
    let uint = |k: &str| info.get(k).and_then(Value::as_u64).and_then(|n| UInt::try_from(n).ok());
    let duration = info.get("duration").and_then(Value::as_u64).map(std::time::Duration::from_millis);
    let typed: Option<mime::Mime> = info.get("mimetype").and_then(Value::as_str).and_then(|m| m.parse().ok());
    // the SDK makes the message's type from the file's: one that would
    // come out as another type is sent as a file
    let family = match msgtype {
        "m.image" => mime::IMAGE,
        "m.video" => mime::VIDEO,
        "m.audio" => mime::AUDIO,
        "m.file" => mime::APPLICATION,
        _ => return None,
    };
    let mime = match typed {
        Some(m) if m.type_() == family => m,
        Some(m) if msgtype == "m.file" && ![mime::IMAGE, mime::VIDEO, mime::AUDIO].contains(&m.type_()) => m,
        _ if msgtype == "m.file" => mime::APPLICATION_OCTET_STREAM,
        _ => return None,
    };
    let body = content.get("body").and_then(Value::as_str).unwrap_or_default().to_owned();
    let named = content.get("filename").and_then(Value::as_str).filter(|f| !f.is_empty());
    let (filename, caption) = match named {
        Some(f) if f != body => {
            let mut caption = TextMessageEventContent::plain(body.clone());
            if content.get("format").and_then(Value::as_str) == Some("org.matrix.custom.html") {
                if let Some(html) = content.get("formatted_body").and_then(Value::as_str) {
                    caption.formatted = Some(matrix_sdk::ruma::events::room::message::FormattedBody::html(html));
                }
            }
            (f.to_owned(), Some(caption))
        }
        Some(f) => (f.to_owned(), None),
        None => (body.clone(), None),
    };
    let info_typed = match msgtype {
        "m.image" => AttachmentInfo::Image(BaseImageInfo {
            height: uint("h"),
            width: uint("w"),
            size: uint("size"),
            blurhash: info.get("xyz.amorgan.blurhash").and_then(Value::as_str).map(str::to_owned),
            is_animated: info.get("is_animated").and_then(Value::as_bool),
        }),
        "m.video" => AttachmentInfo::Video(BaseVideoInfo {
            duration,
            height: uint("h"),
            width: uint("w"),
            size: uint("size"),
            blurhash: info.get("xyz.amorgan.blurhash").and_then(Value::as_str).map(str::to_owned),
            ..Default::default()
        }),
        "m.audio" if content.get("org.matrix.msc3245.voice").is_some() => {
            AttachmentInfo::Voice(BaseAudioInfo { duration, size: uint("size"), waveform: None })
        }
        "m.audio" => AttachmentInfo::Audio(BaseAudioInfo { duration, size: uint("size"), waveform: None }),
        _ => AttachmentInfo::File(BaseFileInfo { size: uint("size") }),
    };
    let thumb = local(info.get("thumbnail_url")).or_else(|| local(info.pointer("/thumbnail_file/url"))).and_then(|uri| {
        let t = info.get("thumbnail_info")?;
        let n = |k: &str| t.get(k).and_then(Value::as_u64).and_then(|n| UInt::try_from(n).ok());
        Some(ResendThumb {
            uri,
            mime: t.get("mimetype").and_then(Value::as_str).and_then(|m| m.parse().ok()).unwrap_or(mime::IMAGE_JPEG),
            width: n("w")?,
            height: n("h")?,
        })
    });
    // the rest as it was; the SDK's own fields come first where both have one
    let mut extra = content.as_object().cloned().unwrap_or_default();
    for k in ["msgtype", "body", "url", "file", "filename", "format", "formatted_body"] {
        extra.remove(k);
    }
    if let Some(Value::Object(i)) = extra.get_mut("info") {
        for k in ["thumbnail_url", "thumbnail_file", "thumbnail_info", "mimetype"] {
            i.remove(k);
        }
    }
    Some(MediaResend { file, thumb, filename, mime, info: info_typed, caption, extra })
}

/// An attachment's bytes decrypted in place, as the spec's version 2 has
/// it (AES-256-CTR, the key and counter from the event), without a
/// checksum to compare (fetch_unhashed).
pub(crate) fn decrypt_unhashed(file: &matrix_sdk::ruma::events::room::EncryptedFile, bytes: &mut [u8]) -> Result<()> {
    use aes::cipher::{KeyIvInit, StreamCipher};
    use matrix_sdk::ruma::events::room::EncryptedFileInfo;
    let EncryptedFileInfo::V2(info) = &file.info else { bail!("an attachment of an unknown version") };
    let mut aes = ctr::Ctr128BE::<aes::Aes256>::new(info.k.as_inner().into(), info.iv.as_inner().into());
    aes.apply_keystream(bytes);
    Ok(())
}

#[cfg(test)]
mod unhashed_tests {
    /// The lenient decryption is the spec's AES-256-CTR: what the SDK's own
    /// encryptor made decrypts back to the plain bytes (its hashes left
    /// out). Planted-bug: no keystream applied (the bytes as fetched), or
    /// a zeroed counter block in place of the event's iv. (Ctr64BE is no
    /// plant: the SDK's ivs end in eight zero bytes, so both agree.)
    #[test]
    fn an_unhashed_attachment_decrypts_as_the_sdk_encrypted_it() {
        use matrix_sdk_base::crypto::AttachmentEncryptor;
        use std::io::Read;
        let plain: Vec<u8> = (0..70_000u32).map(|i| (i * 7 % 251) as u8).collect();
        let mut cursor = std::io::Cursor::new(plain.clone());
        let mut enc = AttachmentEncryptor::new(&mut cursor);
        let mut bytes = Vec::new();
        enc.read_to_end(&mut bytes).unwrap();
        let info = enc.finish();
        let file = matrix_sdk::ruma::events::room::EncryptedFile::new(
            matrix_sdk::ruma::OwnedMxcUri::from("mxc://x/y"), info.encryption_info, Default::default());
        assert_ne!(bytes, plain);
        super::decrypt_unhashed(&file, &mut bytes).unwrap();
        assert_eq!(bytes, plain);
    }
}
