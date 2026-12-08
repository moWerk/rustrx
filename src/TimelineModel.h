/*
 * Copyright (C) 2026 - Timo Könnecke <github.com/moWerk>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */
#ifndef TIMELINEMODEL_H
#define TIMELINEMODEL_H

#include <QAbstractListModel>
#include <QHash>
#include <QSet>
#include <QSize>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include "Keys.h"

// The open room's timeline, newest first (row 0), for a list laid out
// bottom to top. Rows are the core's item objects; media paths are kept
// across snapshots because the core only reports them once. body_html,
// caption_html and thread_html are a row's plain texts as StyledText, and
// each reaction carries its key as one ("label"), all made once per row.
// The core sends a timeline as the order of its ids and only the items new
// or changed since its last event (applyTimeline); the items are kept here
// by id between events.
class TimelineModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    // the height custom emoji are drawn at in a message, in pixels
    Q_PROPERTY(int emoteSize READ emoteSize WRITE setEmoteSize NOTIFY emoteSizeChanged)
    // the height of Twemoji in the small lines (reactions, a thread's latest reply)
    Q_PROPERTY(int smallEmojiSize READ smallEmojiSize WRITE setSmallEmojiSize NOTIFY smallEmojiSizeChanged)
    // our own messages count as read from this row on (rows newest first:
    // this one and every older), -1 while none does; once per change of
    // the rows, so each own message's time line asks nothing (readFromIn)
    Q_PROPERTY(int othersReadFrom READ othersReadFrom NOTIFY othersReadFromChanged)
    // a message of emoji only (no other text, Twemoji has a picture for
    // each) draws them at this height, 0: as any message (Element's big
    // emoji)
    Q_PROPERTY(int bigEmojiSize READ bigEmojiSize WRITE setBigEmojiSize NOTIFY bigEmojiSizeChanged)
    // messages as their plain text: the html role empty, so the rows show
    // body_html (Settings > App "Show formatting" off)
    Q_PROPERTY(bool plainText READ plainText WRITE setPlainText NOTIFY plainTextChanged)
    // goes up whenever the rows change, in place too: what a row reads of
    // its neighbours (runRow) is read again on it
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)

public:
    explicit TimelineModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // the whole timeline, oldest first
    void setItems(const QVariantList &items);
    // a "timeline" or "thread_timeline" event (docs/PROTOCOL.md); true when
    // it could not be applied and the core is to send everything again
    // (timeline_resync), asked once until that comes
    bool applyTimeline(const QVariantMap &ev);
    // eventId: an event's id, or a gallery item's key (galleryKey)
    void setMediaPath(const QString &eventId, bool thumb, const QString &path);
    // the key a gallery message's item has its paths under (MSC4274): the
    // event id, "|" and the item's index; eventOfKey and indexOfKey take
    // it apart again (the event id itself for any other key, index -1)
    static QString galleryKey(const QString &eventId, int index);
    static QString eventOfKey(const QString &key);
    static int indexOfKey(const QString &key);
    // the media folder was emptied: the paths forgotten; returns the rows'
    // pictures that had one (event id or gallery key, thumbnail or not), to ask again
    QVector<QPair<QString, bool>> clearMediaPaths();
    // a custom emoji's picture arrived in the cache
    void setEmotePath(const QString &mxc, const QString &path);
    // the cache was emptied: ask again when shown
    void clearEmotes();
    int emoteSize() const { return m_emoteSize; }
    void setEmoteSize(int size);
    int smallEmojiSize() const { return m_smallEmojiSize; }
    void setSmallEmojiSize(int size);
    void clear();
    Q_INVOKABLE QVariantMap get(int row) const;
    // what a group's sender runs compare (sender-colours.js continues):
    // kind, sender, type and ts, without get()'s copy of the whole row
    Q_INVOKABLE QVariantMap runRow(int row) const;
    // a tap on a run of removed messages' line: every removed message of
    // the run around row shows on its own again (runRow's "open"), until
    // another room opens; one removed later next to them joins them
    Q_INVOKABLE void openRun(int row);
    // the row of an event, or -1 while it is not loaded (a reply's original)
    Q_INVOKABLE int rowOfEvent(const QString &eventId) const;
    // the first row of a kind ("readmarker"), or -1; without get()'s copy
    // of every row (the room page asks on each change of the count)
    Q_INVOKABLE int rowOfKind(const QString &kind) const;
    // the pictures (m.image) a swipe in the full-screen viewer goes
    // through, by event id, newest first as the rows: sent ones only (a
    // swipe needs the id); `opened` is among them whatever its kind (a
    // sticker opened by a tap)
    Q_INVOKABLE QStringList pictureIds(const QString &opened) const;
    // the newest message our own read receipt is on (-1: not loaded)
    Q_INVOKABLE int rowOwnRead() const;
    int othersReadFrom() const { return m_othersReadFrom; }
    // an own message is read once another member's receipt sits on it or
    // on a newer row, or another member sent a message after it: their
    // message is their receipt, and the core leaves a row's sender out of
    // its read_by (dates, the unread line, joins and state changes count
    // for nothing). items newest first; the first row from which on every
    // own message is read, -1 for none
    static int readFromIn(const QVariantList &items);
    // the newest of our own messages its menu offers Edit for (a sent text,
    // emote or notice the core calls editable), or -1: Up in an empty
    // composer edits it
    Q_INVOKABLE int rowLastEditable() const;
    // Search in the room: the loaded messages whose text (a caption, a
    // file's name, a poll's question or answers), sender name or user ID
    // holds text, ignoring case, newest first, at most limit of them:
    // { event_id, sender, sender_name, body, ts }. It runs on what the
    // client holds, so encrypted rooms are searched too. Sent messages only
    // (a jump needs the event id); no dates, join or state lines, removed
    // or unreadable ones.
    Q_INVOKABLE QVariantList search(const QString &text, int limit) const;
    // the same over the messages that mention us (the highlight, others'
    // only); an empty text lists them all
    Q_INVOKABLE QVariantList searchMentions(const QString &text, int limit) const;
    static bool mentionMatches(const QVariantMap &item, const QString &text);
    // a text whose every grapheme is an emoji Twemoji draws, white space
    // aside, and at least one of them
    static bool emojiOnly(const QString &body);
    // every row drawn anew (Twemoji switched on or off)
    void redraw();
    int bigEmojiSize() const { return m_bigEmojiSize; }
    void setBigEmojiSize(int size);
    bool plainText() const { return m_plainText; }
    int revision() const { return m_revision; }
    void setPlainText(bool plain);
    // A jump to a date: { row, covered }. row: the oldest message sent at
    // or after ms (an event with its id; date and unread lines, local
    // echoes left out), -1 when none is loaded; covered: an older one is
    // loaded too, so nothing of that time is missing before row.
    Q_INVOKABLE QVariantMap rowAtTime(double ms) const;
    static int rowAtTimeIn(const QVariantList &items, qint64 ms, bool *covered);
    static bool searchMatches(const QVariantMap &item, const QString &text);
    // the message a reader has read up to when the row was on screen: the
    // row's own, or the next older one (past dates, the unread line and
    // messages still being sent); empty when there is none
    Q_INVOKABLE QString seenEventId(int row) const;
    // a row's message with its spoilers' text shown (they are covered in
    // the html role), for when the reader taps one
    Q_INVOKABLE QString spoilersShown(int row) const;
    // the reader opened this row's spoilers: they stay open when its
    // delegate comes back after scrolling (until another room opens)
    Q_INVOKABLE bool spoilersOpen(int row) const;
    // a tapped link in a row's message or quote whose text looks like an
    // address of another host than the link's own (audit UC8): { shown,
    // goes } (the two hosts); empty when it opens as it is
    Q_INVOKABLE QVariantMap linkHosts(int row, const QString &link) const;
    static QVariantMap linkHostsIn(const QString &rendered, const QString &link);
    // the link a covered spoiler is
    static constexpr const char *kSpoilerLink = "rustrx:spoiler";
    // what the html role holds for a message too long to draw (audit UC1):
    // a tag renderHtml never makes, so no message text can come out as it;
    // QML shows its own words in its place
    static constexpr const char *kTooLong = "<rustrx-too-long>";
    // around a code block in the html and body_html roles (<pre> in the
    // HTML, a ``` fence in a plain body): tags renderHtml never makes from
    // the text, holding the code escaped and nothing else; QML draws it in
    // its box (qml/code-blocks.js). Inline code comes as a bare <code>.
    static constexpr const char *kCodeOpen = "<rustrx-code>";
    static constexpr const char *kCodeClose = "</rustrx-code>";
    // right after kCodeOpen, where the block names its language (a fence's
    // info string, a <code class="language-x">): kCodeLangOpen, one name
    // of codeLanguage's list, kCodeLangClose (the highlighter's colours)
    static constexpr const char *kCodeLangOpen = "<rustrx-lang>";
    static constexpr const char *kCodeLangClose = "</rustrx-lang>";
    // a language as the sender named it, as one of the names the
    // highlighter knows (qml/code-blocks.js), "" for any other
    static QString codeLanguage(const QString &named);
    // kCodeOpen, the language mark where there is one
    static QString codeOpen(const QString &language);
    // a plain body's ``` fences as code blocks, the rest linkified
    static QString fencedBody(const QString &body, int emojiHeight);
    // the most characters a message may draw. Qt 5.6's StyledText indents
    // each list item by 6 characters per open list, so nested lists draw
    // far more than they weigh (300 of them in 2.4 KB drew 540 000); a
    // 64 KiB event of ordinary text or lists stays well below
    static const int kMaxDrawn = 200000;
    // the custom emoji fetched per message (its text, quote and reactions)
    static const int kMaxEmotesPerItem = 64;
    // the cached full file for an event, or an empty string
    Q_INVOKABLE QString mediaPath(const QString &eventId) const { return m_media.value(eventId); }
    // a gallery item's (key: galleryKey) cached thumbnail, or an empty string
    Q_INVOKABLE QString thumbPathOf(const QString &key) const { return m_thumbs.value(key); }

signals:
    void countChanged();
    void mediaChanged(const QString &eventId);
    void emoteSizeChanged();
    void smallEmojiSizeChanged();
    void othersReadFromChanged();
    void bigEmojiSizeChanged();
    void plainTextChanged();
    void revisionChanged();
    // a custom emoji (mxc address) is shown that is not in the cache yet
    void emoteWanted(const QString &mxc);

private:
    // a row's rendered parts, made when first asked for and kept until the
    // row or what it shows changes
    struct Rendered {
        bool hasHtml = false, hasReply = false, hasReactions = false, hasEmotes = false;
        bool hasBody = false, hasCaption = false, hasThread = false;
        QString html;
        QString body, caption, thread;
        QVariant reply;
        QVariantList reactions;
        QVariantList emotes;
    };
    Rendered &rendered(const QVariantMap &item) const;
    QString cachedHtml(const QVariantMap &item) const;
    QVariant cachedReply(const QVariantMap &item) const;
    QVariantList cachedReactions(const QVariantMap &item) const;
    QVariantList cachedEmotes(const QVariantMap &item) const;
    QString cachedBody(const QVariantMap &item) const;
    QString cachedCaption(const QVariantMap &item) const;
    QString cachedThread(const QVariantMap &item) const;
    void forget(const QVariant &item);
    QVector<int> changedRoles(const QVariantMap &from, const QVariantMap &to) const;
    void apply(const QVector<QString> &ids, const QVariantList &target, const QSet<QString> *changed);
    QVariantMap withMedia(QVariantMap item) const;
    // codeMarks: the code as kCodeOpen blocks and bare <code>, for the
    // message itself (a quote keeps <pre> bare and inline code as text)
    QString renderHtml(const QString &html, int emojiHeight = 0, bool spoilersShown = false,
                       bool codeMarks = false) const;
    QVariantList renderReactions(const QVariantList &reactions) const;
    void askEmotes(const QVariantMap &item);
    bool usesEmote(const QVariantMap &item, const QString &mxc) const;
    QVariantList emotesOf(const QVariantMap &item) const;
    QVariant renderReply(const QVariant &reply) const;

    // the emoji height of a row's text: big for one of emoji only
    int emojiHeightOf(const QVariantMap &item) const;
    int m_bigEmojiSize = 0;
    bool m_plainText = false;
    int m_revision = 0;
    QSet<QString> m_runsOpen;   // row ids of the removed messages shown one by one

    QVariantList m_items;
    QVector<QString> m_ids;   // each row's id, as m_items
    // the core's items by id, for the events that send only the changed
    // ones; the stream they belong to and the last event's number
    QHash<QString, QVariant> m_store;
    qint64 m_stream = 0;
    qint64 m_seq = 0;
    bool m_resyncAsked = false;
    // rowOfEvent's and rowOwnRead's answers, made when asked after a change
    void indexRows() const;
    mutable QHash<QString, int> m_rowOf;
    mutable int m_ownReadRow = -1;
    mutable bool m_rowsDirty = true;
    int m_othersReadFrom = -1;
    void updateReadFrom();
    QHash<QString, QString> m_media;
    QHash<QString, QString> m_thumbs;
    QHash<int, QByteArray> m_roles;
    // the map key of each role, and the role of each key
    QHash<int, QString> m_keys;
    QHash<QString, int> m_roleOf;
    int m_htmlRole, m_reactionsRole, m_replyRole, m_emotesRole, m_mediaRole, m_thumbRole, m_blurRole;
    // a gallery row's items' paths, in the items' order ("" for one not here)
    int m_galleryMediaRole, m_galleryThumbsRole;
    QStringList galleryPaths(const QVariantMap &item, bool thumb) const;
    int m_bodyHtmlRole, m_captionHtmlRole, m_threadHtmlRole;
    mutable QHash<QString, Rendered> m_rendered;
    mutable QSet<QString> m_spoilersOpen;   // event ids whose spoilers the reader opened
    // the emoji cache was emptied: the next snapshot asks for every row's
    bool m_askAll = false;
    struct Emote { QString path; QSize size; };
    QHash<QString, Emote> m_emotes;
    QSet<QString> m_emotesAsked;
    int m_emoteSize = Keys::kDefaultEmoteSize;
    // until QML sets it: about the extra small text at the usual ratio
    int m_smallEmojiSize = Keys::kDefaultEmoteSize * 3 / 4;
};

#endif
