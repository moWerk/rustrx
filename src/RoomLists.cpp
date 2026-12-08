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
#include "RoomLists.h"
#include "Keys.h"
#include "RoomModel.h"

#include <QCollator>
#include <QDebug>
#include <QElapsedTimer>
#include <QScopedPointer>
#include <QSettings>
#include <QVector>
#include <algorithm>

static bool isInvited(const QVariantMap &room)
{
    return room.value("state").toString() == QLatin1String("invited");
}

// what a room adds to the cover's count: its badge, or for a low priority
// room its mentions alone (Sharks' wish, 0.9.2); a mention count is exact
static int coverCount(bool low, int badge, int highlights)
{
    return low ? highlights : badge;
}

// the number a room's badge stands for: notifications, else unread
// messages; a room marked unread by hand counts one (as the SDK counts it)
static int badgeCount(const QVariantMap &room)
{
    const int n = room.value("notifications").toInt();
    const int c = n > 0 ? n : room.value("unread").toInt();
    return c > 0 ? c : (room.value("marked_unread").toBool() ? 1 : 0);
}

// the badge's number is only a floor (the core counted short of our
// receipt): shown as "20+" (0.8.9); the notifications where it shows them
static bool badgeFloor(const QVariantMap &room)
{
    if (room.value("notifications").toInt() > 0)
        return room.value("notifications_floor").toBool();
    return room.value("unread").toInt() > 0 && room.value("unread_floor").toBool();
}

RoomLists::RoomLists(QSettings *settings, const QString &prefix, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_invitesKey(prefix + QLatin1String(Keys::kInvitesNotified))
    , m_inboxKey(prefix + QLatin1String(Keys::kInboxDismissed))
    , m_rooms(new RoomModel(this))
    , m_people(new RoomModel(this))
    , m_favourites(new RoomModel(this))
    , m_all(new RoomModel(this))
    , m_spaces(new RoomModel(this))
    , m_targets(new RoomModel(this))
{
    m_invitesNotified = m_settings->value(m_invitesKey).toStringList();
    m_inboxDismissed = QSet<QString>::fromList(m_settings->value(m_inboxKey).toStringList());
    m_hidden.spaceRooms = QSet<QString>::fromList(m_settings->value(prefix + QLatin1String(Keys::kHiddenSpaceRooms)).toStringList());
    m_hidden.spaces = QSet<QString>::fromList(m_settings->value(prefix + QLatin1String(Keys::kHiddenSpaces)).toStringList());
    m_hidden.tags = QSet<QString>::fromList(m_settings->value(prefix + QLatin1String(Keys::kHiddenTags)).toStringList());
    m_hiddenPrefix = prefix;
}

const RoomLists::Hidden &RoomLists::hiddenFor(int account) const
{
    static const Hidden none;
    if (!m_displayOnly)
        return m_hidden;
    const auto it = m_hiddenOf.constFind(account);
    return it == m_hiddenOf.constEnd() ? none : *it;
}

// the keys under every space whose rooms are hidden or that is hidden
// itself, through its subspaces, as the space filter finds them
QSet<QString> RoomLists::currentHiddenKeys() const
{
    QHash<QString, QVariantMap> spaces;
    QVector<QString> roots;
    for (auto it = m_rows.constBegin(); it != m_rows.constEnd(); ++it) {
        if (!it->space || it->invited)
            continue;
        const QVariantMap m = it->row.toMap();
        spaces.insert(it.key(), m);
        const Hidden &h = hiddenFor(m.value(QStringLiteral("account"), -1).toInt());
        if (h.spaceRooms.contains(it->id) || h.spaces.contains(it->id))
            roots.append(it.key());
    }
    QSet<QString> out;
    for (const QString &root : roots)
        out.unite(spaceKeys(root, spaces));
    return out;
}

void RoomLists::saveHidden()
{
    // an empty set leaves no key behind (QSettings writes @Invalid())
    const auto put = [this](const char *key, const QSet<QString> &set) {
        const QString k = m_hiddenPrefix + QLatin1String(key);
        if (set.isEmpty())
            m_settings->remove(k);
        else
            m_settings->setValue(k, QStringList(set.toList()));
    };
    put(Keys::kHiddenSpaceRooms, m_hidden.spaceRooms);
    put(Keys::kHiddenSpaces, m_hidden.spaces);
    put(Keys::kHiddenTags, m_hidden.tags);
}

void RoomLists::hiddenMoved()
{
    m_hiddenKeys = currentHiddenKeys();
    distributeRooms();
    emit hiddenChanged();
}

void RoomLists::setSpaceRoomsShown(const QString &roomId, bool shown)
{
    if (roomId.isEmpty() || shown == !m_hidden.spaceRooms.contains(roomId))
        return;
    if (shown)
        m_hidden.spaceRooms.remove(roomId);
    else
        m_hidden.spaceRooms.insert(roomId);
    saveHidden();
    hiddenMoved();
}

void RoomLists::setSpaceHidden(const QString &roomId, bool hidden)
{
    if (roomId.isEmpty() || hidden == m_hidden.spaces.contains(roomId))
        return;
    if (hidden)
        m_hidden.spaces.insert(roomId);
    else
        m_hidden.spaces.remove(roomId);
    // a hidden space is no filter to keep
    if (hidden && !m_spaceFilter.isEmpty() && m_rows.value(m_spaceFilter).id == roomId) {
        m_spaceFilter.clear();
        m_spaceKeys.clear();
        emit spaceFilterChanged();
    }
    saveHidden();
    hiddenMoved();
}

void RoomLists::setTagRoomsShown(const QString &tag, bool shown)
{
    if (tag.isEmpty() || shown == !m_hidden.tags.contains(tag))
        return;
    if (shown)
        m_hidden.tags.remove(tag);
    else
        m_hidden.tags.insert(tag);
    saveHidden();
    hiddenMoved();
}

void RoomLists::setHiddenOf(const QHash<int, Hidden> &all)
{
    if (all == m_hiddenOf)
        return;
    m_hiddenOf = all;
    hiddenMoved();
}

void RoomLists::reloadSettings()
{
    m_tabCache.clear();
    distributeRooms();
}

void RoomLists::setRoomFilter(const QString &text)
{
    const QString t = text.trimmed();
    if (t == m_roomFilter)
        return;
    m_roomFilter = t;
    emit roomFilterChanged();
    distributeRooms();
}

QString RoomLists::spaceFilterName() const
{
    return m_rows.value(m_spaceFilter).name;
}

void RoomLists::setSpaceFilter(const QString &key)
{
    if (key == m_spaceFilter)
        return;
    m_spaceFilter = m_rows.contains(key) ? key : QString();
    m_spaceKeys = currentSpaceKeys();
    emit spaceFilterChanged();
    distributeRooms();
}

void RoomLists::setTagFilter(const QString &tag)
{
    const QString t = m_tagNames.contains(tag) ? tag : QString();
    if (t == m_tagFilter)
        return;
    m_tagFilter = t;
    emit tagFilterChanged();
    distributeRooms();
}

bool RoomLists::updateTagNames()
{
    QSet<QString> all;
    for (auto it = m_rows.constBegin(); it != m_rows.constEnd(); ++it)
        for (const QString &t : it->tags)
            all.insert(t);
    QStringList names = all.toList();
    // only when a row's tags changed: a collator of its own (the tabs'
    // name order keeps its settings)
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(names.begin(), names.end(), [&collator](const QString &a, const QString &b) { return collator.compare(a, b) < 0; });
    if (names == m_tagNames)
        return false;
    m_tagNames = names;
    return true;
}

QSet<QString> RoomLists::spaceKeys(const QString &space, const QHash<QString, QVariantMap> &spaces)
{
    // the edges, by row key: a space to its children, and a parent to a
    // joined space that names it (as the SDK's space graph has them; a
    // room's own claim of a parent is not taken). A key ends in the room
    // id: what goes before it (the merged view's account) goes before the
    // ids it names too.
    QHash<QString, QStringList> below;
    for (auto it = spaces.constBegin(); it != spaces.constEnd(); ++it) {
        const QString id = it.value().value(QStringLiteral("room_id")).toString();
        const QString prefix = it.key().left(it.key().size() - id.size());
        for (const QVariant &c : it.value().value(QStringLiteral("child_ids")).toList())
            below[it.key()].append(prefix + c.toString());
        for (const QVariant &p : it.value().value(QStringLiteral("parents")).toList()) {
            const QString parent = prefix + p.toString();
            if (spaces.contains(parent))
                below[parent].append(it.key());
        }
    }
    // down from the space; each key once, so a loop ends
    QSet<QString> out;
    QVector<QString> todo{ space };
    while (!todo.isEmpty()) {
        const QString k = todo.takeLast();
        for (const QString &c : below.value(k)) {
            if (c == space || out.contains(c))
                continue;
            out.insert(c);
            todo.append(c);
        }
    }
    return out;
}

QSet<QString> RoomLists::currentSpaceKeys() const
{
    if (m_spaceFilter.isEmpty())
        return QSet<QString>();
    QHash<QString, QVariantMap> spaces;
    for (auto it = m_rows.constBegin(); it != m_rows.constEnd(); ++it)
        if (it->space && !it->invited)
            spaces.insert(it.key(), it->row.toMap());
    return spaceKeys(m_spaceFilter, spaces);
}

QVariant RoomLists::tabValue(const QString &kind, const QString &key, const QVariant &fallback) const
{
    const QString own = QString::fromLatin1(Keys::kTabs) + QLatin1Char('/') + kind + QLatin1Char('/') + key;
    const auto cached = m_tabCache.constFind(own);
    if (cached != m_tabCache.constEnd())
        return *cached;
    const QVariant v = m_settings->contains(own) ? m_settings->value(own) : m_settings->value(key, fallback);
    m_tabCache.insert(own, v);
    return v;
}

void RoomLists::setTabValue(const QString &key, const QVariant &value)
{
    const QString own = QString::fromLatin1(Keys::kTabs) + QLatin1Char('/') + m_currentTab + QLatin1Char('/') + key;
    m_settings->setValue(own, value);
    m_tabCache.insert(own, value);
    emit settingsChanged();
    distributeRooms();
}

void RoomLists::setCurrentTab(const QString &kind)
{
    if (kind.isEmpty() || kind == m_currentTab)
        return;
    m_currentTab = kind;
    emit settingsChanged();
}

QString RoomLists::sortOrder() const
{
    return tabValue(m_currentTab, QLatin1String(Keys::kSortOrder), QLatin1String(Keys::kSortOrderDefault)).toString();
}

void RoomLists::setSortOrder(const QString &order)
{
    if (order != sortOrder())
        setTabValue(QLatin1String(Keys::kSortOrder), order);
}

bool RoomLists::favsOnTop() const
{
    return tabValue(m_currentTab, QLatin1String(Keys::kFavsOnTop), Keys::kFavsOnTopDefault).toBool();
}

void RoomLists::setFavsOnTop(bool on)
{
    if (on != favsOnTop())
        setTabValue(QLatin1String(Keys::kFavsOnTop), on);
}

bool RoomLists::hideMuted() const
{
    return tabValue(m_currentTab, QLatin1String(Keys::kHideMuted), Keys::kHideMutedDefault).toBool();
}

void RoomLists::setHideMuted(bool on)
{
    if (on != hideMuted())
        setTabValue(QLatin1String(Keys::kHideMuted), on);
}

bool RoomLists::unreadOnly() const
{
    return tabValue(m_currentTab, QLatin1String(Keys::kUnreadOnly), Keys::kUnreadOnlyDefault).toBool();
}

void RoomLists::setUnreadOnly(bool on)
{
    if (on != unreadOnly())
        setTabValue(QLatin1String(Keys::kUnreadOnly), on);
}

bool RoomLists::mentionsOnly() const
{
    return tabValue(m_currentTab, QLatin1String(Keys::kMentionsOnly), Keys::kMentionsOnlyDefault).toBool();
}

void RoomLists::setMentionsOnly(bool on)
{
    if (on != mentionsOnly())
        setTabValue(QLatin1String(Keys::kMentionsOnly), on);
}

bool RoomLists::invitesOnly() const
{
    return tabValue(m_currentTab, QLatin1String(Keys::kInvitesOnly), Keys::kInvitesOnlyDefault).toBool();
}

void RoomLists::setInvitesOnly(bool on)
{
    if (on != invitesOnly())
        setTabValue(QLatin1String(Keys::kInvitesOnly), on);
}

bool RoomLists::lowOnly() const
{
    return tabValue(m_currentTab, QLatin1String(Keys::kLowOnly), Keys::kLowOnlyDefault).toBool();
}

void RoomLists::setLowOnly(bool on)
{
    if (on != lowOnly())
        setTabValue(QLatin1String(Keys::kLowOnly), on);
}

bool RoomLists::lowLast() const
{
    return tabValue(m_currentTab, QLatin1String(Keys::kLowLast), Keys::kLowLastDefault).toBool();
}

void RoomLists::setLowLast(bool on)
{
    if (on != lowLast())
        setTabValue(QLatin1String(Keys::kLowLast), on);
}

RoomLists::TabOrder RoomLists::tabOrder(const QString &kind) const
{
    TabOrder o;
    const QString order = tabValue(kind, QLatin1String(Keys::kSortOrder), QLatin1String(Keys::kSortOrderDefault)).toString();
    o.favsFirst = tabValue(kind, QLatin1String(Keys::kFavsOnTop), Keys::kFavsOnTopDefault).toBool();
    o.lowAtEnd = tabValue(kind, QLatin1String(Keys::kLowLast), Keys::kLowLastDefault).toBool();
    o.byUnread = order == QLatin1String("unread");
    o.byName = order == QLatin1String("name");
    // "Hide muted" is each tab's own
    o.hideMuted = tabValue(kind, QLatin1String(Keys::kHideMuted), Keys::kHideMutedDefault).toBool();
    // "Unread" and "Mentions" too
    o.unreadOnly = tabValue(kind, QLatin1String(Keys::kUnreadOnly), Keys::kUnreadOnlyDefault).toBool();
    o.mentionsOnly = tabValue(kind, QLatin1String(Keys::kMentionsOnly), Keys::kMentionsOnlyDefault).toBool();
    // "Invites" and "Low priority" too
    o.invitesOnly = tabValue(kind, QLatin1String(Keys::kInvitesOnly), Keys::kInvitesOnlyDefault).toBool();
    o.lowOnly = tabValue(kind, QLatin1String(Keys::kLowOnly), Keys::kLowOnlyDefault).toBool();
    // made only for the order by name (a QCollator per sort, used or not)
    if (o.byName && !m_collator)
        m_collator.reset(new QCollator);
    return o;
}

RoomLists::SortKey RoomLists::sortKey(const Row &r, const TabOrder &o) const
{
    return { r.invited, o.favsFirst && r.fav, o.lowAtEnd && r.low, o.byUnread ? r.badge : 0,
             o.byName ? r.name : QString() };
}

bool RoomLists::keyLess(const SortKey &a, const SortKey &b, const TabOrder &o) const
{
    if (a.invited != b.invited)
        return a.invited;
    if (a.fav != b.fav)
        return a.fav;
    if (a.low != b.low)
        return b.low;
    // the most unread on top; equal counts keep the activity order
    if (o.byUnread)
        return a.unread > b.unread;
    if (o.byName)
        return m_collator->compare(a.name, b.name) < 0;
    return false;
}

void RoomLists::readRow(Row &r) const
{
    const QVariantMap m = r.row.toMap();
    r.id = m.value(QStringLiteral("room_id")).toString();
    r.invited = isInvited(m);
    r.fav = m.value(QStringLiteral("is_fav")).toBool();
    r.low = m.value(QStringLiteral("is_low")).toBool();
    r.dm = m.value(QStringLiteral("is_dm")).toBool();
    r.space = m.value(QStringLiteral("is_space")).toBool();
    r.muted = m.value(QStringLiteral("muted")).toBool();
    r.notifications = m.value(QStringLiteral("notifications")).toInt();
    r.serverNotifications = m.value(QStringLiteral("server_notifications")).toInt();
    // the same number the row badge shows
    r.badge = badgeCount(m);
    r.badgeFloor = badgeFloor(m);
    r.highlights = m.value(QStringLiteral("highlights")).toInt();
    r.name = m.value(QStringLiteral("name")).toString();
    r.tags = m.value(QStringLiteral("tags")).toStringList();
    // the search in the filter menu: only rooms whose name or address
    // contains it (the unread counts still count every room)
    r.shown = m_roomFilter.isEmpty() || r.name.contains(m_roomFilter, Qt::CaseInsensitive)
            || m.value(QStringLiteral("alias")).toString().contains(m_roomFilter, Qt::CaseInsensitive);
    // the filter by space (its row keys: the uid in the merged view);
    // invitations always show, as with "Hide muted"
    if (r.shown && !m_spaceFilter.isEmpty() && !r.invited) {
        const QString uid = m.value(QStringLiteral("uid")).toString();
        r.shown = m_spaceKeys.contains(uid.isEmpty() ? r.id : uid);
    }
    // the filter by tag, the same way
    if (r.shown && !m_tagFilter.isEmpty() && !r.invited)
        r.shown = r.tags.contains(m_tagFilter);
    // hidden spaces and tags: out unless filtered by that space or tag
    // (any filter by space or tag is that choice); invitations show
    const Hidden &h = hiddenFor(m.value(QStringLiteral("account"), -1).toInt());
    r.hiddenSpace = r.space && h.spaces.contains(r.id);
    if (r.shown && !r.invited && !r.space && m_spaceFilter.isEmpty() && m_tagFilter.isEmpty()) {
        const QString uid = m.value(QStringLiteral("uid")).toString();
        if (m_hiddenKeys.contains(uid.isEmpty() ? r.id : uid))
            r.shown = false;
        for (int i = 0; r.shown && i < r.tags.size(); ++i)
            r.shown = !h.tags.contains(r.tags.at(i));
    }
}

uint RoomLists::tabsOf(const Row &r) const
{
    // a joined space goes to the spaces only (an invitation to one stays
    // with the invitations)
    if (r.space && !r.invited)
        return r.hiddenSpace ? 0u : 1u << TabSpaces;
    if (!r.shown)
        return 0;
    // "Hide muted", "Unread", "Mentions" and "Low priority" in the filter
    // menu, as the tab has them (invitations always show); "Invites"
    // shows the invitations alone, whatever else is on
    const auto hidden = [&r](const TabOrder &o) {
        if (o.invitesOnly)
            return !r.invited;
        if (r.invited)
            return false;
        return (r.muted && o.hideMuted) || (o.unreadOnly && r.badge == 0) || (o.mentionsOnly && r.highlights == 0)
                || (o.lowOnly && !r.low);
    };
    uint tabs = 0;
    if (r.dm) {
        if (!hidden(m_order[TabPeople]))
            tabs |= 1u << TabPeople;
    } else if (!hidden(m_order[TabRooms])) {
        tabs |= 1u << TabRooms;
    }
    // the one list keeps the core's order (by activity) across rooms and
    // people; joining the two lists would put every room first
    if (!hidden(m_order[TabAll]))
        tabs |= 1u << TabAll;
    // the Favs tab mixes rooms and people, by activity, no sections
    if (r.fav && !r.invited && !hidden(m_order[TabFavs]))
        tabs |= 1u << TabFavs;
    return tabs;
}

RoomModel *RoomLists::tabModel(int tab) const
{
    switch (tab) {
    case TabRooms: return m_rooms;
    case TabPeople: return m_people;
    case TabFavs: return m_favourites;
    case TabAll: return m_all;
    default: return m_spaces;
    }
}

// The core sends the rooms by activity. Invitations stay on top; then, if
// switched on, favourites first and low priority rooms last; within that,
// the most unread first or by name, else the activity order stays (the sort
// is stable).
void RoomLists::sortRooms(QVariantList &rooms, const QString &kind) const
{
    const TabOrder o = tabOrder(kind);
    QVector<SortKey> keys;
    keys.reserve(rooms.size());
    for (const QVariant &v : rooms) {
        Row r;
        r.row = v;
        readRow(r);
        keys.append(sortKey(r, o));
    }
    QVector<int> index(rooms.size());
    for (int i = 0; i < index.size(); ++i)
        index[i] = i;
    std::stable_sort(index.begin(), index.end(), [&](int ia, int ib) { return keyLess(keys.at(ia), keys.at(ib), o); });
    QVariantList sorted;
    sorted.reserve(rooms.size());
    for (int i : index)
        sorted.append(rooms.at(i));
    rooms.swap(sorted);
}

QVariantList RoomLists::knockRequests() const
{
    QVariantList out;
    for (auto it = m_knocks.constBegin(); it != m_knocks.constEnd(); ++it) {
        for (const QVariant &v : it.value().value("requests").toList()) {
            QVariantMap r = v.toMap();
            r.insert("room_id", it.key());
            r.insert("room_name", it.value().value("room_name"));
            r.insert("is_space", it.value().value("is_space"));
            out << r;
        }
    }
    return out;
}

QVariantList RoomLists::knocksOfAccounts(const QList<QPair<int, QVariantList>> &accounts)
{
    QVariantList out;
    for (const auto &a : accounts) {
        for (const QVariant &v : a.second) {
            QVariantMap r = v.toMap();
            r.insert(QStringLiteral("account"), a.first);
            out << r;
        }
    }
    return out;
}

void RoomLists::setKnockRequests(const QVariantMap &ev)
{
    const QString roomId = ev.value("room_id").toString();
    const QVariantList requests = ev.value("requests").toList();
    if (requests.isEmpty())
        m_knocks.remove(roomId);
    else
        m_knocks.insert(roomId, ev);
    for (const QVariant &v : requests) {
        const QVariantMap r = v.toMap();
        const QString id = r.value("event_id").toString();
        if (r.value("seen").toBool() || m_knocksNotified.contains(id))
            continue;
        m_knocksNotified.insert(id);
        emit newKnock(roomId, ev.value("room_name").toString(), ev.value("is_space").toBool(),
                      r.value("name").toString(), r.value("reason").toString());
    }
    emit knockRequestsChanged();
    updateInbox();
}

// newest first; one without a time (an invitation the server sent none
// with) on top, as invitations top the lists
static bool inboxNewer(const QVariant &a, const QVariant &b)
{
    const qint64 ta = a.toMap().value(QStringLiteral("ts")).toLongLong();
    const qint64 tb = b.toMap().value(QStringLiteral("ts")).toLongLong();
    if ((ta <= 0) != (tb <= 0))
        return ta <= 0;
    return ta > tb;
}

QVariantList RoomLists::inboxItems(const QVariantList &rows, const QVariantList &knocks, const QSet<QString> &dismissed)
{
    QVariantList out;
    for (const QVariant &v : rows) {
        const QVariantMap m = v.toMap();
        const QString roomId = m.value(QStringLiteral("room_id")).toString();
        const QVariant roomName = m.value(QStringLiteral("name"));
        const bool dm = m.value(QStringLiteral("is_dm")).toBool(), space = m.value(QStringLiteral("is_space")).toBool();
        if (isInvited(m)) {
            out << QVariantMap { { "kind", "invite" }, { "key", QStringLiteral("invite/") + roomId },
                                 { "room_id", roomId }, { "room_name", roomName }, { "event_id", QString() },
                                 { "user_id", QString() }, { "name", m.value(QStringLiteral("inviter")).toString() },
                                 { "preview", QString() }, { "ts", m.value(QStringLiteral("ts")).toLongLong() },
                                 { "is_dm", dm }, { "is_space", space },
                                 { "reason", m.value(QStringLiteral("invite_reason")).toString() } };
            continue;
        }
        for (const QVariant &e : m.value(QStringLiteral("inbox")).toList()) {
            const QVariantMap mention = e.toMap();
            const QString id = mention.value(QStringLiteral("event_id")).toString();
            if (id.isEmpty() || dismissed.contains(id))
                continue;
            const QString sender = mention.value(QStringLiteral("sender")).toString();
            const QString name = mention.value(QStringLiteral("name")).toString();
            out << QVariantMap { { "kind", "mention" }, { "key", QStringLiteral("mention/") + id },
                                 { "room_id", roomId }, { "room_name", roomName }, { "event_id", id },
                                 { "user_id", sender }, { "name", name.isEmpty() ? sender : name },
                                 { "preview", mention.value(QStringLiteral("preview")).toString() },
                                 { "ts", mention.value(QStringLiteral("ts")).toLongLong() },
                                 { "is_dm", dm }, { "is_space", space } };
        }
    }
    for (const QVariant &v : knocks) {
        const QVariantMap k = v.toMap();
        const QString roomId = k.value(QStringLiteral("room_id")).toString();
        const QString user = k.value(QStringLiteral("user_id")).toString();
        const QString name = k.value(QStringLiteral("name")).toString();
        out << QVariantMap { { "kind", "knock" }, { "key", QStringLiteral("knock/") + roomId + QLatin1Char('/') + user },
                             { "room_id", roomId }, { "room_name", k.value(QStringLiteral("room_name")) },
                             { "event_id", k.value(QStringLiteral("event_id")).toString() }, { "user_id", user },
                             { "name", name.isEmpty() ? user : name },
                             { "preview", k.value(QStringLiteral("reason")).toString() },
                             { "ts", k.value(QStringLiteral("ts")).toLongLong() },
                             { "is_dm", false }, { "is_space", k.value(QStringLiteral("is_space")).toBool() } };
    }
    std::stable_sort(out.begin(), out.end(), inboxNewer);
    return out;
}

QVariantList RoomLists::inboxOfAccounts(const QList<QPair<int, QVariantList>> &accounts)
{
    QVariantList out;
    for (const auto &a : accounts) {
        for (const QVariant &v : a.second) {
            QVariantMap item = v.toMap();
            item.insert(QStringLiteral("account"), a.first);
            out << item;
        }
    }
    std::stable_sort(out.begin(), out.end(), inboxNewer);
    return out;
}

void RoomLists::dismissInbox(const QString &eventId)
{
    if (eventId.isEmpty() || m_inboxDismissed.contains(eventId))
        return;
    m_inboxDismissed.insert(eventId);
    m_settings->setValue(m_inboxKey, QStringList(m_inboxDismissed.toList()));
    updateInbox();
}

void RoomLists::updateInbox()
{
    if (m_displayOnly)
        return;
    const QVariantList all = inboxItems(m_lastRooms, knockRequests(), QSet<QString>());
    QVariantList items;
    QSet<QString> listed;
    for (const QVariant &v : all) {
        const QVariantMap item = v.toMap();
        const QString id = item.value(QStringLiteral("event_id")).toString();
        if (item.value(QStringLiteral("kind")).toString() == QLatin1String("mention")) {
            listed.insert(id);
            if (m_inboxDismissed.contains(id))
                continue;
        }
        items << v;
    }
    // a tapped mention the core no longer lists (read, or gone) is
    // forgotten; only once the lists hold the core's rows
    if (m_placed && !m_inboxDismissed.isEmpty()) {
        QSet<QString> kept = m_inboxDismissed;
        kept.intersect(listed);
        if (kept != m_inboxDismissed) {
            m_inboxDismissed = kept;
            if (kept.isEmpty())
                m_settings->remove(m_inboxKey);
            else
                m_settings->setValue(m_inboxKey, QStringList(kept.toList()));
        }
    }
    if (items != m_inbox) {
        m_inbox = items;
        emit inboxChanged();
    }
}

RoomModel *RoomLists::targets() const
{
    // made and sorted when something reads it (the room pickers): joined
    // rooms and people, no spaces, in the core's order
    if (m_targetsDirty) {
        m_targetsDirty = false;
        QVariantList rows;
        for (const QString &key : m_lastKeys) {
            const Row &r = m_rows.value(key);
            if (!r.invited && !r.space)
                rows.append(r.row);
        }
        sortRooms(rows, QStringLiteral("rooms"));
        m_targets->setRooms(rows);
    }
    return m_targets;
}

QVariantMap RoomLists::roomInfo(const QString &roomId) const
{
    return m_roomsById.value(roomId);
}

QVariantList RoomLists::unreadRooms() const
{
    QVariantList out;
    for (const QVariant &v : m_lastRooms) {
        const QVariantMap r = v.toMap();
        if (!isInvited(r) && !r.value("is_space").toBool() && badgeCount(r) > 0)
            out << r;
    }
    return out;
}

QVariantMap RoomLists::firstUnread() const
{
    // the core sends the rooms by activity; take the first with something
    // unread, a room or a person, whatever the tabs' filters (the rooms the
    // cover counts: a low priority one only with a mention); a merged row
    // carries its account
    for (const QVariant &v : m_lastRooms) {
        const QVariantMap r = v.toMap();
        if (!isInvited(r) && !r.value("is_space").toBool()
                && coverCount(r.value("is_low").toBool(), badgeCount(r), r.value("highlights").toInt()) > 0)
            return r;
    }
    return QVariantMap();
}

// as RoomModel's: the uid in the merged view, the room id otherwise
static QString rowKey(const QVariant &v)
{
    const QVariantMap room = v.toMap();
    const QString uid = room.value(QStringLiteral("uid")).toString();
    return uid.isEmpty() ? room.value(QStringLiteral("room_id")).toString() : uid;
}

// how many changed rows are still placed one by one; more and every tab is
// sorted anew (cheaper then)
static int touchedMax(int rows)
{
    return qMax(16, rows / 4);
}

void RoomLists::setRooms(const QVariantList &rooms, bool full)
{
    QVector<QString> keys;
    keys.reserve(rooms.size());
    for (const QVariant &v : rooms)
        keys.append(rowKey(v));
    setRooms(rooms, keys, full);
}

void RoomLists::setRooms(const QVariantList &rooms, const QVector<QString> &given, bool full)
{
    // A row equal to the last one is passed on as the last one: every list
    // then compares it by pointer (one deep compare here instead of one in
    // each model, the fresh parse shares nothing).
    const quint32 pass = ++m_pass;
    QVariantList kept;
    kept.reserve(rooms.size());
    QVector<QString> keys;
    keys.reserve(rooms.size());
    QVector<QString> touched;
    QVector<Row> old;
    bool inOrder = true;
    int lastPos = -1;
    for (int i = 0; i < rooms.size(); ++i) {
        const QVariant &v = rooms.at(i);
        const QString &key = given.at(i);
        auto it = m_rows.find(key);
        if (it == m_rows.end()) {
            Row r;
            r.row = v;
            it = m_rows.insert(key, r);
            touched.append(key);
            old.append(Row());
        } else if (it->seen == pass) {
            // twice in one list: no order to keep
            inOrder = false;
        } else if (!(it->row == v)) {
            touched.append(key);
            old.append(*it);
            it->row = v;
        } else {
            if (it->pos < lastPos)
                inOrder = false;
            lastPos = it->pos;
        }
        it->pos = i;
        it->seen = pass;
        kept.append(it->row);
        keys.append(key);
    }
    takeRows(kept, keys, touched, old, inOrder, full);
}

// Every stream starts full; its next events have to follow one by one
// (`seq`), and each room in `order` has to be known, else nothing is
// applied and the whole list is asked for again. Rows not sent keep their
// QVariant, so the models and the merged view compare them by pointer; a
// full event's rows are compared once here, as setRooms does (room ids
// stay the same across streams, a resync rebinds nothing unchanged).
RoomLists::Applied RoomLists::applyRooms(const QVariantMap &ev)
{
    const qint64 stream = ev.value(QStringLiteral("stream")).toLongLong();
    const qint64 seq = ev.value(QStringLiteral("seq")).toLongLong();
    const bool full = ev.value(QStringLiteral("full")).toBool();
    const QVariantMap items = ev.value(QStringLiteral("items")).toMap();
    const QVariantList order = ev.value(QStringLiteral("order")).toList();
    if ((m_stream != 0 && stream < m_stream) || stream < m_streamFloor)
        return RoomsDropped;
    const auto resync = [this](const QString &why) {
        if (m_resyncAsked)
            return RoomsDropped;
        qInfo().noquote() << "rooms:" << why << ", all again";
        m_resyncAsked = true;
        return RoomsResync;
    };
    if (!full && (stream != m_stream || seq != m_seq + 1))
        return resync(QStringLiteral("stream %1 event %2 after %3 %4").arg(stream).arg(seq).arg(m_stream).arg(m_seq));
    for (const QVariant &v : order) {
        const QString id = v.toString();
        if (!items.contains(id) && !m_rows.contains(id))
            return resync(QStringLiteral("an unknown room ") + id);
    }
    const quint32 pass = ++m_pass;
    QVariantList kept;
    kept.reserve(order.size());
    QVector<QString> keys;
    keys.reserve(order.size());
    QVector<QString> touched;
    QVector<Row> old;
    bool inOrder = true;
    int lastPos = -1;
    for (int i = 0; i < order.size(); ++i) {
        const QString id = order.at(i).toString();
        const auto sent = items.constFind(id);
        auto it = m_rows.find(id);
        if (it == m_rows.end()) {
            Row r;
            r.row = *sent;
            it = m_rows.insert(id, r);
            touched.append(id);
            old.append(Row());
        } else if (it->seen == pass) {
            inOrder = false;
        } else if (sent != items.constEnd() && !(it->row == *sent)) {
            touched.append(id);
            old.append(*it);
            it->row = *sent;
        } else {
            if (it->pos < lastPos)
                inOrder = false;
            lastPos = it->pos;
        }
        it->pos = i;
        it->seen = pass;
        kept.append(it->row);
        keys.append(id);
    }
    m_stream = stream;
    m_seq = seq;
    if (full)
        m_resyncAsked = false;
    m_lastChanged = touched.size();
    takeRows(kept, keys, touched, old, inOrder, full);
    return RoomsApplied;
}

void RoomLists::takeRows(const QVariantList &kept, const QVector<QString> &keys, const QVector<QString> &touched,
                         const QVector<Row> &old, bool inOrder, bool full)
{
    // the rows no longer in the list
    QVector<Row> gone;
    if (!inOrder || m_rows.size() != keys.size()) {
        for (auto it = m_rows.begin(); it != m_rows.end();) {
            if (it->seen != m_pass) {
                gone.append(*it);
                it = m_rows.erase(it);
            } else {
                ++it;
            }
        }
    }
    m_lastRooms = kept;
    m_lastKeys = keys;
    for (int i = 0; i < touched.size(); ++i)
        readRow(m_rows[touched.at(i)]);
    // the filter's space: gone (left), the filter ends; a space that came,
    // went or changed may change its rooms, and then every row is read anew
    // (the touched ones were read with the keys before)
    bool spacesMoved = false;
    bool spaceTouched = false;
    for (const Row &r : gone)
        spaceTouched = spaceTouched || r.space;
    for (int i = 0; i < touched.size() && !spaceTouched; ++i)
        spaceTouched = old.at(i).space || m_rows.value(touched.at(i)).space;
    if (!m_spaceFilter.isEmpty()) {
        if (!m_rows.contains(m_spaceFilter)) {
            m_spaceFilter.clear();
            m_spaceKeys.clear();
            spacesMoved = true;
            m_pendingSignals.append([this]() { emit spaceFilterChanged(); });
        } else if (spaceTouched) {
            const QSet<QString> now = currentSpaceKeys();
            if (now != m_spaceKeys) {
                m_spaceKeys = now;
                spacesMoved = true;
            }
        }
    }
    // the rooms under hidden spaces, the same way (nothing to look at
    // while nothing is hidden)
    if (spaceTouched && (!m_hiddenKeys.isEmpty() || !m_hidden.isEmpty() || !m_hiddenOf.isEmpty())) {
        const QSet<QString> now = currentHiddenKeys();
        if (now != m_hiddenKeys) {
            m_hiddenKeys = now;
            spacesMoved = true;
        }
    }
    // the tags: a row that came, went or changed its own may change the
    // names offered; the filter's tag on no row any more ends the filter
    bool tagsMoved = false;
    for (const Row &r : gone)
        tagsMoved = tagsMoved || !r.tags.isEmpty();
    for (int i = 0; i < touched.size() && !tagsMoved; ++i)
        tagsMoved = old.at(i).tags != m_rows.value(touched.at(i)).tags;
    if (tagsMoved && updateTagNames()) {
        m_pendingSignals.append([this]() { emit tagNamesChanged(); });
        if (!m_tagFilter.isEmpty() && !m_tagNames.contains(m_tagFilter)) {
            m_tagFilter.clear();
            spacesMoved = true;
            m_pendingSignals.append([this]() { emit tagFilterChanged(); });
        }
    }
    m_lastFull = full || !inOrder || !m_placed || spacesMoved || touched.size() + gone.size() > touchedMax(keys.size());
    if (m_lastFull)
        distributeRooms();
    else if (!touched.isEmpty() || !gone.isEmpty())
        placeTouched(touched, old, gone);
    else
        flushSignals();
}

QVariantList RoomLists::mergeAccounts(const QList<QPair<int, QVariantList>> &accounts, MergeCache *cache,
                                      QVector<QString> *uids)
{
    MergeCache own;
    if (!cache)
        cache = &own;
    const quint32 pass = ++cache->pass;
    struct Key {
        bool invited;
        qint64 ts;
        QString uid;
        QVariant row;
    };
    QVector<Key> keys;
    QSet<int> shown;
    for (const auto &account : accounts) {
        shown.insert(account.first);
        QHash<QString, MergeRow> &rows = cache->accounts[account.first];
        const QString prefix = QString::number(account.first) + QLatin1Char('/');
        int seen = 0;
        for (const QVariant &v : account.second) {
            const QVariantMap source = v.toMap();
            const QString id = source.value(QStringLiteral("room_id")).toString();
            MergeRow &m = rows[id];
            // the row of the last call when its source is the same (RoomLists
            // passes unchanged rows on as they were: a pointer compare)
            if (m.seen == 0 || !(m.source == v)) {
                QVariantMap r = source;
                m.uid = prefix + id;
                r.insert(QStringLiteral("account"), account.first);
                r.insert(QStringLiteral("uid"), m.uid);
                m.source = v;
                m.merged = r;
                m.invited = isInvited(source);
                m.ts = source.value(QStringLiteral("ts")).toLongLong();
            }
            if (m.seen != pass)
                ++seen;
            m.seen = pass;
            keys.append({ m.invited, m.ts, m.uid, m.merged });
        }
        if (seen != rows.size()) {
            for (auto it = rows.begin(); it != rows.end();) {
                if (it->seen == pass)
                    ++it;
                else
                    it = rows.erase(it);
            }
        }
    }
    for (auto it = cache->accounts.begin(); it != cache->accounts.end();) {
        if (shown.contains(it.key()))
            ++it;
        else
            it = cache->accounts.erase(it);
    }
    // the core's own order (serialize.rs sorted_rooms), across accounts
    QVector<int> index(keys.size());
    for (int i = 0; i < index.size(); ++i)
        index[i] = i;
    std::stable_sort(index.begin(), index.end(), [&](int ia, int ib) {
        const Key &a = keys.at(ia), &b = keys.at(ib);
        if (a.invited != b.invited)
            return a.invited;
        if (a.ts != b.ts)
            return a.ts > b.ts;
        return a.uid < b.uid;
    });
    QVariantList sorted;
    sorted.reserve(keys.size());
    if (uids) {
        uids->clear();
        uids->reserve(keys.size());
    }
    for (int i : index) {
        sorted.append(keys.at(i).row);
        if (uids)
            uids->append(keys.at(i).uid);
    }
    return sorted;
}

// the room's notifications while running: it gained some (count: the
// room's own, not a sum of ours); the open room too, as Rustrx may be on the
// cover (Service.qml leaves out the room in front); read elsewhere, its
// notification goes. Sent once every list holds the update.
void RoomLists::distributeRooms()
{
    for (int t = 0; t < TabCount; ++t) {
        static const char *kinds[] = { "rooms", "people", "favs", "all", "spaces" };
        m_order[t] = tabOrder(QLatin1String(kinds[t]));
    }
    QVector<int> members[TabCount];
    int unread = 0, chats = 0, floors = 0;
    int cover = 0, coverChats = 0, coverFloors = 0;
    m_roomsById.clear();
    for (int i = 0; i < m_lastKeys.size(); ++i) {
        Row &r = m_rows[m_lastKeys.at(i)];
        readRow(r);
        // no copies: the rows go on as they came (the section is a role);
        // the merged list has none, roomInfo is the accounts' own
        if (!m_displayOnly)
            m_roomsById.insert(r.id, r.row.toMap());
        r.tabs = tabsOf(r);
        for (int t = 0; t < TabCount; ++t)
            if (r.tabs & (1u << t))
                members[t].append(i);
        if (r.space && !r.invited)
            continue;
        if (!r.invited && r.badge > 0) {
            unread += r.badge;
            ++chats;
            floors += r.badgeFloor;
        }
        if (!r.invited) {
            const int c = coverCount(r.low, r.badge, r.highlights);
            if (c > 0) {
                cover += c;
                ++coverChats;
                coverFloors += !r.low && r.badgeFloor;
            }
        }
        if (m_displayOnly)
            continue;
        const int before = m_notificationCounts.value(r.id, -1);
        const QString id = r.id, name = r.name;
        const int n = r.notifications;
        const QString latest = r.row.toMap().value(QStringLiteral("latest_event_id")).toString();
        if (before >= 0 && n > before)
            announce(id, name, n, latest);
        else if (before > 0 && n == 0)
            m_pendingSignals.append([this, id]() { emit roomRead(id); });
        else if (m_awaitLatest.contains(id) && latest != m_latestSeen.value(id))
            announce(id, name, n, latest);
        m_notificationCounts.insert(id, n);
        m_latestSeen.insert(id, latest);
        notePushExpected(r);
    }
    if (!m_displayOnly)
        notifyInvites();
    for (int t = 0; t < TabCount; ++t) {
        const TabOrder &o = m_order[t];
        QVector<int> &index = members[t];
        QVector<SortKey> keys;
        keys.reserve(index.size());
        for (int i : index)
            keys.append(sortKey(m_rows[m_lastKeys.at(i)], o));
        QVector<int> at(index.size());
        for (int k = 0; k < at.size(); ++k)
            at[k] = k;
        std::stable_sort(at.begin(), at.end(), [&](int a, int b) { return keyLess(keys.at(a), keys.at(b), o); });
        TabRows &tab = m_tab[t];
        QVariantList rows;
        tab.keys.clear();
        tab.sort.clear();
        rows.reserve(at.size());
        tab.keys.reserve(at.size());
        tab.sort.reserve(at.size());
        for (int k : at) {
            rows.append(m_lastRooms.at(index.at(k)));
            tab.keys.append(m_lastKeys.at(index.at(k)));
            tab.sort.append(keys.at(k));
        }
        tabModel(t)->setRows(rows, tab.keys);
    }
    m_placed = true;
    updateTargets();
    if (unread != m_unreadTotal || chats != m_unreadChats || floors != m_unreadFloors
            || cover != m_coverTotal || coverChats != m_coverChats || coverFloors != m_coverFloors) {
        m_unreadTotal = unread;
        m_unreadChats = chats;
        m_unreadFloors = floors;
        m_coverTotal = cover;
        m_coverChats = coverChats;
        m_coverFloors = coverFloors;
        m_pendingSignals.append([this]() { emit unreadChanged(); });
    }
    flushSignals();
}

// Only the rows that changed, came or went: each leaves the tabs it was in
// and goes into the ones it belongs to now, at the place a full sort would
// give it (the order's keys, then the core's order). The rows that did not
// change kept their order against each other (takeRows checked), so the
// rest of each tab stays sorted as it was.
void RoomLists::placeTouched(const QVector<QString> &touched, const QVector<Row> &old, const QVector<Row> &gone)
{
    bool invites = false;
    int unread = m_unreadTotal, chats = m_unreadChats, floors = m_unreadFloors;
    int cover = m_coverTotal, coverChats = m_coverChats, coverFloors = m_coverFloors;
    const auto uncount = [&](const Row &r) {
        if (!r.space && !r.invited && r.badge > 0) {
            unread -= r.badge;
            --chats;
            floors -= r.badgeFloor;
        }
        const int c = r.space || r.invited ? 0 : coverCount(r.low, r.badge, r.highlights);
        if (c > 0) {
            cover -= c;
            --coverChats;
            coverFloors -= !r.low && r.badgeFloor;
        }
    };
    QVector<QString> goneKeys;
    for (const Row &r : gone) {
        invites = invites || r.invited;
        uncount(r);
        goneKeys.append(rowKey(r.row));
        m_roomsById.remove(r.id);
    }
    // touched in the order of the list: the signals come in that order
    QVector<int> order;
    order.reserve(touched.size());
    for (int k = 0; k < touched.size(); ++k)
        order.append(k);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return m_rows[touched.at(a)].pos < m_rows[touched.at(b)].pos; });
    for (int k : order) {
        Row &r = m_rows[touched.at(k)];
        const Row &before = old.at(k);
        const bool known = !before.id.isEmpty();
        if (known) {
            invites = invites || before.invited;
            uncount(before);
        }
        invites = invites || r.invited;
        if (!m_displayOnly)
            m_roomsById.insert(r.id, r.row.toMap());
        r.tabs = tabsOf(r);
        if (r.space && !r.invited)
            continue;
        if (!r.invited && r.badge > 0) {
            unread += r.badge;
            ++chats;
            floors += r.badgeFloor;
        }
        if (!r.invited) {
            const int c = coverCount(r.low, r.badge, r.highlights);
            if (c > 0) {
                cover += c;
                ++coverChats;
                coverFloors += !r.low && r.badgeFloor;
            }
        }
        if (m_displayOnly)
            continue;
        const int was = m_notificationCounts.value(r.id, -1);
        const QString id = r.id, name = r.name;
        const int n = r.notifications;
        const QString latest = r.row.toMap().value(QStringLiteral("latest_event_id")).toString();
        if (was >= 0 && n > was)
            announce(id, name, n, latest);
        else if (was > 0 && n == 0) {
            m_awaitLatest.remove(id);
            m_pendingSignals.append([this, id]() { emit roomRead(id); });
        } else if (m_awaitLatest.contains(id) && latest != m_latestSeen.value(id))
            announce(id, name, n, latest);
        m_notificationCounts.insert(id, n);
        m_latestSeen.insert(id, latest);
        notePushExpected(r);
    }
    if (invites && !m_displayOnly)
        notifyInvites();
    for (int t = 0; t < TabCount; ++t) {
        const uint bit = 1u << t;
        TabRows &tab = m_tab[t];
        const TabOrder &o = m_order[t];
        RoomModel::Touched inTab;
        // out: the rows gone and the touched ones (back in below if they
        // still belong here, with their fresh row and keys)
        bool any = false;
        for (const Row &r : gone)
            any = any || (r.tabs & bit);
        for (int k = 0; k < touched.size() && !any; ++k)
            any = (old.at(k).tabs & bit) || (m_rows[touched.at(k)].tabs & bit);
        if (!any)
            continue;
        const auto takeOut = [&](const QString &key) {
            const int i = tab.keys.indexOf(key);
            if (i < 0)
                return;
            inTab.append(qMakePair(key, QVariant()));
            tab.keys.remove(i);
            tab.sort.remove(i);
        };
        for (int g = 0; g < gone.size(); ++g)
            if (gone.at(g).tabs & bit)
                takeOut(goneKeys.at(g));
        for (int k = 0; k < touched.size(); ++k)
            if (old.at(k).tabs & bit)
                takeOut(touched.at(k));
        for (int k : order) {
            const QString &key = touched.at(k);
            const Row &r = m_rows[key];
            if (!(r.tabs & bit))
                continue;
            const SortKey sk = sortKey(r, o);
            // the first row that comes after this one
            int lo = 0, hi = tab.keys.size();
            while (lo < hi) {
                const int mid = (lo + hi) / 2;
                const SortKey &mk = tab.sort.at(mid);
                const bool after = keyLess(sk, mk, o) || (!keyLess(mk, sk, o) && r.pos < m_rows[tab.keys.at(mid)].pos);
                if (after)
                    hi = mid;
                else
                    lo = mid + 1;
            }
            tab.keys.insert(lo, key);
            tab.sort.insert(lo, sk);
            // back in (or in for the first time): with its fresh row
            int seen = 0;
            while (seen < inTab.size() && inTab.at(seen).first != key)
                ++seen;
            if (seen < inTab.size())
                inTab[seen].second = r.row;
            else
                inTab.append(qMakePair(key, r.row));
        }
        tabModel(t)->setTouchedRows(tab.keys, inTab);
    }
    updateTargets();
    if (unread != m_unreadTotal || chats != m_unreadChats || floors != m_unreadFloors
            || cover != m_coverTotal || coverChats != m_coverChats || coverFloors != m_coverFloors) {
        m_unreadTotal = unread;
        m_unreadChats = chats;
        m_unreadFloors = floors;
        m_coverTotal = cover;
        m_coverChats = coverChats;
        m_coverFloors = coverFloors;
        m_pendingSignals.append([this]() { emit unreadChanged(); });
    }
    flushSignals();
}

// every invitation once, with a banner: the ones already notified are kept
// in the settings (pruned to the open ones), so a restart does not repeat
// them and one that came while Rustrx was closed still shows
void RoomLists::notifyInvites()
{
    const QStringList notified = m_invitesNotified;
    QStringList open;
    for (const QString &key : m_lastKeys) {
        const Row &r = m_rows[key];
        if (!r.invited)
            continue;
        open << r.id;
        if (!notified.contains(r.id)) {
            const QVariantMap m = r.row.toMap();
            const QString id = r.id, name = r.name, inviter = m.value(QStringLiteral("inviter")).toString();
            const bool direct = r.dm, known = m.value(QStringLiteral("inviter_known")).toBool();
            m_pendingSignals.append([this, id, name, inviter, direct, known]() { emit invited(id, name, inviter, direct, known); });
        }
    }
    // an invitation answered some other way (another client, a join
    // outside the list): its banner goes
    for (const QString &id : notified)
        if (!open.contains(id))
            m_pendingSignals.append([this, id]() { emit inviteGone(id); });
    if (open != notified) {
        m_invitesNotified = open;
        m_settings->setValue(m_invitesKey, open);
    }
}

void RoomLists::updateTargets()
{
    // what the pickers offer: only while one shows it, else when read
    m_targetsDirty = true;
    if (m_targets->watched())
        targets();
}

// a room's count rose: told at once when its newest message changed with
// it, else once that message arrives (or after a short wait)
void RoomLists::announce(const QString &id, const QString &name, int n, const QString &latest)
{
    if (latest != m_latestSeen.value(id) || latest.isEmpty()) {
        m_awaitLatest.remove(id);
        m_pendingSignals.append([this, id, name, n]() { emit newMessages(id, name, n); });
        return;
    }
    m_awaitLatest.insert(id, qMakePair(name, n));
    if (!m_awaitTimer) {
        m_awaitTimer = new QTimer(this);
        m_awaitTimer->setSingleShot(true);
        m_awaitTimer->setInterval(Keys::kNotifyLatestWaitMs);
        connect(m_awaitTimer, &QTimer::timeout, this, &RoomLists::flushAwaited);
    }
    if (!m_awaitTimer->isActive())
        m_awaitTimer->start();
}

void RoomLists::notePushExpected(const Row &r)
{
    const int was = m_serverCounts.value(r.id, -1);
    if (was >= 0 && r.serverNotifications > was)
        m_pendingSignals.append([this]() { emit pushExpected(); });
    m_serverCounts.insert(r.id, r.serverNotifications);
}

void RoomLists::flushAwaited()
{
    const auto waiting = m_awaitLatest;
    m_awaitLatest.clear();
    for (auto it = waiting.cbegin(); it != waiting.cend(); ++it)
        emit newMessages(it.key(), it.value().first, it.value().second);
}

void RoomLists::flushSignals()
{
    updateInbox();
    if (m_pendingSignals.isEmpty()) {
        m_lastSignalsUs = 0;
        return;
    }
    QElapsedTimer t;
    t.start();
    // a handler that updates the lists again sends that update's own
    QVector<std::function<void()>> pending;
    pending.swap(m_pendingSignals);
    for (const auto &emitIt : pending)
        emitIt();
    m_lastSignalsUs = t.nsecsElapsed() / 1000;
}

void RoomLists::clear()
{
    // a filter or tab setting changed later must not bring them back
    m_lastRooms.clear();
    m_lastKeys.clear();
    m_rows.clear();
    m_placed = false;
    for (TabRows &tab : m_tab)
        tab = TabRows();
    m_streamFloor = qMax(m_streamFloor, m_stream + 1);
    m_stream = m_seq = 0;
    m_resyncAsked = false;
    m_lastChanged = 0;
    m_targetsDirty = false;
    m_rooms->setRooms({});
    m_people->setRooms({});
    m_favourites->setRooms({});
    m_all->setRooms({});
    m_targets->setRooms({});
    m_spaces->setRooms({});
    if (!m_spaceFilter.isEmpty()) {
        m_spaceFilter.clear();
        m_spaceKeys.clear();
        emit spaceFilterChanged();
    }
    if (!m_tagFilter.isEmpty()) {
        m_tagFilter.clear();
        emit tagFilterChanged();
    }
    if (!m_tagNames.isEmpty()) {
        m_tagNames.clear();
        emit tagNamesChanged();
    }
    m_knocks.clear();
    m_knocksNotified.clear();
    emit knockRequestsChanged();
    updateInbox();
    m_notificationCounts.clear();
    m_serverCounts.clear();
    m_latestSeen.clear();
    m_awaitLatest.clear();
    m_roomsById.clear();
    if (m_displayOnly)
        return;
    // that account's invitation banners go; the next account starts afresh
    const QStringList notified = m_invitesNotified;
    m_invitesNotified.clear();
    for (const QString &id : notified)
        emit inviteGone(id);
    m_settings->remove(m_invitesKey);
    m_inboxDismissed.clear();
    m_settings->remove(m_inboxKey);
}

void RoomLists::clearUnread()
{
    // the totals are kept by row from here on: the next update counts anew
    m_placed = false;
    if (m_unreadTotal || m_unreadChats || m_unreadFloors || m_coverTotal || m_coverChats || m_coverFloors) {
        m_unreadTotal = m_unreadChats = m_unreadFloors = 0;
        m_coverTotal = m_coverChats = m_coverFloors = 0;
        emit unreadChanged();
    }
}
