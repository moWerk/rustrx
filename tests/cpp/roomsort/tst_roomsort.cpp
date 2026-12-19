// SPDX-License-Identifier: GPL-3.0-or-later
// The order of the room lists (RoomLists::sortRooms), through RoomLists as
// the app uses it: the core's `rooms` event in, a tab's model out. The
// "all" tab is used because it holds every room that is not a joined
// space, rooms and people alike, in one list.
//
// The order, as README and code mean it (the spec these tests check):
//
//  1. Invitations come first, always.
//  2. With "favourites on top" (favsOnTop, off by default): favourites
//     before the rest, within the invitations as well.
//  3. With "low priority at the bottom" (lowLast, on by default): low
//     priority rooms after the rest, within each group above.
//  4. Then the tab's order (sortOrder):
//     - "activity" (the default, and any value not known): as the core
//       sent them, which is by activity;
//     - "unread": the highest badge first, the badge being the
//       notification count, or the unread count when there are no
//       notifications;
//     - "name": by name, compared the way the locale sorts (QCollator).
//  5. Ties keep the core's order (the sort is stable).
//  6. Each switch and the order are a tab's own; a tab without its own
//     value takes the value all tabs shared before.
//
// The randomized test compares against the comparator Rustrx.cpp had
// before f3e0dc9 built the keys once, lifted unchanged.
//
// Each test names the bug it exists to catch ("Planted-bug:"); it was
// trusted only after failing against that bug planted on purpose.

#include "Keys.h"
#include "RoomLists.h"
#include "RoomModel.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <memory>

namespace {

struct Config {
    QString order;     // empty: not set, the default
    QVariant favs;     // invalid: not set
    QVariant low;
};

// a RoomLists with its own settings file holding the "all" tab's values
class Lists
{
public:
    Lists(const QString &dir, const Config &c, const QString &tab = QStringLiteral("all"))
        : settings(dir + QStringLiteral("/settings.ini"), QSettings::IniFormat)
    {
        settings.clear();
        const QString own = QStringLiteral("tabs/") + tab + QLatin1Char('/');
        if (!c.order.isEmpty()) settings.setValue(own + "sortOrder", c.order);
        if (c.favs.isValid()) settings.setValue(own + "favsOnTop", c.favs);
        if (c.low.isValid()) settings.setValue(own + "lowLast", c.low);
        lists.reset(new RoomLists(&settings));
    }
    QSettings settings;
    std::unique_ptr<RoomLists> lists;

    // the room ids of the "all" tab after the core sent these rooms
    QStringList all(const QVariantList &rooms)
    {
        lists->setRooms(rooms);
        QStringList ids;
        RoomModel *m = lists->all();
        for (int i = 0; i < m->rowCount(); ++i)
            ids << m->get(i).value("room_id").toString();
        return ids;
    }
};

QVariantMap room(const QString &id, const QVariantMap &more = QVariantMap())
{
    QVariantMap r { { "room_id", id }, { "name", id }, { "state", "joined" } };
    for (auto it = more.constBegin(); it != more.constEnd(); ++it)
        r.insert(it.key(), it.value());
    return r;
}

QStringList idsOf(const QVariantList &rooms)
{
    QStringList ids;
    for (const QVariant &v : rooms)
        ids << v.toMap().value("room_id").toString();
    return ids;
}

// --- the comparator before f3e0dc9 (src/Rustrx.cpp at f3e0dc9^, lines
// 58-68 and 486-514), unchanged but for the settings it read ---

static bool isInvited(const QVariantMap &room)
{
    return room.value("state").toString() == QLatin1String("invited");
}

// the number a room's badge shows: notifications, else unread messages
static int badgeCount(const QVariantMap &room)
{
    const int n = room.value("notifications").toInt();
    return n > 0 ? n : room.value("unread").toInt();
}

void oldSortRooms(QVariantList &rooms, const QString &order, bool favsFirst, bool lowAtEnd)
{
    std::stable_sort(rooms.begin(), rooms.end(), [&](const QVariant &va, const QVariant &vb) {
        const QVariantMap a = va.toMap(), b = vb.toMap();
        const bool ia = isInvited(a), ib = isInvited(b);
        if (ia != ib)
            return ia;
        if (favsFirst) {
            const bool fa = a.value("is_fav").toBool(), fb = b.value("is_fav").toBool();
            if (fa != fb)
                return fa;
        }
        if (lowAtEnd) {
            const bool la = a.value("is_low").toBool(), lb = b.value("is_low").toBool();
            if (la != lb)
                return lb;
        }
        if (order == QLatin1String("unread")) {
            // the most unread on top; equal counts keep the activity order
            const int ua = badgeCount(a), ub = badgeCount(b);
            if (ua != ub)
                return ua > ub;
        } else if (order == QLatin1String("name")) {
            return QString::localeAwareCompare(a.value("name").toString(), b.value("name").toString()) < 0;
        }
        return false;
    });
}

// xorshift32: the same lists on every machine
quint32 g_state = 3000u;
quint32 next()
{
    g_state ^= g_state << 13;
    g_state ^= g_state >> 17;
    g_state ^= g_state << 5;
    return g_state;
}
int below(int n) { return int(next() % quint32(n)); }


// the room ids of a model in its order, and its rows
QStringList modelIds(RoomModel *m)
{
    QStringList ids;
    for (int i = 0; i < m->rowCount(); ++i)
        ids << m->get(i).value("uid").toString() + m->get(i).value("room_id").toString();
    return ids;
}

// what a view holds: the model's signals replayed on a list of keys
struct Follower
{
    explicit Follower(RoomModel *model)
        : m(model)
    {
        keys = modelIds(m);
        QObject::connect(m, &QAbstractItemModel::rowsInserted, [this](const QModelIndex &, int first, int last) {
            for (int i = first; i <= last; ++i)
                keys.insert(i, m->get(i).value("uid").toString() + m->get(i).value("room_id").toString());
        });
        QObject::connect(m, &QAbstractItemModel::rowsRemoved, [this](const QModelIndex &, int first, int last) {
            for (int i = last; i >= first; --i)
                keys.removeAt(i);
        });
        QObject::connect(m, &QAbstractItemModel::rowsMoved,
                         [this](const QModelIndex &, int first, int last, const QModelIndex &, int dest) {
            const QStringList block = keys.mid(first, last - first + 1);
            for (int i = 0; i < block.size(); ++i)
                keys.removeAt(first);
            const int to = dest > last ? dest - block.size() : dest;
            for (int i = 0; i < block.size(); ++i)
                keys.insert(to + i, block.at(i));
        });
    }
    RoomModel *m;
    QStringList keys;
};

// every signal a list sends the app, as text in the order sent
struct Heard
{
    explicit Heard(RoomLists *l)
    {
        QObject::connect(l, &RoomLists::newMessages, [this](const QString &id, const QString &name, int n) {
            lines << QStringLiteral("new %1 %2 %3").arg(id, name).arg(n);
        });
        QObject::connect(l, &RoomLists::roomRead, [this](const QString &id) { lines << "read " + id; });
        QObject::connect(l, &RoomLists::invited, [this](const QString &id, const QString &name, const QString &inviter, bool direct, bool known) {
            lines << QStringLiteral("invited %1 %2 %3 %4 %5").arg(id, name, inviter).arg(direct).arg(known);
        });
        QObject::connect(l, &RoomLists::inviteGone, [this](const QString &id) { lines << "gone " + id; });
        QObject::connect(l, &RoomLists::unreadChanged, [this, l]() {
            lines << QStringLiteral("unread %1 %2").arg(l->unreadTotal()).arg(l->unreadChats());
        });
    }
    QStringList lines;
};

// a core's state: its rooms and the order it sends them in
struct Core
{
    QVector<QVariantMap> rooms;
    qint64 stream = 1, seq = 0, clock = 1000;
    // a shuffled order now and then: the lists keep whatever order comes
    bool shuffled = false;
    QStringList order() const
    {
        QVector<int> idx(rooms.size());
        for (int i = 0; i < idx.size(); ++i)
            idx[i] = i;
        if (!shuffled) {
            std::stable_sort(idx.begin(), idx.end(), [this](int a, int b) {
                const QVariantMap &x = rooms.at(a), &y = rooms.at(b);
                const bool ix = x.value("state") == "invited", iy = y.value("state") == "invited";
                if (ix != iy)
                    return ix;
                if (x.value("ts").toLongLong() != y.value("ts").toLongLong())
                    return x.value("ts").toLongLong() > y.value("ts").toLongLong();
                return x.value("room_id").toString() < y.value("room_id").toString();
            });
        } else {
            for (int i = idx.size() - 1; i > 0; --i)
                std::swap(idx[i], idx[below(i + 1)]);
        }
        QStringList ids;
        for (int i : idx)
            ids << rooms.at(i).value("room_id").toString();
        return ids;
    }
    // the event: every row (full), or only the ones in `sent`; in the
    // order given, else the core's
    QVariantMap event(bool full, const QSet<QString> &sent, QStringList ord = QStringList())
    {
        if (ord.isEmpty())
            ord = order();
        QVariantMap items;
        for (const QVariantMap &r : rooms) {
            const QString id = r.value("room_id").toString();
            if (full || sent.contains(id)) {
                QVariantMap fresh = r;
                fresh.detach();
                items.insert(id, fresh);
            }
        }
        QVariantList ids;
        for (const QString &id : ord)
            ids << id;
        return { { "stream", stream }, { "seq", ++seq }, { "full", full }, { "order", ids }, { "items", items } };
    }
};

QVariantMap randomRoom(const QString &id, qint64 ts)
{
    static const QStringList names = { "alpha", "Alpha", "beta", "Beta 2", "éclair", "Zeta", "😀 room", "", "delta", "Ölfeld" };
    QVariantMap r { { "room_id", id }, { "name", names.at(below(names.size())) }, { "ts", ts },
                    { "state", below(10) == 0 ? "invited" : "joined" }, { "is_fav", below(4) == 0 },
                    { "is_low", below(6) == 0 }, { "is_dm", below(3) == 0 }, { "is_space", below(12) == 0 },
                    { "muted", below(6) == 0 }, { "unread", below(3) ? 0 : below(5) },
                    { "notifications", below(4) ? 0 : below(3) }, { "highlights", below(5) ? 0 : 1 },
                    { "marked_unread", below(8) == 0 }, { "alias", "#" + id }, { "preview", "hi" },
                    { "inviter", "@x:y" }, { "inviter_known", below(2) == 0 } };
    return r;
}

// one change the core may send: a message, a read, a switch, a room
// joined, left or invited
void mutate(Core &core, QSet<QString> &sent, int &next)
{
    const int what = below(14);
    if (what == 0 || core.rooms.isEmpty()) {
        const QString id = QStringLiteral("!n%1").arg(next++);
        core.rooms << randomRoom(id, core.clock += 7);
        sent.insert(id);
        return;
    }
    const int i = below(core.rooms.size());
    QVariantMap &r = core.rooms[i];
    const QString id = r.value("room_id").toString();
    switch (what) {
    case 1:
        sent.remove(id);
        core.rooms.removeAt(i);
        return;
    case 2: r["is_fav"] = !r.value("is_fav").toBool(); break;
    case 3: r["is_low"] = !r.value("is_low").toBool(); break;
    case 4: r["state"] = r.value("state") == "invited" ? "joined" : "invited"; break;
    case 5: r["unread"] = 0; r["notifications"] = 0; r["highlights"] = 0; r["marked_unread"] = false; break;
    case 6: r["muted"] = !r.value("muted").toBool(); break;
    case 7: r["name"] = QStringLiteral("name %1").arg(below(5)); break;
    case 8: r["is_dm"] = !r.value("is_dm").toBool(); break;
    case 9: r["is_space"] = !r.value("is_space").toBool(); break;
    case 10: r["latest_event_id"] = QStringLiteral("$%1").arg(next++); break;
    default:
        // a new message: to the top, unread, maybe a notification
        r["ts"] = core.clock += 7;
        r["preview"] = QStringLiteral("message %1").arg(next++);
        r["latest_event_id"] = QStringLiteral("$%1").arg(next++);
        r["unread"] = r.value("unread").toInt() + 1;
        if (below(2))
            r["notifications"] = r.value("notifications").toInt() + 1;
        if (below(4) == 0)
            r["highlights"] = r.value("highlights").toInt() + 1;
        // the core's count short of the receipt, or exact again
        if (below(3) == 0)
            r["unread_floor"] = !r.value("unread_floor").toBool();
        if (below(3) == 0)
            r["notifications_floor"] = !r.value("notifications_floor").toBool();
        break;
    }
    sent.insert(id);
}

// everything a list shows or tells, as text
QStringList stateOf(RoomLists *l)
{
    QStringList out;
    for (RoomModel *m : { l->rooms(), l->people(), l->favourites(), l->all(), l->spaces() }) {
        QStringList rows;
        for (int i = 0; i < m->rowCount(); ++i)
            rows << QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(m->get(i))).toJson(QJsonDocument::Compact));
        out << rows.join('\n');
    }
    out << QStringLiteral("unread %1 %2 %3").arg(l->unreadTotal()).arg(l->unreadChats()).arg(l->unreadFloor());
    out << QStringLiteral("cover %1 %2 %3").arg(l->coverUnread()).arg(l->coverChats()).arg(l->coverFloor());
    QStringList ids = l->roomsById().keys();
    ids.sort();
    for (const QString &id : ids)
        out << id + QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(l->roomsById().value(id))).toJson(QJsonDocument::Compact));
    out << l->firstUnread().value("room_id").toString();
    return out;
}
}


// RoomModel's warning when touched rows did not give the new order (it
// then compares the whole list, which hides the mistake from the result)
int g_orderWarnings = 0;
QtMessageHandler g_previousHandler = nullptr;
void countOrderWarnings(QtMsgType type, const QMessageLogContext &context, const QString &text)
{
    if (text.contains(QLatin1String("touched rows did not give the new order")))
        ++g_orderWarnings;
    g_previousHandler(type, context, text);
}

class TestRoomSort : public QObject
{
    Q_OBJECT

    QTemporaryDir tmp;

    QString dir(const QString &name)
    {
        QDir().mkpath(tmp.path() + QLatin1Char('/') + name);
        return tmp.path() + QLatin1Char('/') + name;
    }

private slots:
    // Planted-bug: the comparator puts an invitation after a joined room
    // (return b.invited).
    void invitationsFirst()
    {
        Lists l(dir("inv"), { QStringLiteral("name"), true, true });
        const QVariantList rooms {
            room("a", { { "is_fav", true } }),
            room("z", { { "state", "invited" }, { "is_low", true } }),
            room("b"),
            room("y", { { "state", "invited" } }),
        };
        QCOMPARE(l.all(rooms), QStringList({ "y", "z", "a", "b" }));
    }

    // Planted-bug: the favourite key ignores the switch
    // (k.fav = r.value("is_fav").toBool()).
    void favouritesSwitch()
    {
        const QVariantList rooms { room("1"), room("2", { { "is_fav", true } }), room("3"),
                                   room("4", { { "is_fav", true }, { "state", "invited" } }),
                                   room("5", { { "state", "invited" } }) };
        Lists on(dir("favon"), { QString(), true, QVariant() });
        QCOMPARE(on.all(rooms), QStringList({ "4", "5", "2", "1", "3" }));
        Lists off(dir("favoff"), { QString(), false, QVariant() });
        QCOMPARE(off.all(rooms), QStringList({ "4", "5", "1", "2", "3" }));
        // off by default
        Lists unset(dir("favunset"), { QString(), QVariant(), QVariant() });
        QCOMPARE(unset.all(rooms), QStringList({ "4", "5", "1", "2", "3" }));
    }

    // Planted-bug: low priority goes to the top instead (return a.low).
    void lowPrioritySwitch()
    {
        const QVariantList rooms { room("1", { { "is_low", true } }), room("2"),
                                   room("3", { { "is_low", true }, { "is_fav", true } }), room("4", { { "is_fav", true } }) };
        Lists on(dir("lowon"), { QString(), true, true });
        QCOMPARE(on.all(rooms), QStringList({ "4", "3", "2", "1" }));
        Lists off(dir("lowoff"), { QString(), true, false });
        QCOMPARE(off.all(rooms), QStringList({ "3", "4", "1", "2" }));
    }

    // Planted-bug: lowLast's default in Keys.h is false.
    void defaults()
    {
        // activity, favourites not on top, low priority at the bottom
        const QVariantList rooms { room("c", { { "is_low", true } }), room("b", { { "is_fav", true }, { "unread", 9 } }), room("a") };
        Lists l(dir("defaults"), { QString(), QVariant(), QVariant() });
        QCOMPARE(l.all(rooms), QStringList({ "b", "a", "c" }));
        // what the filter menu shows for the current tab ("rooms", unset)
        QCOMPARE(l.lists->sortOrder(), QStringLiteral("activity"));
        QCOMPARE(l.lists->lowLast(), true);
        QCOMPARE(l.lists->favsOnTop(), false);
    }

    // The switches read before any rooms came: the tab cache is still
    // empty (tabOrder fills it with the right defaults on the first
    // rooms, which hid a getter's default in defaults() above), so here
    // each getter's own default answers. Setting a switch to its default
    // writes nothing. Planted-bug: tabFlag passes false instead of its
    // default (lowLast reads false, setLowLast(true) writes the key).
    void defaultsBeforeAnyRooms()
    {
        Lists l(dir("defaultsempty"), { QString(), QVariant(), QVariant() });
        for (const QString &tab : { QStringLiteral("rooms"), QStringLiteral("all") }) {
            l.lists->setCurrentTab(tab);
            QCOMPARE(l.lists->lowLast(), Keys::kLowLastDefault);
            QCOMPARE(l.lists->favsOnTop(), Keys::kFavsOnTopDefault);
            QCOMPARE(l.lists->hideMuted(), Keys::kHideMutedDefault);
            QCOMPARE(l.lists->unreadOnly(), Keys::kUnreadOnlyDefault);
            QCOMPARE(l.lists->mentionsOnly(), Keys::kMentionsOnlyDefault);
            QCOMPARE(l.lists->invitesOnly(), Keys::kInvitesOnlyDefault);
            QCOMPARE(l.lists->lowOnly(), Keys::kLowOnlyDefault);
            l.lists->setLowLast(Keys::kLowLastDefault);
            l.lists->setFavsOnTop(Keys::kFavsOnTopDefault);
        }
        QCOMPARE(l.settings.allKeys(), QStringList());
        // lowLast is the one switch on by default: a lost default shows there
        QCOMPARE(Keys::kLowLastDefault, true);
    }

    // Planted-bug: the badge is the unread count only (notifications
    // ignored).
    void unreadOrder()
    {
        const QVariantList rooms {
            room("quiet"),
            room("u3", { { "unread", 3 } }),
            room("n2u9", { { "notifications", 2 }, { "unread", 9 } }),
            room("u5", { { "unread", 5 } }),
            room("n5", { { "notifications", 5 } }),
            room("u2", { { "unread", 2 } }),
        };
        Lists l(dir("unread"), { QStringLiteral("unread"), QVariant(), QVariant() });
        // n2u9 has a badge of 2: notifications before unread; ties
        // (u5/n5, n2u9/u2) keep the core's order
        QCOMPARE(l.all(rooms), QStringList({ "u5", "n5", "u3", "n2u9", "u2", "quiet" }));
    }

    // A room marked unread by hand ("Mark as unread") counts one: in the
    // unread order above the quiet ones and below a real count of 2, and
    // in the unread chats; a count it has already is not raised.
    // Planted-bug: badgeCount ignores marked_unread.
    // Planted-bug: the mark adds one to a count (u2 marked sorts as 3).
    // Planted-bug: unreadRooms leaves out a room marked by hand.
    void markedUnread()
    {
        const QVariantList rooms {
            room("quiet"),
            room("marked", { { "marked_unread", true } }),
            room("u2m", { { "unread", 2 }, { "marked_unread", true } }),
            room("u3", { { "unread", 3 } }),
        };
        Lists l(dir("marked"), { QStringLiteral("unread"), QVariant(), QVariant() });
        QCOMPARE(l.all(rooms), QStringList({ "u3", "u2m", "marked", "quiet" }));
        QCOMPARE(l.lists->unreadChats(), 3);
        QCOMPARE(l.lists->unreadTotal(), 6);
        // "Mark all as read" takes these, in the core's order
        QStringList unread;
        for (const QVariant &v : l.lists->unreadRooms())
            unread << v.toMap().value("room_id").toString();
        QCOMPARE(unread, QStringList({ "marked", "u2m", "u3" }));
    }

    // The cover (Sharks' wish, 0.9.2): a low priority room counts its
    // mentions only, and no floor; the list's totals (Mark all as read)
    // and the row badges are untouched. A row update (placeTouched) moves
    // the cover count with it, and the cover's next unread room skips a
    // quiet low priority one.
    // Planted-bug: coverCount returns the badge for a low room.
    // Planted-bug: placeTouched's uncount leaves the cover count alone
    // (the update adds the room twice).
    void coverSkipsLowPriority()
    {
        QVariantList rooms {
            room("lowquiet", { { "is_low", true }, { "unread", 7 }, { "unread_floor", true } }),
            room("lowmention", { { "is_low", true }, { "notifications", 4 }, { "highlights", 1 } }),
            room("u2", { { "unread", 2 } }),
        };
        Lists l(dir("cover"), { QString(), QVariant(), QVariant() });
        l.all(rooms);
        QCOMPARE(l.lists->unreadTotal(), 13);
        QCOMPARE(l.lists->unreadChats(), 3);
        QCOMPARE(l.lists->coverUnread(), 3);
        QCOMPARE(l.lists->coverChats(), 2);
        QVERIFY(!l.lists->coverFloor());
        QVERIFY(l.lists->unreadFloor());
        QCOMPARE(l.lists->firstUnread().value("room_id").toString(), QStringLiteral("lowmention"));
        // the mention read: the quiet low room still does not count
        rooms[1] = room("lowmention", { { "is_low", true }, { "unread", 3 } });
        l.all(rooms);
        QCOMPARE(l.lists->coverUnread(), 2);
        QCOMPARE(l.lists->coverChats(), 1);
        QCOMPARE(l.lists->firstUnread().value("room_id").toString(), QStringLiteral("u2"));
        QCOMPARE(l.lists->unreadTotal(), 12);
    }

    // "20+" (0.8.9): the total is a floor while a room in it shows a floor
    // as its badge: the unread count with unread_floor, or the
    // notifications with notifications_floor; a badge showing exact
    // notifications is not one, nor an invitation. A row update
    // (placeTouched) takes the floor away again.
    // Planted-bug: badgeFloor ignores notifications (n3 would count).
    // Planted-bug: badgeFloor ignores notifications_floor (n4).
    // Planted-bug: placeTouched's uncount leaves the floor counted (the
    // last update still reports a floor).
    void unreadFloor()
    {
        QVariantList rooms {
            room("n3", { { "notifications", 3 }, { "unread", 30 }, { "unread_floor", true } }),
            room("u2", { { "unread", 2 } }),
            room("inv", { { "state", "invited" }, { "unread", 5 }, { "unread_floor", true } }),
            room("zero", { { "unread", 0 }, { "unread_floor", true } }),
        };
        Lists l(dir("floor"), { QString(), QVariant(), QVariant() });
        l.all(rooms);
        QCOMPARE(l.lists->unreadTotal(), 5);
        QVERIFY(!l.lists->unreadFloor());
        rooms << room("u20", { { "unread", 20 }, { "unread_floor", true } });
        l.all(rooms);
        QCOMPARE(l.lists->unreadTotal(), 25);
        QVERIFY(l.lists->unreadFloor());
        rooms.last() = room("u20", { { "unread", 97 } });
        l.all(rooms);
        QCOMPARE(l.lists->unreadTotal(), 102);
        QVERIFY(!l.lists->unreadFloor());
        rooms << room("n4", { { "notifications", 4 }, { "unread", 4 }, { "unread_floor", true }, { "notifications_floor", true } });
        l.all(rooms);
        QVERIFY(l.lists->unreadFloor());
    }

    // Planted-bug: the name comparison is turned round (> 0).
    void nameOrder()
    {
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
        const QVariantList rooms {
            room("1", { { "name", "beta" } }), room("2", { { "name", "Alpha" } }),
            room("3", { { "name", "alpha" } }), room("4", { { "name", "Éclair" } }),
            room("5", { { "name", "delta" } }), room("6", { { "name", "beta" } }),
        };
        Lists l(dir("name"), { QStringLiteral("name"), QVariant(), QVariant() });
        // by the locale, not by code point: "Éclair" with the e, after
        // "delta"; lower case before upper case; equal names (1, 6) keep
        // the core's order
        QCOMPARE(l.all(rooms), QStringList({ "3", "2", "1", "6", "5", "4" }));
        QLocale::setDefault(QLocale::system());
    }

    // Planted-bug: the comparator's last answer is "ib < ia" instead of
    // false, which turns the activity order round.
    void activityOrder()
    {
        QVariantList rooms;
        for (int i = 0; i < 40; ++i)
            rooms << room(QString::number(i), { { "unread", i % 3 }, { "name", QString::number(39 - i) } });
        for (const QString &order : { QString(), QStringLiteral("activity"), QStringLiteral("nonsense") }) {
            Lists l(dir("activity" + order), { order, QVariant(), QVariant() });
            QCOMPARE(l.all(rooms), idsOf(rooms));
        }
    }

    // "Unread" and "Mentions" in the filter menu: a room without a badge
    // (or without a mention) leaves the tab, invitations stay, and a room
    // read on the incremental path leaves it too.
    // Planted-bug: tabsOf hides by the unread count only (r.badge from
    // "unread", a room with notifications alone or marked unread hidden).
    // Planted-bug: the mentions filter reads the notifications count.
    void unreadAndMentionsFilters()
    {
        Lists l(dir("unreadonly"), { QString(), QVariant(), QVariant() });
        l.settings.setValue("tabs/all/unreadOnly", true);
        l.lists.reset(new RoomLists(&l.settings));
        const QVariantList rooms {
            room("read"),
            room("counted", { { "unread", 2 } }),
            room("notified", { { "notifications", 1 } }),
            room("marked", { { "marked_unread", true } }),
            room("mention", { { "notifications", 1 }, { "highlights", 1 } }),
            room("invite", { { "state", "invited" } }),
        };
        QCOMPARE(l.all(rooms), QStringList({ "invite", "counted", "notified", "marked", "mention" }));
        l.lists->setCurrentTab(QStringLiteral("all"));
        QCOMPARE(l.lists->unreadOnly(), true);
        QCOMPARE(l.lists->mentionsOnly(), false);
        // another tab keeps its own (off): the Rooms tab shows the read one
        QVERIFY(l.lists->rooms()->rowCount() == rooms.size());

        Lists m(dir("mentionsonly"), { QString(), QVariant(), QVariant() });
        m.settings.setValue("tabs/all/mentionsOnly", true);
        m.lists.reset(new RoomLists(&m.settings));
        QCOMPARE(m.all(rooms), QStringList({ "invite", "mention" }));

        // switched from the menu: the current tab's own key
        Lists s(dir("unreadswitch"), { QString(), QVariant(), QVariant() });
        s.lists->setCurrentTab(QStringLiteral("all"));
        QCOMPARE(s.all(rooms).size(), rooms.size());
        s.lists->setUnreadOnly(true);
        QCOMPARE(s.settings.value("tabs/all/unreadOnly").toBool(), true);
        QStringList ids;
        for (int i = 0; i < s.lists->all()->rowCount(); ++i)
            ids << s.lists->all()->get(i).value("room_id").toString();
        QCOMPARE(ids, QStringList({ "invite", "counted", "notified", "marked", "mention" }));
    }

    // "Invites" and "Low priority" in the filter menu: Invites shows the
    // invitations alone (whatever else is on), Low priority the low
    // priority rooms with the invitations; each tab keeps its own.
    // Planted-bug: the invites filter returns early for invitations only
    // (the joined rooms stay). Planted-bug: lowOnly reads is_fav.
    void invitesAndLowFilters()
    {
        const QVariantList rooms {
            room("plain", { { "unread", 1 } }),
            room("low", { { "is_low", true } }),
            room("fav", { { "is_fav", true } }),
            room("invite", { { "state", "invited" } }),
        };
        Lists l(dir("invitesonly"), { QString(), QVariant(), QVariant() });
        l.settings.setValue("tabs/all/invitesOnly", true);
        l.settings.setValue("tabs/all/unreadOnly", true);
        l.lists.reset(new RoomLists(&l.settings));
        QCOMPARE(l.all(rooms), QStringList({ "invite" }));
        l.lists->setCurrentTab(QStringLiteral("all"));
        QCOMPARE(l.lists->invitesOnly(), true);
        QCOMPARE(l.lists->lowOnly(), false);

        Lists m(dir("lowonly"), { QString(), QVariant(), QVariant() });
        m.settings.setValue("tabs/all/lowOnly", true);
        m.lists.reset(new RoomLists(&m.settings));
        QCOMPARE(m.all(rooms), QStringList({ "invite", "low" }));
        // the Rooms tab keeps its own (off)
        QCOMPARE(m.lists->rooms()->rowCount(), rooms.size());

        // switched from the menu: the current tab's own key, and off again
        Lists s(dir("lowswitch"), { QString(), QVariant(), QVariant() });
        s.lists->setCurrentTab(QStringLiteral("all"));
        QCOMPARE(s.all(rooms).size(), rooms.size());
        s.lists->setLowOnly(true);
        QCOMPARE(s.settings.value("tabs/all/lowOnly").toBool(), true);
        QCOMPARE(s.lists->all()->rowCount(), 2);
        s.lists->setInvitesOnly(true);
        QCOMPARE(s.lists->all()->rowCount(), 1);
        s.lists->setInvitesOnly(false);
        s.lists->setLowOnly(false);
        QCOMPARE(s.lists->all()->rowCount(), rooms.size());
    }

    // Planted-bug: tabValue reads the shared value even where the tab has
    // its own (m_settings->value(key, fallback) always).
    void tabOwnSettings()
    {
        Lists l(dir("own"), { QStringLiteral("unread"), QVariant(), QVariant() });
        l.settings.setValue("sortOrder", "name");   // the old shared value
        const QVariantList rooms { room("b"), room("a", { { "unread", 1 } }), room("c", { { "unread", 2 } }) };
        QCOMPARE(l.all(rooms), QStringList({ "c", "a", "b" }));
        // a tab without its own value: the shared one
        Lists shared(dir("shared"), { QString(), QVariant(), QVariant() }, QStringLiteral("people"));
        shared.settings.setValue("sortOrder", "name");
        shared.lists.reset(new RoomLists(&shared.settings));
        QCOMPARE(shared.all(rooms), QStringList({ "a", "b", "c" }));
    }

    // Planted-bug: std::sort instead of std::stable_sort, so ties lose
    // the core's order.
    void randomAgainstOldComparator()
    {
        // the locale is the process's own (run.sh runs this under more
        // than one): Qt 5.15's localeAwareCompare keeps the collator of the
        // first call, so switching QLocale's default here would compare
        // two locales, a state the app (which never sets it) cannot reach
        const QString locale = QLocale().name();
        static const QStringList names = {
            "alpha", "Alpha", "ALPHA", "älpha", "beta", "Beta 2", "beta 10", "_x", "1", "", "😀 room",
            "Zeta", "zeta", "Æon", "éclair", "eclair", "Ölfeld", "oelfeld", "日本", "#room", "zz", "Z",
        };
        static const char *orders[] = { "activity", "unread", "name" };
        // every order and switch combination, each a RoomLists of its own
        struct Combo { QString order; bool favs, low; std::unique_ptr<Lists> l; };
        std::vector<Combo> combos;
        for (const char *o : orders)
            for (int f = 0; f < 2; ++f)
                for (int lo = 0; lo < 2; ++lo) {
                    Combo c { QLatin1String(o), f == 1, lo == 1, nullptr };
                    c.l.reset(new Lists(dir(QStringLiteral("rnd-%1-%2-%3").arg(QLatin1String(o)).arg(f).arg(lo)),
                                        { c.order, c.favs, c.low }));
                    combos.push_back(std::move(c));
                }
        g_state = 3000u;
        int lists = 0, sorts = 0;
        for (int n = 0; n < 3000; ++n) {
            QVariantList rooms;
            const int size = below(n % 50 == 0 ? 120 : 25);
            for (int i = 0; i < size; ++i) {
                // few distinct values, so ties are common
                QVariantMap r {
                    { "room_id", QStringLiteral("!%1:%2").arg(n).arg(i) },
                    { "name", names.at(below(names.size())) },
                    { "state", below(8) == 0 ? "invited" : "joined" },
                    { "is_fav", below(4) == 0 },
                    { "is_low", below(5) == 0 },
                    { "is_dm", below(3) == 0 },
                };
                if (below(2)) r.insert("unread", below(4));
                if (below(3) == 0) r.insert("notifications", below(3));
                rooms << r;
            }
            ++lists;
            for (Combo &c : combos) {
                QVariantList want = rooms;
                oldSortRooms(want, c.order, c.favs, c.low);
                const QStringList got = c.l->all(rooms);
                ++sorts;
                if (got != idsOf(want)) {
                    qWarning("list %d, %s favs %d low %d:\n  old: %s\n  now: %s", n, qPrintable(c.order), c.favs, c.low,
                             qPrintable(idsOf(want).join(' ')), qPrintable(got.join(' ')));
                    QFAIL("a different order");
                }
            }
        }
        qInfo("%s: %d lists, %d sorts, all as before", qPrintable(locale), lists, sorts);
    }

    // A delta places only the rows that changed; the result has to be what
    // sorting every tab again gives: two lists fed the same states, one by
    // deltas, one by full events, compared after every step (every tab's
    // rows in order, the unread totals, roomInfo, the first unread room, the
    // share targets read lazily and followed, every signal in order, the
    // invitations kept in the settings, and the views' copies made from the
    // signals), with settings and the filter changed on the way, shuffled
    // orders (the guard), many rows at once (the full sort) and the merged
    // view of two accounts.
    // Planted-bug: the insertion ignores the core's order on equal keys
    // (r.pos < ... dropped from the binary search).
    // Planted-bug: placeTouched skips the tabs a row left (old.tabs unread).
    // Planted-bug: takeRows does not check that the untouched rows kept
    // their order (inOrder always true).
    void deltaAsFull()
    {
        g_orderWarnings = 0;
        g_previousHandler = qInstallMessageHandler(countOrderWarnings);
        static const char *orders[] = { "activity", "unread", "name" };
        static const char *kinds[] = { "rooms", "people", "favs", "all", "spaces" };
        g_state = 99u;
        int steps = 0, deltas = 0;
        for (int round = 0; round < 30; ++round) {
            QTemporaryDir own;
            QSettings settings(own.filePath("s.ini"), QSettings::IniFormat);
            for (const char *kind : kinds) {
                const QString k = QStringLiteral("tabs/") + QLatin1String(kind) + QLatin1Char('/');
                settings.setValue(k + "sortOrder", QLatin1String(orders[below(3)]));
                settings.setValue(k + "favsOnTop", below(2) == 0);
                settings.setValue(k + "lowLast", below(3) != 0);
                settings.setValue(k + "hideMuted", below(3) == 0);
                settings.setValue(k + "unreadOnly", below(4) == 0);
                settings.setValue(k + "mentionsOnly", below(6) == 0);
                settings.setValue(k + "invitesOnly", below(8) == 0);
                settings.setValue(k + "lowOnly", below(6) == 0);
            }
            // two accounts, each as deltas (d) and as full events (f); the
            // merged view of each pair
            RoomLists d0(&settings, "d0/"), f0(&settings, "f0/"), d1(&settings, "d1/"), f1(&settings, "f1/");
            RoomLists dm(&settings, "dm/"), fm(&settings, "fm/");
            dm.setDisplayOnly(true);
            fm.setDisplayOnly(true);
            RoomLists *pairs[][2] = { { &d0, &f0 }, { &d1, &f1 }, { &dm, &fm } };
            // followed: every tab of the delta lists, d1's targets too
            std::vector<std::unique_ptr<Follower>> followers;
            for (RoomLists *l : { &d0, &d1, &dm, &f0 })
                for (RoomModel *m : { l->rooms(), l->people(), l->favourites(), l->all(), l->spaces() })
                    followers.emplace_back(new Follower(m));
            followers.emplace_back(new Follower(d1.targets()));
            Heard h0d(&d0), h0f(&f0), h1d(&d1), h1f(&f1);
            Core c0, c1;
            int next = 0;
            for (int i = 0, n = below(40); i < n; ++i)
                c0.rooms << randomRoom(QStringLiteral("!a%1").arg(i), c0.clock += 3);
            for (int i = 0, n = below(10); i < n; ++i)
                c1.rooms << randomRoom(QStringLiteral("!a%1").arg(i), c1.clock += 5);
            RoomLists::MergeCache cache;
            const auto merge = [&](bool full) {
                QVector<QString> uids;
                const QVariantList rows = RoomLists::mergeAccounts({ { 0, d0.lastRooms() }, { 1, d1.lastRooms() } }, &cache, &uids);
                dm.setRooms(rows, uids, full);
                fm.setRooms(RoomLists::mergeAccounts({ { 0, f0.lastRooms() }, { 1, f1.lastRooms() } }), true);
            };
            QCOMPARE(d0.applyRooms(c0.event(true, {})), RoomLists::RoomsApplied);
            QCOMPARE(f0.applyRooms(c0.event(true, {})), RoomLists::RoomsApplied);
            c0.seq = 1;
            d1.applyRooms(c1.event(true, {}));
            f1.applyRooms(c1.event(true, {}));
            c1.seq = 1;
            merge(true);
            for (int step = 0; step < 50; ++step) {
                ++steps;
                const int what = below(40);
                if (what == 0) {
                    // a setting of one tab, then shown again
                    const QString k = QStringLiteral("tabs/") + QLatin1String(kinds[below(5)]) + QLatin1Char('/');
                    switch (below(8)) {
                    case 0: settings.setValue(k + "sortOrder", QLatin1String(orders[below(3)])); break;
                    case 5: settings.setValue(k + "invitesOnly", below(4) == 0); break;
                    case 6: settings.setValue(k + "lowOnly", below(3) == 0); break;
                    case 1: settings.setValue(k + "favsOnTop", below(2) == 0); break;
                    case 2: settings.setValue(k + "lowLast", below(2) == 0); break;
                    case 3: settings.setValue(k + "unreadOnly", below(2) == 0); break;
                    case 4: settings.setValue(k + "mentionsOnly", below(3) == 0); break;
                    default: settings.setValue(k + "hideMuted", below(2) == 0); break;
                    }
                    for (auto &p : pairs) {
                        p[0]->reloadSettings();
                        p[1]->reloadSettings();
                    }
                } else if (what == 1) {
                    static const QStringList filters = { "", "a", "ph", "!a1", "zz" };
                    const QString f = filters.at(below(filters.size()));
                    for (auto &p : pairs) {
                        p[0]->setRoomFilter(f);
                        p[1]->setRoomFilter(f);
                    }
                } else {
                    Core &core = below(4) ? c0 : c1;
                    RoomLists &dl = &core == &c0 ? d0 : d1, &fl = &core == &c0 ? f0 : f1;
                    QSet<QString> sent;
                    const int changes = below(15) == 0 ? 20 + below(20) : 1 + below(3);
                    for (int k = 0; k < changes; ++k)
                        mutate(core, sent, next);
                    core.shuffled = below(12) == 0;
                    // a delta now and then a full one (a resync, the sweep)
                    const bool full = below(20) == 0;
                    const QStringList ord = core.order();
                    QCOMPARE(dl.applyRooms(core.event(full, sent, ord)), RoomLists::RoomsApplied);
                    deltas += dl.lastFull() ? 0 : 1;
                    QCOMPARE(fl.applyRooms(core.event(true, {}, ord)), RoomLists::RoomsApplied);
                    --core.seq;
                    QCOMPARE(fl.lastFull(), true);
                    merge(full);
                    core.shuffled = false;
                }
                for (auto &p : pairs) {
                    const QStringList a = stateOf(p[0]), b = stateOf(p[1]);
                    if (a != b) {
                        for (int i = 0; i < a.size() && i < b.size(); ++i)
                            if (a.at(i) != b.at(i))
                                qWarning("round %d step %d, part %d:\n delta: %s\n full:  %s", round, step, i,
                                         qPrintable(a.at(i)), qPrintable(b.at(i)));
                        QFAIL("a delta gave other lists than a full sort");
                    }
                }
                QCOMPARE(h0d.lines, h0f.lines);
                QCOMPARE(h1d.lines, h1f.lines);
                QCOMPARE(settings.value("d0/invitesNotified").toStringList(), settings.value("f0/invitesNotified").toStringList());
                for (const auto &f : followers)
                    QCOMPARE(f->keys, modelIds(f->m));
                QCOMPARE(modelIds(d1.targets()), modelIds(f1.targets()));
                if (below(3) == 0)
                    QCOMPARE(modelIds(d0.targets()), modelIds(f0.targets()));
            }
        }
        qInstallMessageHandler(g_previousHandler);
        QCOMPARE(g_orderWarnings, 0);
        qInfo("%s: %d steps, %d of them placed by delta, all as a full sort", qPrintable(QLocale().name()), steps, deltas);
        QVERIFY(deltas > steps / 3);
    }

    // The merged view: two accounts' rooms in one list, in the core's
    // order across both (invitations first, then the last activity), each
    // row with its account and uid; a room in both accounts is two rows.
    // Planted-bug: mergeAccounts keeps the accounts one after the other
    // (no sort), or keys a row by its room id alone.
    void mergedAccountsInterleave()
    {
        const QVariantList first {
            room("!shared", { { "ts", 500 } }),
            room("!a1", { { "ts", 300 } }),
        };
        const QVariantList second {
            room("!b-invite", { { "state", "invited" }, { "ts", 1 } }),
            room("!b1", { { "ts", 400 } }),
            room("!shared", { { "ts", 100 } }),
        };
        const QVariantList merged = RoomLists::mergeAccounts({ { 0, first }, { 2, second } });
        QStringList uids;
        for (const QVariant &v : merged)
            uids << v.toMap().value("uid").toString();
        QCOMPARE(uids, QStringList({ "2/!b-invite", "0/!shared", "2/!b1", "0/!a1", "2/!shared" }));
        QCOMPARE(merged.at(1).toMap().value("account").toInt(), 0);
        QCOMPARE(merged.at(4).toMap().value("account").toInt(), 2);

        // through a display-only list: both rows of the shared room show
        Lists l(dir("merged"), { QString(), QVariant(), QVariant() });
        l.lists->setDisplayOnly(true);
        l.lists->setRooms(merged);
        RoomModel *m = l.lists->all();
        int shared = 0;
        for (int i = 0; i < m->rowCount(); ++i)
            if (m->get(i).value("room_id").toString() == QLatin1String("!shared"))
                ++shared;
        QCOMPARE(shared, 2);
    }

    // The merged list only shows: an account's own list notifies new
    // messages and invitations, the merged one must not (they would come
    // twice) and must not write the invitations already notified.
    // Planted-bug: drop the m_displayOnly checks in distributeRooms.
    void mergedListNotifiesNothing()
    {
        Lists l(dir("quiet"), { QString(), QVariant(), QVariant() });
        l.lists->setDisplayOnly(true);
        int messages = 0, invitations = 0;
        QObject::connect(l.lists.get(), &RoomLists::newMessages, [&]() { ++messages; });
        QObject::connect(l.lists.get(), &RoomLists::invited, [&]() { ++invitations; });
        l.lists->setRooms(RoomLists::mergeAccounts({ { 0, { room("!r", { { "notifications", 0 } }) } } }));
        l.lists->setRooms(RoomLists::mergeAccounts({ { 0, { room("!r", { { "notifications", 3 } }),
                                                            room("!inv", { { "state", "invited" } }) } } }));
        QCOMPARE(messages, 0);
        QCOMPARE(invitations, 0);
        QVERIFY(l.settings.allKeys().filter("invitesNotified").isEmpty());
        // an account's own list does notify (the test's own check)
        Lists own(dir("loud"), { QString(), QVariant(), QVariant() });
        int ownMessages = 0;
        QObject::connect(own.lists.get(), &RoomLists::newMessages, [&]() { ++ownMessages; });
        own.lists->setRooms({ room("!r", { { "notifications", 0 } }) });
        own.lists->setRooms({ room("!r", { { "notifications", 3 } }) });
        QCOMPARE(ownMessages, 1);
    }

    // The core sends a room's count and its newest message apart: a count
    // that rises while the newest message is still the one before waits for
    // it (the notification showed one's own last message, dodoradio), at
    // most kNotifyLatestWaitMs. Planted-bug: announce at once in announce().
    void notificationWaitsForTheNewMessage()
    {
        Lists l(dir("waits"), { QString(), QVariant(), QVariant() });
        QStringList heard;
        QObject::connect(l.lists.get(), &RoomLists::newMessages, [&](const QString &id, const QString &, int n) {
            heard << QStringLiteral("%1:%2:%3").arg(id).arg(n).arg(l.lists->roomInfo(id).value("latest_event_id").toString());
        });
        l.lists->setRooms({ room("!r", { { "notifications", 0 }, { "latest_event_id", "$own" } }) });
        l.lists->setRooms({ room("!r", { { "notifications", 1 }, { "latest_event_id", "$own" } }) });
        QCOMPARE(heard, QStringList());
        l.lists->setRooms({ room("!r", { { "notifications", 1 }, { "latest_event_id", "$new" } }) });
        QCOMPARE(heard, QStringList({ "!r:1:$new" }));
        // with the count and the message together: at once
        l.lists->setRooms({ room("!r", { { "notifications", 2 }, { "latest_event_id", "$next" } }) });
        QCOMPARE(heard.size(), 2);
        // a message that never comes: told after the wait
        l.lists->setRooms({ room("!r", { { "notifications", 3 }, { "latest_event_id", "$next" } }) });
        QCOMPARE(heard.size(), 2);
        QTRY_COMPARE_WITH_TIMEOUT(heard.size(), 3, Keys::kNotifyLatestWaitMs + 1000);
    }

    // A notification without the room's newest message (the wait ran out:
    // a voice message still encrypted showed one's own earlier message,
    // 2026-12-17; or the newest is one's own) goes with the count, not fresh,
    // and that message is told once it is the newest: once, never one's
    // own, not after the room was read. Planted-bugs: fresh without the own
    // check in announce(); flushAwaited without m_lateLatest.insert; the
    // read branch without m_lateLatest.remove; came compared with the last
    // row instead of the posted message; flushAwaited posting "".
    void lateMessageIsToldOnce()
    {
        Lists l(dir("late"), { QString(), QVariant(), QVariant() });
        QStringList heard;
        QObject::connect(l.lists.get(), &RoomLists::newMessages, [&](const QString &id, const QString &, int n, bool fresh) {
            heard << QStringLiteral("new %1:%2:%3").arg(id).arg(n).arg(fresh ? "fresh" : "count");
        });
        QObject::connect(l.lists.get(), &RoomLists::latestCame, [&](const QString &id) { heard << "came " + id; });
        // each row a new one, as the core sends a room again (its time
        // moves on): an unchanged row is not looked at again
        int ts = 0;
        const auto set = [&](int n, const QString &latest, bool own) {
            l.lists->setRooms({ room("!r", { { "notifications", n }, { "latest_event_id", latest }, { "latest_own", own },
                                             { "ts", ++ts } }) });
        };
        set(0, "$mine", true);
        // the voice message counted, still encrypted: the newest is one's own
        set(1, "$mine", true);
        QCOMPARE(heard, QStringList());
        QTRY_COMPARE_WITH_TIMEOUT(heard, QStringList({ "new !r:1:count" }), Keys::kNotifyLatestWaitMs + 1000);
        set(1, "$voice", false);
        QCOMPARE(heard, QStringList({ "new !r:1:count", "came !r" }));
        set(1, "$voice2", false);
        QCOMPARE(heard.size(), 2);
        // a message and one's own reply in one sync: the newest is one's own
        heard.clear();
        set(2, "$reply", true);
        QCOMPARE(heard, QStringList({ "new !r:2:count" }));
        set(2, "$reply2", true);
        QCOMPARE(heard.size(), 1);
        set(2, "$theirs", false);
        QCOMPARE(heard, QStringList({ "new !r:2:count", "came !r" }));
        // rows in between do not hide it: compared with what the
        // notification was posted with (19:10 on the phone: the newest went
        // from one's own to theirs and nothing was told)
        heard.clear();
        set(3, "$again", true);
        set(3, "$again2", true);
        set(3, "$again2", false);
        QCOMPARE(heard, QStringList({ "new !r:3:count", "came !r" }));
        set(2, "$again2", false);
        set(0, "$again2", false);
        // read before the message came: nothing more
        heard.clear();
        set(3, "$mine", true);
        set(0, "$mine", true);
        set(0, "$later", false);
        QCOMPARE(heard, QStringList({ "new !r:3:count" }));
        // someone else's newest with the count: fresh
        set(1, "$hello", false);
        QCOMPARE(heard, QStringList({ "new !r:3:count", "new !r:1:fresh" }));
        // the wait ran out on someone else's older message: told only when
        // a newer one comes, not for the one it showed
        heard.clear();
        set(2, "$hello", false);
        QTRY_COMPARE_WITH_TIMEOUT(heard, QStringList({ "new !r:2:count" }), Keys::kNotifyLatestWaitMs + 1000);
        set(2, "$hello", false);
        QCOMPARE(heard.size(), 1);
        set(2, "$newer", false);
        QCOMPARE(heard, QStringList({ "new !r:2:count", "came !r" }));
    }

    // A room read while its count waits for the newest message is read:
    // the wait running out must not announce it after all, whether the
    // read came as a full sort or as a delta. Planted-bug: drop
    // m_awaitLatest.remove in noteNotifications' read branch (the full
    // sort's copy did before 0.9.4).
    void readWhileAwaitedStaysQuiet()
    {
        for (const bool delta : { false, true }) {
            Lists l(dir(delta ? "awaitdelta" : "awaitfull"), { QString(), QVariant(), QVariant() });
            QStringList heard;
            QObject::connect(l.lists.get(), &RoomLists::newMessages, [&](const QString &id, const QString &, int n) {
                heard << QStringLiteral("new %1:%2").arg(id).arg(n);
            });
            QObject::connect(l.lists.get(), &RoomLists::roomRead, [&](const QString &id) { heard << "read " + id; });
            Core core;
            core.rooms << room("!r", { { "notifications", 0 }, { "latest_event_id", "$own" } })
                       << room("!s", { { "ts", 5 } });
            QCOMPARE(l.lists->applyRooms(core.event(true, {})), RoomLists::RoomsApplied);
            core.rooms[0]["notifications"] = 1;
            QCOMPARE(l.lists->applyRooms(core.event(!delta, { "!r" })), RoomLists::RoomsApplied);
            QCOMPARE(l.lists->lastFull(), !delta);
            QCOMPARE(heard, QStringList());
            core.rooms[0]["notifications"] = 0;
            QCOMPARE(l.lists->applyRooms(core.event(!delta, { "!r" })), RoomLists::RoomsApplied);
            QCOMPARE(l.lists->lastFull(), !delta);
            QCOMPARE(heard, QStringList({ "read !r" }));
            QTest::qWait(Keys::kNotifyLatestWaitMs + 500);
            QCOMPARE(heard, QStringList({ "read !r" }));
        }
    }

    // The filter by space (the author's wish 11-10, as Element's): a
    // space's rooms show, and its subspaces' all the way down, found by the
    // space's children or by a subspace naming it as parent; invitations
    // still show; a loop of spaces ends. Planted-bugs: follow the children
    // one level only; take no parent edges; drop the invited exception.
    void spaceFilterFollowsSubspaces()
    {
        Lists l(dir("spaces"), { QString(), QVariant(), QVariant() });
        const QVariantList rooms {
            room("!top", { { "is_space", true }, { "child_ids", QStringList({ "!a", "!sub" }) } }),
            room("!sub", { { "is_space", true }, { "child_ids", QStringList({ "!b", "!top" }) } }),
            room("!claims", { { "is_space", true }, { "parents", QStringList({ "!sub" }) }, { "child_ids", QStringList({ "!c" }) } }),
            room("!other", { { "is_space", true }, { "child_ids", QStringList({ "!d" }) } }),
            room("!a"), room("!b"), room("!c"), room("!d"), room("!loose"),
            room("!inv", { { "state", "invited" } }),
        };
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!a", "!b", "!c", "!d", "!loose" }));
        int told = 0;
        QObject::connect(l.lists.get(), &RoomLists::spaceFilterChanged, [&]() { ++told; });
        l.lists->setSpaceFilter("!top");
        QCOMPARE(told, 1);
        QCOMPARE(l.lists->spaceFilterName(), QStringLiteral("!top"));
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!a", "!b", "!c" }));
        // the Spaces tab is not filtered
        QCOMPARE(l.lists->spaces()->rowCount(), 4);
        l.lists->setSpaceFilter("!other");
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!d" }));
        // a room added to the space shows at the next update
        QVariantList more = rooms;
        more[3] = room("!other", { { "is_space", true }, { "child_ids", QStringList({ "!d", "!loose" }) } });
        QCOMPARE(l.all(more), QStringList({ "!inv", "!d", "!loose" }));
        // off again: everything
        l.lists->setSpaceFilter(QString());
        QCOMPARE(l.all(more), QStringList({ "!inv", "!a", "!b", "!c", "!d", "!loose" }));
        // an unknown key is no filter
        l.lists->setSpaceFilter("!nope");
        QCOMPARE(l.lists->spaceFilter(), QString());
    }

    // The space chosen goes (left): the filter ends and says so; logged
    // out, too. Planted-bug: keep m_spaceFilter when its row is gone.
    void spaceFilterEndsWithItsSpace()
    {
        Lists l(dir("spacegone"), { QString(), QVariant(), QVariant() });
        const QVariantList rooms {
            room("!s", { { "is_space", true }, { "child_ids", QStringList({ "!a" }) } }),
            room("!a"), room("!b"),
        };
        l.all(rooms);
        l.lists->setSpaceFilter("!s");
        QCOMPARE(l.all(rooms), QStringList({ "!a" }));
        int told = 0;
        QObject::connect(l.lists.get(), &RoomLists::spaceFilterChanged, [&]() { ++told; });
        QCOMPARE(l.all({ room("!a"), room("!b") }), QStringList({ "!a", "!b" }));
        QCOMPARE(l.lists->spaceFilter(), QString());
        QCOMPARE(told, 1);
        l.all(rooms);
        l.lists->setSpaceFilter("!s");
        l.lists->clear();
        QCOMPARE(l.lists->spaceFilter(), QString());
    }

    // The filter by tag (m.tag u.*, 0.9): only the rooms that carry it,
    // and invitations; the names offered are every row's tags, sorted
    // without regard to case; it goes with the space filter; a tag no row
    // carries any more ends the filter, and so does logging out.
    // Planted-bugs: drop the invited exception; keep m_tagFilter when its
    // last room loses the tag; skip updateTagNames for a changed row.
    void tagFilterShowsTaggedRooms()
    {
        Lists l(dir("tags"), { QString(), QVariant(), QVariant() });
        const QVariantList rooms {
            room("!s", { { "is_space", true }, { "child_ids", QStringList({ "!a", "!b" }) } }),
            room("!a", { { "tags", QStringList({ "work" }) } }),
            room("!b", { { "tags", QStringList({ "Family", "work" }) } }),
            room("!c", { { "tags", QStringList({ "Family" }) } }),
            room("!d"),
            room("!inv", { { "state", "invited" } }),
        };
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!a", "!b", "!c", "!d" }));
        QCOMPARE(l.lists->tagNames(), QStringList({ "Family", "work" }));
        int told = 0, names = 0;
        QObject::connect(l.lists.get(), &RoomLists::tagFilterChanged, [&]() { ++told; });
        QObject::connect(l.lists.get(), &RoomLists::tagNamesChanged, [&]() { ++names; });
        l.lists->setTagFilter("work");
        QCOMPARE(told, 1);
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!a", "!b" }));
        // with the space filter: both
        l.lists->setSpaceFilter("!s");
        l.lists->setTagFilter("Family");
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!b" }));
        l.lists->setSpaceFilter(QString());
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!b", "!c" }));
        // a tag no row has is no filter
        l.lists->setTagFilter("nope");
        QCOMPARE(l.lists->tagFilter(), QString());
        QCOMPARE(names, 0);
        // a tag put on a room shows it at the next update, and is offered
        l.lists->setTagFilter("work");
        QVariantList more = rooms;
        more[4] = room("!d", { { "tags", QStringList({ "work", "Zebra" }) } });
        QCOMPARE(l.all(more), QStringList({ "!inv", "!a", "!b", "!d" }));
        QCOMPARE(l.lists->tagNames(), QStringList({ "Family", "work", "Zebra" }));
        QCOMPARE(names, 1);
        // the last room loses the tag: the filter ends and says so
        told = 0;
        const QVariantList untagged { room("!a"), room("!b", { { "tags", QStringList({ "Family" }) } }), room("!d") };
        QCOMPARE(l.all(untagged), QStringList({ "!a", "!b", "!d" }));
        QCOMPARE(l.lists->tagFilter(), QString());
        QCOMPARE(l.lists->tagNames(), QStringList({ "Family" }));
        QCOMPARE(told, 1);
        // logged out: no filter, no names
        l.lists->setTagFilter("Family");
        l.lists->clear();
        QCOMPARE(l.lists->tagFilter(), QString());
        QCOMPARE(l.lists->tagNames(), QStringList());
    }

    // The merged view keys rows by account: a space of one account filters
    // that account's rows only, though another shares the room id.
    // Planted-bug: match by room id instead of the row key.
    void spaceFilterInTheMergedView()
    {
        const QVariantList first {
            room("!s", { { "is_space", true }, { "child_ids", QStringList({ "!shared" }) } }),
            room("!shared", { { "ts", 5 } }),
        };
        const QVariantList second { room("!shared", { { "ts", 4 } }), room("!x", { { "ts", 3 } }) };
        Lists l(dir("mergedspace"), { QString(), QVariant(), QVariant() });
        l.lists->setDisplayOnly(true);
        const QVariantList merged = RoomLists::mergeAccounts({ { 0, first }, { 1, second } });
        l.lists->setRooms(merged);
        l.lists->setSpaceFilter("0/!s");
        RoomModel *m = l.lists->all();
        QStringList uids;
        for (int i = 0; i < m->rowCount(); ++i)
            uids << m->get(i).value("uid").toString();
        QCOMPARE(uids, QStringList({ "0/!shared" }));
    }

    // Hidden spaces and tags (0.9.3 E7): a space whose rooms are hidden
    // keeps them (and its subspaces' rooms) out of the lists, unless the
    // filter is by that space; a hidden space leaves the Spaces tab too; a
    // hidden tag keeps its rooms out unless filtered by it; invitations
    // always show; the unread count still counts them; the choice is kept
    // in the settings for the next start, under the account's prefix.
    // Planted-bugs: follow the children one level only (a subspace's room
    // stays); drop the invited exception; hide while the filter is by that
    // space; leave a hidden space in the Spaces tab; skip the tag check;
    // forget to save.
    void hiddenSpacesAndTags()
    {
        const QString d = dir("hidden");
        Lists l(d, { QString(), QVariant(), QVariant() });
        const QVariantList rooms {
            room("!top", { { "is_space", true }, { "child_ids", QStringList({ "!a", "!sub", "!inv" }) } }),
            room("!sub", { { "is_space", true }, { "child_ids", QStringList({ "!b" }) } }),
            room("!other", { { "is_space", true }, { "child_ids", QStringList({ "!c" }) } }),
            room("!a", { { "unread", 2 } }), room("!b"), room("!c"),
            room("!t", { { "tags", QStringList({ "work" }) } }),
            room("!loose"),
            room("!inv", { { "state", "invited" } }),
        };
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!a", "!b", "!c", "!t", "!loose" }));
        int told = 0;
        QObject::connect(l.lists.get(), &RoomLists::hiddenChanged, [&]() { ++told; });
        l.lists->setSpaceRoomsShown("!top", false);
        QCOMPARE(told, 1);
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!c", "!t", "!loose" }));
        // still in the Spaces tab, still counted
        QCOMPARE(l.lists->spaces()->rowCount(), 3);
        QCOMPARE(l.lists->unreadTotal(), 2);
        // the filter by that space shows them
        l.lists->setSpaceFilter("!top");
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!a", "!b" }));
        l.lists->setSpaceFilter(QString());
        // a hidden tag
        l.lists->setTagRoomsShown("work", false);
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!c", "!loose" }));
        l.lists->setTagFilter("work");
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!t" }));
        l.lists->setTagFilter(QString());
        // a hidden space: out of the Spaces tab, its rooms out of the lists
        l.lists->setSpaceHidden("!other", true);
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!loose" }));
        QCOMPARE(l.lists->spaces()->rowCount(), 2);
        // a room added to a hidden space goes at the next update
        QVariantList more = rooms;
        more[2] = room("!other", { { "is_space", true }, { "child_ids", QStringList({ "!c", "!loose" }) } });
        QCOMPARE(l.all(more), QStringList({ "!inv" }));
        // kept for the next start
        QSettings kept(d + QStringLiteral("/settings.ini"), QSettings::IniFormat);
        QCOMPARE(kept.value(Keys::kHiddenSpaceRooms).toStringList(), QStringList({ "!top" }));
        QCOMPARE(kept.value(Keys::kHiddenSpaces).toStringList(), QStringList({ "!other" }));
        QCOMPARE(kept.value(Keys::kHiddenTags).toStringList(), QStringList({ "work" }));
        // shown again: all back
        l.lists->setSpaceRoomsShown("!top", true);
        l.lists->setSpaceHidden("!other", false);
        l.lists->setTagRoomsShown("work", true);
        QCOMPARE(l.all(rooms), QStringList({ "!inv", "!a", "!b", "!c", "!t", "!loose" }));
        QCOMPARE(l.lists->spaces()->rowCount(), 3);
        // nothing hidden: no key left behind
        QSettings after(d + QStringLiteral("/settings.ini"), QSettings::IniFormat);
        QVERIFY(!after.contains(Keys::kHiddenSpaceRooms) && !after.contains(Keys::kHiddenTags));
    }

    // The merged view hides by each account's own choice: a space hidden
    // in one account hides that account's rows only, though another
    // account has a room of the same id.
    // Planted-bug: match the hidden space by room id across accounts.
    void hiddenSpacesInTheMergedView()
    {
        const QVariantList first {
            room("!s", { { "is_space", true }, { "child_ids", QStringList({ "!shared" }) } }),
            room("!shared", { { "ts", 5 } }),
        };
        const QVariantList second { room("!shared", { { "ts", 4 } }), room("!x", { { "ts", 3 } }) };
        Lists l(dir("mergedhidden"), { QString(), QVariant(), QVariant() });
        l.lists->setDisplayOnly(true);
        RoomLists::Hidden h;
        h.spaceRooms.insert("!s");
        l.lists->setHiddenOf({ { 0, h } });
        l.lists->setRooms(RoomLists::mergeAccounts({ { 0, first }, { 1, second } }));
        RoomModel *m = l.lists->all();
        QStringList uids;
        for (int i = 0; i < m->rowCount(); ++i)
            uids << m->get(i).value("uid").toString();
        QCOMPARE(uids, QStringList({ "1/!shared", "1/!x" }));
    }

    // The merged view's requests to join: every account's, each with its
    // account, so the page answers through the right one; a room both
    // accounts moderate keeps one request per account.
    // Planted-bug: leave "account" out, or keep only the first account's
    // request where both have the same room and user.
    void knocksCarryTheirAccount()
    {
        Lists a(dir("knock-a"), { QString(), QVariant(), QVariant() });
        Lists b(dir("knock-b"), { QString(), QVariant(), QVariant() });
        const QVariantMap request { { "event_id", "$k" }, { "user_id", "@bob:x" }, { "name", "Bob" }, { "seen", true } };
        a.lists->setKnockRequests({ { "room_id", "!shared" }, { "room_name", "Shared" }, { "is_space", false },
                                    { "requests", QVariantList{ request } } });
        b.lists->setKnockRequests({ { "room_id", "!shared" }, { "room_name", "Shared" }, { "is_space", false },
                                    { "requests", QVariantList{ request } } });
        b.lists->setKnockRequests({ { "room_id", "!space" }, { "room_name", "Space" }, { "is_space", true },
                                    { "requests", QVariantList{ QVariantMap{ { "event_id", "$s" }, { "user_id", "@eve:y" }, { "seen", true } } } } });
        const QVariantList all = RoomLists::knocksOfAccounts({ { 0, a.lists->knockRequests() }, { 3, b.lists->knockRequests() } });
        QCOMPARE(all.size(), 3);
        QStringList seen;
        for (const QVariant &v : all) {
            const QVariantMap r = v.toMap();
            QVERIFY(r.contains("account"));
            seen << QString::number(r.value("account").toInt()) + "/" + r.value("room_id").toString() + "/" + r.value("user_id").toString();
        }
        QCOMPARE(seen, QStringList({ "0/!shared/@bob:x", "3/!shared/@bob:x", "3/!space/@eve:y" }));
        QCOMPARE(all.at(2).toMap().value("is_space").toBool(), true);
        QVERIFY(RoomLists::knocksOfAccounts({ { 0, {} } }).isEmpty());
    }

    // --- the inbox (0.9) ---

    static QVariantMap mention(const QString &id, qint64 ts, const QString &name = QString())
    {
        return QVariantMap { { "event_id", id }, { "sender", "@ann:x" }, { "name", name }, { "ts", ts }, { "preview", "hi" } };
    }
    static QStringList keysOf(const QVariantList &items)
    {
        QStringList keys;
        for (const QVariant &v : items)
            keys << v.toMap().value("key").toString();
        return keys;
    }

    // Every kind in one list, newest first, an invitation without a time
    // on top; a mention carries its room, sender and preview, a request
    // its reason, an invitation its own.
    // Planted-bug: leave out the rows' "inbox" (only invitations and
    // requests show), or sort oldest first. Planted-bug: the invitation's
    // reason read from "reason" (the row's is "invite_reason").
    void inboxCollectsEveryKind()
    {
        Lists l(dir("inbox-kinds"), { QString(), QVariant(), QVariant() });
        l.lists->setRooms({
            room("!r", { { "name", "Room" }, { "inbox", QVariantList { mention("$m2", 200, "Ann"), mention("$m1", 100) } } }),
            room("!i", { { "state", "invited" }, { "inviter", "Bob" }, { "invite_reason", "join us" } }),
            room("!q"),
        });
        l.lists->setKnockRequests({ { "room_id", "!q" }, { "room_name", "Q" }, { "is_space", false },
                                    { "requests", QVariantList { QVariantMap { { "event_id", "$k" }, { "user_id", "@eve:y" },
                                                                               { "reason", "let me in" }, { "ts", 150 } } } } });
        const QVariantList items = l.lists->inbox();
        QCOMPARE(keysOf(items), QStringList({ "invite/!i", "mention/$m2", "knock/!q/@eve:y", "mention/$m1" }));
        const QVariantMap m = items.at(1).toMap();
        QCOMPARE(m.value("kind").toString(), QStringLiteral("mention"));
        QCOMPARE(m.value("room_id").toString(), QStringLiteral("!r"));
        QCOMPARE(m.value("room_name").toString(), QStringLiteral("Room"));
        QCOMPARE(m.value("name").toString(), QStringLiteral("Ann"));
        QCOMPARE(m.value("preview").toString(), QStringLiteral("hi"));
        // no name looked up yet: the id
        QCOMPARE(items.at(3).toMap().value("name").toString(), QStringLiteral("@ann:x"));
        QCOMPARE(items.at(0).toMap().value("name").toString(), QStringLiteral("Bob"));
        QCOMPARE(items.at(0).toMap().value("reason").toString(), QStringLiteral("join us"));
        QCOMPARE(items.at(2).toMap().value("preview").toString(), QStringLiteral("let me in"));
        QCOMPARE(items.at(2).toMap().value("name").toString(), QStringLiteral("@eve:y"));
    }

    // The invitations among the inbox's items, for the account list's dot
    // (0.9.4 D19): mentions and requests do not count, and the count
    // follows an invitation answered.
    // Planted-bug: count every item, or count the rows instead of the inbox.
    void inboxCountsInvitations()
    {
        Lists l(dir("inbox-invites"), { QString(), QVariant(), QVariant() });
        QCOMPARE(l.lists->invitations(), 0);
        l.lists->setRooms({
            room("!r", { { "inbox", QVariantList { mention("$m", 100) } } }),
            room("!i", { { "state", "invited" }, { "inviter", "Bob" } }),
            room("!j", { { "state", "invited" }, { "is_dm", true } }),
        });
        l.lists->setKnockRequests({ { "room_id", "!r" }, { "room_name", "R" }, { "is_space", false },
                                    { "requests", QVariantList { QVariantMap { { "event_id", "$k" }, { "user_id", "@eve:y" },
                                                                               { "reason", QString() }, { "ts", 150 } } } } });
        QCOMPARE(l.lists->inbox().size(), 4);
        QCOMPARE(l.lists->invitations(), 2);
        QCOMPARE(RoomLists::inviteCount(QVariantList()), 0);
        l.lists->setRooms({ room("!r"), room("!i"), room("!j", { { "state", "invited" }, { "is_dm", true } }) });
        QCOMPARE(l.lists->invitations(), 1);
    }

    // Read: the core's next row has no mention, and the inbox empties at
    // once, with its signal; a request answered goes the same way.
    // Planted-bug: update the inbox only when the requests change (a
    // mention read stays in the inbox).
    void inboxEmptiesWhenRead()
    {
        Lists l(dir("inbox-read"), { QString(), QVariant(), QVariant() });
        QSignalSpy changed(l.lists.get(), &RoomLists::inboxChanged);
        l.lists->setRooms({ room("!r", { { "inbox", QVariantList { mention("$m", 5) } } }) });
        QCOMPARE(l.lists->inbox().size(), 1);
        QCOMPARE(changed.count(), 1);
        l.lists->setRooms({ room("!r", { { "inbox", QVariantList() } }) });
        QVERIFY(l.lists->inbox().isEmpty());
        QCOMPARE(changed.count(), 2);
        // another update with nothing for the inbox: no signal
        l.lists->setRooms({ room("!r", { { "ts", 9 } }) });
        QCOMPARE(changed.count(), 2);
        l.lists->clear();
        QVERIFY(l.lists->inbox().isEmpty());
    }

    // A mention tapped leaves at once and stays out across a restart
    // while the core still lists it; once the core drops it (read), it is
    // forgotten, so the settings do not grow.
    // Planted-bug: keep the tapped ids only in memory, or never prune them.
    void inboxDismissedMentions()
    {
        const QString d = dir("inbox-dismiss");
        const QVariantList rows { room("!r", { { "inbox", QVariantList { mention("$a", 2), mention("$b", 1) } } }) };
        {
            Lists l(d, { QString(), QVariant(), QVariant() });
            l.lists->setRooms(rows);
            l.lists->dismissInbox("$a");
            QCOMPARE(keysOf(l.lists->inbox()), QStringList({ "mention/$b" }));
        }
        QSettings kept(d + QStringLiteral("/settings.ini"), QSettings::IniFormat);
        QCOMPARE(kept.value(Keys::kInboxDismissed).toStringList(), QStringList({ "$a" }));
        // a new process, the same settings (Lists clears them: made by hand)
        QSettings settings(d + QStringLiteral("/settings.ini"), QSettings::IniFormat);
        RoomLists again(&settings);
        again.setRooms(rows);
        QCOMPARE(keysOf(again.inbox()), QStringList({ "mention/$b" }));
        again.setRooms({ room("!r", { { "inbox", QVariantList { mention("$b", 1) } } }) });
        QVERIFY(!settings.contains(Keys::kInboxDismissed));
    }

    // The merged view's inbox: every account's items with their account,
    // newest first across the accounts.
    // Planted-bug: put the accounts one after the other (an old mention of
    // the first account above a new one of the second), or drop "account".
    void inboxOfAccountsMerges()
    {
        Lists a(dir("inbox-a"), { QString(), QVariant(), QVariant() });
        Lists b(dir("inbox-b"), { QString(), QVariant(), QVariant() });
        a.lists->setRooms({ room("!r", { { "inbox", QVariantList { mention("$old", 10) } } }) });
        b.lists->setRooms({ room("!s", { { "inbox", QVariantList { mention("$new", 20) } } }),
                            room("!i", { { "state", "invited" } }) });
        const QVariantList all = RoomLists::inboxOfAccounts({ { 0, a.lists->inbox() }, { 4, b.lists->inbox() } });
        QCOMPARE(keysOf(all), QStringList({ "invite/!i", "mention/$new", "mention/$old" }));
        QCOMPARE(all.at(0).toMap().value("account").toInt(), 4);
        QCOMPARE(all.at(1).toMap().value("account").toInt(), 4);
        QCOMPARE(all.at(2).toMap().value("account").toInt(), 0);
        QVERIFY(RoomLists::inboxOfAccounts({ { 0, {} } }).isEmpty());
        // the merged list itself keeps no inbox (each account's has it)
        Lists merged(dir("inbox-merged"), { QString(), QVariant(), QVariant() });
        merged.lists->setDisplayOnly(true);
        merged.lists->setRooms(RoomLists::mergeAccounts({ { 0, { room("!r", { { "inbox", QVariantList { mention("$x", 1) } } }) } } }));
        QVERIFY(merged.lists->inbox().isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestRoomSort)
#include "tst_roomsort.moc"
