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
#ifndef ROOMLISTS_H
#define ROOMLISTS_H

#include <QCollator>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVariant>
#include <QPair>
#include <QScopedPointer>
#include <QVector>
#include <QTimer>
#include <functional>
#include <QVariantList>
#include <QVariantMap>

class QSettings;
class RoomModel;

// The room lists of the tabs, made from the core's `rooms` event: each tab's
// order and switches, the filter, the unread totals, the notifications and
// invitation banners they lead to, and the requests to join. Rustrx owns it
// and shows its properties and signals as its own.
class RoomLists : public QObject
{
    Q_OBJECT

public:
    // settings: Rustrx's, which outlives every use here; prefix: where this
    // account's own keys go in it ("" for the first account, as always)
    RoomLists(QSettings *settings, const QString &prefix = QString(), QObject *parent = nullptr);

    RoomModel *rooms() const { return m_rooms; }
    RoomModel *people() const { return m_people; }
    RoomModel *favourites() const { return m_favourites; }
    RoomModel *all() const { return m_all; }
    RoomModel *spaces() const { return m_spaces; }
    RoomModel *targets() const;
    int unreadTotal() const { return m_totals.unread; }
    int unreadChats() const { return m_totals.chats; }
    // a room in unreadTotal counts only a floor of its unread messages
    // (the core's unread_floor): the total is one too, "20+"
    bool unreadFloor() const { return m_totals.floors > 0; }
    // the cover's count (Sharks' wish, 0.9.2): as unreadTotal, but a low
    // priority room counts its mentions only; the rows' badges stay
    int coverUnread() const { return m_totals.cover; }
    int coverChats() const { return m_totals.coverChats; }
    bool coverFloor() const { return m_totals.coverFloors > 0; }
    const QHash<QString, QVariantMap> &roomsById() const { return m_roomsById; }
    QVariantMap roomInfo(const QString &roomId) const;
    QVariantMap firstUnread() const;
    // every room firstUnread could give, in the same order
    QVariantList unreadRooms() const;
    QVariantList knockRequests() const;

    QString currentTab() const { return m_currentTab; }
    void setCurrentTab(const QString &kind);
    QString sortOrder() const;
    void setSortOrder(const QString &order);
    bool favsOnTop() const;
    void setFavsOnTop(bool on);
    bool lowLast() const;
    void setLowLast(bool on);
    bool hideMuted() const;
    void setHideMuted(bool on);
    bool unreadOnly() const;
    void setUnreadOnly(bool on);
    bool mentionsOnly() const;
    void setMentionsOnly(bool on);
    bool invitesOnly() const;
    void setInvitesOnly(bool on);
    bool lowOnly() const;
    void setLowOnly(bool on);
    QString roomFilter() const { return m_roomFilter; }
    void setRoomFilter(const QString &text);
    // the filter by space: a joined space's row key (its id, its uid in
    // the merged view), "" for none. Its rooms show and those of its
    // subspaces, all the way down, and invitations; the Spaces tab and the
    // unread counts are not filtered. A space that goes ends the filter.
    QString spaceFilter() const { return m_spaceFilter; }
    QString spaceFilterName() const;
    void setSpaceFilter(const QString &key);
    // the filter by tag: one of the user's own room tags (m.tag u.*, the
    // name without "u."; a row's `tags`), "" for none. Only the rooms that
    // carry it show, and invitations; it goes with the space filter and
    // the search. A tag no row carries any more ends the filter.
    QString tagFilter() const { return m_tagFilter; }
    void setTagFilter(const QString &tag);
    // every tag the rows carry, sorted as the names are
    QStringList tagNames() const { return m_tagNames; }
    // what the lists leave out (0.9.3 E7), kept per account under its
    // prefix: `spaceRooms`, spaces whose rooms (and their subspaces')
    // stay out of the lists; `spaces`, spaces out of the Spaces tab (and
    // their rooms out of the lists too); `tags`, tags whose rooms stay
    // out. A filter by that very space or tag shows them; invitations
    // always show; the unread counts count them as before.
    struct Hidden {
        QSet<QString> spaceRooms, spaces, tags;
        bool isEmpty() const { return spaceRooms.isEmpty() && spaces.isEmpty() && tags.isEmpty(); }
        bool operator==(const Hidden &o) const { return spaceRooms == o.spaceRooms && spaces == o.spaces && tags == o.tags; }
        bool operator!=(const Hidden &o) const { return !(*this == o); }
    };
    const Hidden &hidden() const { return m_hidden; }
    void setSpaceRoomsShown(const QString &roomId, bool shown);
    void setSpaceHidden(const QString &roomId, bool hidden);
    void setTagRoomsShown(const QString &tag, bool shown);
    // the merged view: each account's sets, by its key (rows carry `account`)
    void setHiddenOf(const QHash<int, Hidden> &all);
    // the row keys under a space: its children (`child_ids`) and the
    // spaces that name it as their parent, through every subspace joined
    static QSet<QString> spaceKeys(const QString &space, const QHash<QString, QVariantMap> &spaces);

    // the whole list at once (the merged view, tests): rows equal to the
    // last ones are kept as those; full: every tab sorted again, else only
    // the rows that changed are placed anew when the rest kept their order
    void setRooms(const QVariantList &rooms, bool full = false);
    // the same with each row's key beside it (mergeAccounts' uids)
    void setRooms(const QVariantList &rooms, const QVector<QString> &keys, bool full = false);
    // the core's `rooms` event: the order and only the new or changed rows
    // (docs/PROTOCOL.md, "Room list events"); RoomsResync: not applied, the
    // core is to send the whole list (`rooms_resync`); RoomsDropped: an old
    // event, or one after the resync was asked already
    enum Applied { RoomsApplied, RoomsDropped, RoomsResync };
    Applied applyRooms(const QVariantMap &ev);
    // the rows the last applied event changed, for perf: lines
    int lastChanged() const { return m_lastChanged; }
    // of the last update: the time in the handlers of its notification,
    // invitation and unread signals, and whether every tab was sorted anew
    qint64 lastSignalsUs() const { return m_lastSignalsUs; }
    bool lastFull() const { return m_lastFull; }
    // for the merged view (all accounts in one list): sorts, filters and
    // counts only; no notifications, no invitation bookkeeping, no settings
    // written but the tabs' own
    void setDisplayOnly(bool on) { m_displayOnly = on; }
    // every account's rooms in one list for the merged view, each tagged
    // with its account and a uid ("<account>/<room_id>"), in the core's
    // order (invitations first, then the last activity, then the uid)
    // cache: the merged rows of the last call per account and room id,
    // with their source and what the order reads; a source passed on
    // unchanged gives the same merged row; uids: each row's, beside it
    struct MergeRow {
        QVariant source, merged;
        QString uid;
        bool invited = false;
        qint64 ts = 0;
        quint32 seen = 0;
    };
    struct MergeCache {
        QHash<int, QHash<QString, MergeRow>> accounts;
        quint32 pass = 0;
    };
    // each account's requests to join (knockRequests), in account order,
    // each with its account's key as "account"
    static QVariantList knocksOfAccounts(const QList<QPair<int, QVariantList>> &accounts);
    static QVariantList mergeAccounts(const QList<QPair<int, QVariantList>> &accounts, MergeCache *cache = nullptr,
                                      QVector<QString> *uids = nullptr);
    // the last rooms as the lists hold them (unchanged rows as before)
    const QVariantList &lastRooms() const { return m_lastRooms; }
    // the core's `knock_requests` event
    void setKnockRequests(const QVariantMap &ev);
    // The inbox (0.9): what waits for the user personally, newest first:
    // the unread mentions (each row's "inbox", core/inbox.rs), the
    // invitations and the requests to join. An item: { kind ("mention",
    // "invite", "knock"), key, room_id, room_name, event_id, user_id,
    // name, preview, ts, is_dm, is_space }.
    QVariantList inbox() const { return m_inbox; }
    // the invitations among an inbox's items; this account's, for its line
    // in the account list (0.9.4 F25, the author's D19)
    static int inviteCount(const QVariantList &items);
    int invitations() const { return inviteCount(m_inbox); }
    // the same from rows and requests as given; a mention in `dismissed`
    // (by event id) is left out
    static QVariantList inboxItems(const QVariantList &rows, const QVariantList &knocks, const QSet<QString> &dismissed);
    // every account's inbox in one, each item with its account's key as
    // "account", newest first
    static QVariantList inboxOfAccounts(const QList<QPair<int, QVariantList>> &accounts);
    // a mention tapped in the inbox leaves it at once, read or not (a
    // jump past unread messages holds the receipt back), and stays out
    // until the core drops it; kept in the settings across a restart
    void dismissInbox(const QString &eventId);
    // logged out: the lists, requests and banners go (the unread totals in
    // clearUnread, which Rustrx calls after its own reset)
    void clear();
    void clearUnread();
    // shown again after another account: the tabs' settings, which all
    // accounts share, may have changed meanwhile
    void reloadSettings();

signals:
    void settingsChanged();
    void roomFilterChanged();
    void spaceFilterChanged();
    void tagFilterChanged();
    void tagNamesChanged();
    void unreadChanged();
    void knockRequestsChanged();
    void inboxChanged();
    // what is hidden changed (setSpaceRoomsShown and the like)
    void hiddenChanged();
    void newKnock(const QString &roomId, const QString &roomName, bool isSpace,
                  const QString &name, const QString &reason);
    // fresh: the room's newest message came with the count and is not
    // one's own, so the notification may show it; else it shows the count
    // and latestCame follows once that message is there
    void newMessages(const QString &roomId, const QString &roomName, int count, bool fresh);
    // the message a notification was posted without (the wait ran out, or
    // the newest was one's own) is now the room's newest
    void latestCame(const QString &roomId);
    // the server's own count of a room rose: the homeserver pushed a message
    // (UnifiedPush::notifyingSeen; ours, counted here, may be higher where
    // the server notifies nothing)
    void pushExpected();
    void roomRead(const QString &roomId);
    // known: the inviter shares a room with us
    void invited(const QString &roomId, const QString &roomName, const QString &inviter, bool direct, bool known);
    void inviteGone(const QString &roomId);

private:
    enum Tab { TabRooms, TabPeople, TabFavs, TabAll, TabSpaces, TabCount };
    // what the lists read of a row, once each time it comes or changes
    struct Row {
        QVariant row;
        QString id;
        int pos = -1;           // in the order
        quint32 seen = 0;       // the last update that had it
        bool invited = false, fav = false, low = false, dm = false, space = false, muted = false;
        bool shown = false;     // matches the filter
        bool hiddenSpace = false;   // a space hidden from the Spaces tab
        int badge = 0, notifications = 0, highlights = 0;
        int serverNotifications = 0;    // the server's count alone
        bool badgeFloor = false;    // the badge's number is a floor
        QString name;
        QStringList tags;       // the user's own tags (`tags`)
        uint tabs = 0;          // the tabs that hold it (1 << Tab)
    };
    // what a tab's order looks at, read from each row once instead of per comparison
    struct SortKey {
        bool invited;
        bool fav;
        bool low;
        int unread;
        QString name;
    };
    struct TabOrder {
        bool favsFirst = false, lowAtEnd = true, byUnread = false, byName = false, hideMuted = false;
        bool unreadOnly = false, mentionsOnly = false, invitesOnly = false, lowOnly = false;
    };
    // a tab's rows as its model has them: each one's key and sort key
    struct TabRows {
        QVector<QString> keys;
        QVector<SortKey> sort;
    };
    void readRow(Row &r) const;
    uint tabsOf(const Row &r) const;
    SortKey sortKey(const Row &r, const TabOrder &o) const;
    bool keyLess(const SortKey &a, const SortKey &b, const TabOrder &o) const;
    TabOrder tabOrder(const QString &kind) const;
    bool tabFlag(const char *key, bool def) const;
    void setTabFlag(const char *key, bool def, bool on);
    RoomModel *tabModel(int tab) const;
    // a new list in m_lastRooms / m_lastKeys, m_rows up to date: every tab
    // anew, or only the touched rows (old: each changed row as it was, an
    // empty id for a new one; gone: the rows no longer in the list)
    void distributeRooms();
    void placeTouched(const QVector<QString> &touched, const QVector<Row> &old, const QVector<Row> &gone);
    // the list as given, its order checked against the last: a full
    // distribute, or the touched rows placed
    void takeRows(const QVariantList &kept, const QVector<QString> &keys, const QVector<QString> &touched,
                  const QVector<Row> &old, bool inOrder, bool full);
    void notifyInvites();
    // the inbox anew from the rows and requests, inboxChanged when it differs
    void updateInbox();
    void updateTargets();
    void flushSignals();
    // a tab's ("rooms", "people", "favs", "all", "spaces") own setting; one
    // never set starts from the setting all tabs shared before
    QVariant tabValue(const QString &kind, const QString &key, const QVariant &fallback) const;
    void setTabValue(const QString &key, const QVariant &value);
    void sortRooms(QVariantList &rooms, const QString &kind) const;

    QSettings *m_settings;
    bool m_displayOnly = false;
    // this account's own keys: the invitations already notified
    QString m_invitesKey;
    QVariantList m_lastRooms;   // as the core sent them, for a new order
    QVector<QString> m_lastKeys; // their row keys
    // the same rows by row key, for the next event's compare
    QHash<QString, Row> m_rows;
    quint32 m_pass = 0;
    // the tabs as last placed (false: the next update sorts every tab)
    bool m_placed = false;
    TabOrder m_order[TabCount];
    TabRows m_tab[TabCount];
    mutable QScopedPointer<QCollator> m_collator;
    // the signals of an update, sent once every list holds it
    QVector<std::function<void()>> m_pendingSignals;
    qint64 m_lastSignalsUs = 0;
    bool m_lastFull = false;
    // the core's room list stream: the last event applied, and whether a
    // resync was asked since (once, until a full event comes)
    qint64 m_stream = 0;
    qint64 m_seq = 0;
    // logged out: the streams before are over (a late event is dropped)
    qint64 m_streamFloor = 0;
    bool m_resyncAsked = false;
    int m_lastChanged = 0;
    // the share targets, made and sorted only when read while no view shows them
    mutable bool m_targetsDirty = false;
    QString m_roomFilter;
    QString m_spaceFilter;
    QSet<QString> m_spaceKeys;
    QString m_tagFilter;
    QStringList m_tagNames;
    // the tags of every row anew; false when they are as they were
    bool updateTagNames();
    // spaceKeys of the filter's space over the rows as they are now
    QSet<QString> currentSpaceKeys() const;
    // hidden spaces and tags: the own sets (from the settings), the merged
    // view's per account, and the row keys under every hidden space
    Hidden m_hidden;
    QHash<int, Hidden> m_hiddenOf;
    QSet<QString> m_hiddenKeys;
    const Hidden &hiddenFor(int account) const;
    QSet<QString> currentHiddenKeys() const;
    void saveHidden();
    void hiddenMoved();
    QString m_currentTab = QStringLiteral("rooms");
    // the tabs' settings as read (QSettings per room update was a file
    // check each time); filled on first use, changed in setTabValue
    mutable QHash<QString, QVariant> m_tabCache;
    // the invitations already notified, as in the settings
    QStringList m_invitesNotified;
    // per room: { room_name, is_space, requests }
    QMap<QString, QVariantMap> m_knocks;
    QSet<QString> m_knocksNotified;
    QVariantList m_inbox;
    // the mentions tapped (dismissInbox), in the settings under m_inboxKey
    QSet<QString> m_inboxDismissed;
    QString m_inboxKey;
    // this account's prefix in the settings, for the hidden sets
    QString m_hiddenPrefix;
    // the unread and cover counts over the rows: floors, the rooms of
    // unread whose number is a floor
    struct Totals {
        int unread = 0, chats = 0, floors = 0;
        int cover = 0, coverChats = 0, coverFloors = 0;
        bool operator==(const Totals &o) const
        {
            return unread == o.unread && chats == o.chats && floors == o.floors
                && cover == o.cover && coverChats == o.coverChats && coverFloors == o.coverFloors;
        }
        bool operator!=(const Totals &o) const { return !(*this == o); }
    };
    Totals m_totals;
    // a row into the totals (sign 1) or out of them (-1); spaces and
    // invitations count nowhere
    static void countRow(const Row &r, Totals &t, int sign);
    // the totals as counted, unreadChanged once the lists hold them
    void commitTotals(const Totals &t);
    // a row's notifications: announced, read or still awaited
    void noteNotifications(const Row &r);
    QHash<QString, int> m_notificationCounts;
    // the server's counts: a rise is a message the homeserver pushed
    QHash<QString, int> m_serverCounts;
    void notePushExpected(const Row &r);
    // a room's newest message as last seen, and the rooms whose count rose
    // while it had not changed yet (the core sends the count and the newest
    // message apart: the notification would show the one before, often
    // one's own): told once it changes, or after kNotifyLatestWaitMs
    QHash<QString, QString> m_latestSeen;
    QHash<QString, QPair<QString, int>> m_awaitLatest;
    QTimer *m_awaitTimer = nullptr;
    // the rooms announced without their message: a voice message still
    // encrypted when the wait ran out showed one's own earlier message
    // (2026-12-17): the SDK skips an undecrypted event for the newest one
    // the room -> the newest message the notification was posted with
    // ("" none); told when a newest that is someone else's comes instead
    QHash<QString, QString> m_lateLatest;
    void announce(const QString &id, const QString &name, int n, const QString &latest, bool own);
    void flushAwaited();
    QHash<QString, QVariantMap> m_roomsById;
    RoomModel *m_rooms;
    RoomModel *m_people;
    RoomModel *m_favourites;
    RoomModel *m_all;
    RoomModel *m_spaces;
    RoomModel *m_targets;
};

#endif
