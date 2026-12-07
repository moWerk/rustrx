// SPDX-License-Identifier: GPL-3.0-or-later
//! Polls one starts, edits and ends (MSC3381, the unstable events every
//! client reads and the SDK's timeline shows), and a room's poll history;
//! voting is `poll_vote` in timeline.rs. (part of `impl Core`)

use super::*;
use crate::serialize::item_json;
use matrix_sdk::ruma::events::{AnyMessageLikeEventContent, AnySyncMessageLikeEvent, AnySyncTimelineEvent};
use matrix_sdk::ruma::events::poll::start::PollKind;
use matrix_sdk::ruma::events::poll::unstable_end::UnstablePollEndEventContent;
use matrix_sdk::ruma::events::poll::unstable_start::{
    NewUnstablePollStartEventContent, UnstablePollAnswer, UnstablePollAnswers, UnstablePollStartContentBlock,
    UnstablePollStartEventContent,
};
use matrix_sdk::ruma::UInt;
use matrix_sdk_ui::timeline::MsgLikeKind;
use std::sync::atomic::{AtomicBool, Ordering};

/// The most answers a poll may have (MSC3381; ruma refuses more).
pub(crate) const POLL_MAX_ANSWERS: usize = 20;

/// A poll's start event: the question and the answers trimmed, empty
/// answers left out, 2 to 20 of them; ids "1".."n" in their order.
/// Multiple choice lets each voter pick up to all of them. Disclosed: the
/// votes show while it is open, else only once it has ended. The text
/// fallback is the question with the numbered answers, for clients
/// without polls.
pub(crate) fn poll_start_content(
    question: &str,
    answers: &[String],
    multiple: bool,
    disclosed: bool,
) -> Result<UnstablePollStartEventContent> {
    let (block, fallback) = poll_block(question, answers, multiple, disclosed)?;
    Ok(NewUnstablePollStartEventContent::plain_text(fallback, block).into())
}

/// A poll's content block and its text fallback (poll_start_content), for
/// a new poll and for an edit of one alike.
pub(crate) fn poll_block(
    question: &str,
    answers: &[String],
    multiple: bool,
    disclosed: bool,
) -> Result<(UnstablePollStartContentBlock, String)> {
    let question = question.trim();
    if question.is_empty() {
        bail!("a poll needs a question");
    }
    let texts: Vec<&str> = answers.iter().map(|a| a.trim()).filter(|a| !a.is_empty()).collect();
    if texts.len() < 2 {
        bail!("a poll needs at least two answers");
    }
    if texts.len() > POLL_MAX_ANSWERS {
        bail!("a poll has at most {POLL_MAX_ANSWERS} answers");
    }
    let list: Vec<UnstablePollAnswer> =
        texts.iter().enumerate().map(|(i, t)| UnstablePollAnswer::new((i + 1).to_string(), *t)).collect();
    let mut block = UnstablePollStartContentBlock::new(question, UnstablePollAnswers::try_from(list)?);
    // ruma's default kind is undisclosed and its default one answer: both set here
    block.kind = if disclosed { PollKind::Disclosed } else { PollKind::Undisclosed };
    block.max_selections = UInt::try_from(if multiple { texts.len() } else { 1 })?;
    let mut fallback = question.to_owned();
    for (i, t) in texts.iter().enumerate() {
        fallback.push_str(&format!("\n{}. {t}", i + 1));
    }
    Ok((block, fallback))
}

/// The poll history's event filter: a poll's start. Encrypted events the
/// SDK keeps whatever the filter says (they may decrypt later); what is
/// no poll after all is left out when the list is made. Votes, ends and
/// edits reach their poll whatever the filter says (the SDK's aggregations).
fn poll_event(ev: &AnySyncTimelineEvent) -> bool {
    match ev {
        AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::RoomEncrypted(_)) => true,
        AnySyncTimelineEvent::MessageLike(m) => matches!(
            m.original_content(),
            Some(AnyMessageLikeEventContent::UnstablePollStart(UnstablePollStartEventContent::New(_)))
        ),
        _ => false,
    }
}

fn is_poll(item: &TimelineItem) -> bool {
    item.as_event()
        .and_then(|e| e.content().as_msglike())
        .is_some_and(|m| matches!(m.kind, MsgLikeKind::Poll(_)))
}

/// The polls of a timeline's items as the chat's rows (item_json), newest
/// first; local echoes (no event id yet) left out.
fn poll_rows(items: &[Arc<TimelineItem>], own: &UserId) -> Vec<Value> {
    let names = HashMap::new();
    items
        .iter()
        .rev()
        .filter(|i| is_poll(i) && i.as_event().is_some_and(|e| e.event_id().is_some()))
        .map(|i| item_json(i, own, &names))
        .collect()
}

/// The paging of the open poll history, shared with its stream task (as
/// the gallery's).
#[derive(Default)]
pub(crate) struct PollPaging {
    busy: AtomicBool,
    /// the room's first event was reached, or POLLS_MAX_ITEMS
    done: AtomicBool,
    /// the list is sent again (the busy flag changed)
    poke: tokio::sync::Notify,
}

pub(crate) struct OpenPolls {
    pub(crate) room_id: OwnedRoomId,
    timeline: Arc<Timeline>,
    paging: Arc<PollPaging>,
    task: JoinHandle<()>,
}

impl OpenPolls {
    pub(crate) fn task_handle(self) -> JoinHandle<()> {
        self.task
    }
}

/// The end event's text for clients without polls: the answers with the
/// most votes, none when nobody voted.
pub(crate) fn poll_end_text(answers: &[(String, usize)]) -> String {
    let top = answers.iter().map(|(_, n)| *n).max().unwrap_or(0);
    if top == 0 {
        return "The poll has ended. No votes.".to_owned();
    }
    let best: Vec<&str> = answers.iter().filter(|(_, n)| *n == top).map(|(t, _)| t.as_str()).collect();
    if best.len() == 1 {
        format!("The poll has ended. Top answer: {}", best[0])
    } else {
        format!("The poll has ended. Top answers: {}", best.join(", "))
    }
}

impl Core {
    /// A new poll in the room's timeline, through its send queue (a local
    /// echo first, as any message).
    pub(crate) async fn poll_start(
        &self,
        room_id: &str,
        question: &str,
        answers: &[String],
        multiple: bool,
        disclosed: bool,
    ) -> Result<()> {
        let content = poll_start_content(question, answers, multiple, disclosed)?;
        let room = self.room(room_id).await?;
        let tl = self.timeline_for(&room).await?;
        tl.send(content.into()).await?;
        Ok(())
    }

    /// Ends one of our own polls that is still open: no more votes count,
    /// and an undisclosed one shows its votes. Others' polls are refused
    /// here (clients ignore an end from anyone but the poll's sender or a
    /// moderator; Rustrx offers it for one's own only).
    pub(crate) async fn poll_end(&self, room_id: &str, event_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let id = EventId::parse(event_id)?;
        let tl = self.timeline_holding(&room, Some(event_id)).await?;
        let item = tl.item_by_event_id(&id).await.context("the poll is not in the loaded timeline")?;
        if !item.is_own() {
            bail!("only one's own poll can be ended");
        }
        let Some(MsgLikeKind::Poll(poll)) = item.content().as_msglike().map(|m| &m.kind) else {
            bail!("the message is not a poll");
        };
        let r = poll.results();
        if r.end_time.is_some() {
            bail!("the poll has ended already");
        }
        let counts: Vec<(String, usize)> = r
            .answers
            .iter()
            .map(|a| (a.text.clone(), r.votes.get(&a.id).map(Vec::len).unwrap_or(0)))
            .collect();
        room.send(UnstablePollEndEventContent::new(poll_end_text(&counts), id)).await?;
        Ok(())
    }

    /// One of our own polls as newly written, while nobody voted and it is
    /// open (the SDK's is_editable, as Element's clients allow it): an
    /// edit (m.replace) other clients show in its place. Answer ids start
    /// at "1" again; with no votes there is nothing they would lose.
    pub(crate) async fn poll_edit(
        &self,
        room_id: &str,
        event_id: &str,
        question: &str,
        answers: &[String],
        multiple: bool,
        disclosed: bool,
    ) -> Result<()> {
        let (block, fallback) = poll_block(question, answers, multiple, disclosed)?;
        let room = self.room(room_id).await?;
        let id = EventId::parse(event_id)?;
        let tl = self.timeline_holding(&room, Some(event_id)).await?;
        let item = tl.item_by_event_id(&id).await.context("the poll is not in the loaded timeline")?;
        if !item.is_own() {
            bail!("only one's own poll can be edited");
        }
        if !matches!(item.content().as_msglike().map(|m| &m.kind), Some(MsgLikeKind::Poll(_))) {
            bail!("the message is not a poll");
        }
        if !item.is_editable() {
            bail!("a poll can be edited only while it is open and nobody has voted");
        }
        tl.edit(&item.identifier(), EditedContent::PollStart { fallback_text: fallback, new_content: block }).await?;
        Ok(())
    }

    /// The room's poll history: a timeline of the room that holds only its
    /// polls, sent as "room_polls" (newest first, with their votes) on
    /// every change until close_polls; the first page of older ones is
    /// asked at once. It shares the room's event cache, as the gallery.
    pub(crate) async fn open_polls(&'static self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let own = self.client().await?.user_id().context("no user id")?.to_owned();
        self.close_polls().await;
        let seq = self.state.lock().await.polls_seq;
        self.note_timeline(room.room_id(), None);
        let timeline = Arc::new(
            room.timeline_builder()
                .with_focus(TimelineFocus::Live { hide_threaded_events: false })
                .event_filter(|ev, rules| matrix_sdk_ui::timeline::default_event_filter(ev, rules) && poll_event(ev))
                .build()
                .await?,
        );
        let paging = Arc::new(PollPaging::default());
        let (tl, pg) = (timeline.clone(), paging.clone());
        let rid = room.room_id().to_owned();
        let task = self.rt.spawn(async move {
            let (_, mut stream) = tl.subscribe().await;
            loop {
                let items: Vec<Arc<TimelineItem>> = tl.items().await.into_iter().collect();
                self.emit(json!({"ev": "room_polls", "room_id": rid.as_str(), "polls": poll_rows(&items, &own),
                                 "loading": pg.busy.load(Ordering::Acquire),
                                 "more": !pg.done.load(Ordering::Acquire)}));
                tokio::select! {
                    next = stream.next() => if next.is_none() { break },
                    _ = pg.poke.notified() => {}
                }
            }
        });
        let mut st = self.state.lock().await;
        if st.polls_seq != seq {
            task.abort();
            return Ok(());
        }
        st.polls_seq += 1;
        if let Some(old) = st.polls.replace(OpenPolls { room_id: room.room_id().to_owned(), timeline, paging, task }) {
            old.task_handle().abort();
        }
        drop(st);
        tracing::info!("polls: open");
        self.polls_more(room_id).await
    }

    /// The next page of older polls: back pagination until POLLS_PAGE_ITEMS
    /// more came, the room's start, or POLLS_PAGE_BATCHES batches. One at a
    /// time; none after the start.
    pub(crate) async fn polls_more(&'static self, room_id: &str) -> Result<()> {
        let open = {
            let st = self.state.lock().await;
            st.polls.as_ref().filter(|m| m.room_id.as_str() == room_id).map(|m| (m.timeline.clone(), m.paging.clone()))
        };
        let Some((tl, paging)) = open else { return Ok(()) };
        if paging.done.load(Ordering::Acquire) || paging.busy.swap(true, Ordering::AcqRel) {
            return Ok(());
        }
        paging.poke.notify_one();
        let rid = room_id.to_owned();
        let count = |items: Vec<Arc<TimelineItem>>| items.iter().filter(|i| is_poll(i)).count();
        self.spawn_timeline_work(async move {
            let before = count(tl.items().await.into_iter().collect());
            let mut batches = 0;
            for _ in 0..POLLS_PAGE_BATCHES {
                batches += 1;
                match tl.paginate_backwards(GALLERY_BATCH_EVENTS).await {
                    Ok(true) => {
                        paging.done.store(true, Ordering::Release);
                        break;
                    }
                    Ok(false) => {}
                    Err(e) => {
                        tracing::info!(room = %rid, "polls: page: {e}");
                        break;
                    }
                }
                let now = count(tl.items().await.into_iter().collect());
                if now >= POLLS_MAX_ITEMS {
                    paging.done.store(true, Ordering::Release);
                    break;
                }
                if now >= before + POLLS_PAGE_ITEMS {
                    break;
                }
            }
            tracing::debug!(room = %rid, batches, "polls: paged");
            paging.busy.store(false, Ordering::Release);
            paging.poke.notify_one();
        });
        Ok(())
    }

    pub(crate) async fn close_polls(&self) {
        let mut st = self.state.lock().await;
        st.polls_seq += 1;
        if let Some(open) = st.polls.take() {
            open.task.abort();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::Value;

    fn strings(v: &[&str]) -> Vec<String> {
        v.iter().map(|s| s.to_string()).collect()
    }

    fn json_of(c: &UnstablePollStartEventContent) -> Value {
        let UnstablePollStartEventContent::New(new) = c else { panic!("a new poll") };
        serde_json::to_value(new).unwrap()
    }

    /// The event other clients read: kind, max selections, trimmed answers
    /// with unique ids, empty ones left out, and the fallback.
    /// Planted-bug: leave ruma's default kind (undisclosed) in place, or
    /// set max_selections to the answers given rather than those kept.
    #[test]
    fn start_content_is_what_clients_read() {
        let c = poll_start_content("  Lunch?  ", &strings(&[" Pizza ", "", "  ", "Soup", "Salad"]), true, true).unwrap();
        let v = json_of(&c);
        let p = &v["org.matrix.msc3381.poll.start"];
        assert_eq!(p["question"]["org.matrix.msc1767.text"], "Lunch?");
        assert_eq!(p["kind"], "org.matrix.msc3381.poll.disclosed");
        assert_eq!(p["max_selections"], 3);
        let answers = p["answers"].as_array().unwrap();
        let ids: Vec<&str> = answers.iter().map(|a| a["id"].as_str().unwrap()).collect();
        let texts: Vec<&str> = answers.iter().map(|a| a["org.matrix.msc1767.text"].as_str().unwrap()).collect();
        assert_eq!(ids, ["1", "2", "3"]);
        assert_eq!(texts, ["Pizza", "Soup", "Salad"]);
        assert_eq!(v["org.matrix.msc1767.text"], "Lunch?\n1. Pizza\n2. Soup\n3. Salad");

        let single = json_of(&poll_start_content("Q", &strings(&["a", "b"]), false, false).unwrap());
        let p = &single["org.matrix.msc3381.poll.start"];
        assert_eq!(p["kind"], "org.matrix.msc3381.poll.undisclosed");
        assert_eq!(p["max_selections"], 1);
    }

    /// Planted-bug: count the answers before the empty ones are left out,
    /// or allow 21.
    #[test]
    fn start_content_refuses_what_is_not_a_poll() {
        assert!(poll_start_content(" ", &strings(&["a", "b"]), false, true).is_err());
        assert!(poll_start_content("Q", &strings(&["a", " ", ""]), false, true).is_err());
        let many: Vec<String> = (0..21).map(|i| i.to_string()).collect();
        assert!(poll_start_content("Q", &many, false, true).is_err());
        assert!(poll_start_content("Q", &many[..20], false, true).is_ok());
    }

    /// An edit's block is a new poll's: the same refusals and the same
    /// content, its fallback too.
    /// Planted-bug: build the edit's block without poll_block (its kind
    /// left at ruma's default, undisclosed).
    #[test]
    fn edit_block_is_a_new_polls() {
        let (block, fallback) = poll_block(" Q ", &strings(&["a", " ", "b"]), true, true).unwrap();
        assert_eq!(fallback, "Q\n1. a\n2. b");
        assert!(matches!(block.kind, PollKind::Disclosed));
        assert_eq!(block.max_selections, UInt::from(2u8));
        assert!(poll_block("Q", &strings(&["only one"]), false, true).is_err());
    }

    /// The history's filter: a poll's start, and what may turn out to be
    /// one (encrypted); not its votes or other messages.
    /// Planted-bug: let every message through (the history fills with the
    /// whole chat), or leave encrypted events out (no poll of an
    /// encrypted room ever shows).
    #[test]
    fn history_filter_takes_poll_starts() {
        let ev = |v: Value| -> AnySyncTimelineEvent { serde_json::from_value(v).unwrap() };
        let base = |t: &str, content: Value| {
            json!({"type": t, "content": content, "event_id": "$e", "sender": "@a:s", "origin_server_ts": 1})
        };
        let start = poll_start_content("Q", &strings(&["a", "b"]), false, true).unwrap();
        assert!(poll_event(&ev(base("org.matrix.msc3381.poll.start", json_of(&start)))));
        assert!(poll_event(&ev(base("m.room.encrypted", json!({"algorithm": "m.megolm.v1.aes-sha2",
            "ciphertext": "x", "device_id": "D", "sender_key": "k", "session_id": "s"})))));
        assert!(!poll_event(&ev(base("m.room.message", json!({"msgtype": "m.text", "body": "hi"})))));
        assert!(!poll_event(&ev(base("org.matrix.msc3381.poll.response", json!({
            "m.relates_to": {"rel_type": "m.reference", "event_id": "$p"},
            "org.matrix.msc3381.poll.response": {"answers": ["1"]}})))));
    }

    /// Planted-bug: name the first answer when two share the top.
    #[test]
    fn end_text_names_the_top_answers() {
        let a = |v: &[(&str, usize)]| v.iter().map(|(t, n)| (t.to_string(), *n)).collect::<Vec<_>>();
        assert_eq!(poll_end_text(&a(&[("x", 0), ("y", 0)])), "The poll has ended. No votes.");
        assert_eq!(poll_end_text(&a(&[("x", 1), ("y", 3)])), "The poll has ended. Top answer: y");
        assert_eq!(poll_end_text(&a(&[("x", 2), ("y", 2), ("z", 1)])), "The poll has ended. Top answers: x, y");
    }
}
