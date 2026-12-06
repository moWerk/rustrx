// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RUSTRX_LOGANONYMISER_H
#define RUSTRX_LOGANONYMISER_H

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <functional>

// The debug log as it is shared (the testing room and the share sheet):
// who and where replaced by numbers that stay the same within one shared
// log, so a reader can still follow "user2 called in room1" without
// learning who or which room (the author, 12-03). The log on the phone
// stays as it was written. Pure: the text in, the text out.
//
//  - one's own accounts: me, me2, ... (in the order given)
//  - other user IDs user1, rooms room1, aliases alias1, events event1,
//    mxc media media1, device IDs (where a key names them: the app
//    knows no own device ID; and after a user in a MatrixRTC member ID,
//    user1:device1, the native calls' log) device1, servers server1; the same in a URL,
//    percent-encoded or not
//  - matrix.org's servers and matrix.to stay recognisable (kKeptServers)
//  - removed: IPv4/IPv6 addresses [ip], e-mail addresses [email], phone
//    numbers [phone], paths under the home folder (or a memory card's)
//    [file] with the file's extension only, URL query strings ?[cut],
//    and the text in quotes after a name-ish key, in a list of readers,
//    as the chat trace's row or as a room's name in the unread counts
//    ([cut])
// Tokens are cut where the log is written (DebugLog::redact).
namespace LogAnonymiser {

// servers kept as they are: big and public, so naming them tells nothing
// about the person and helps with federation questions
inline bool keptServer(const QString &host)
{
    static const QStringList kKeptServers = { QStringLiteral("matrix.org"), QStringLiteral("matrix.to") };
    const QString h = host.toLower();
    for (const QString &k : kKeptServers)
        if (h == k || h.endsWith(QLatin1Char('.') + k))
            return true;
    return false;
}

namespace detail {

// a server name as Matrix has it: a host name with at least one dot,
// localhost, or an IP in brackets; an optional port
static const char kServer[] =
    "(?:\\[[0-9A-Fa-f:.]+\\]|[A-Za-z0-9](?:[A-Za-z0-9-]*[A-Za-z0-9])?(?:\\.[A-Za-z0-9](?:[A-Za-z0-9-]*[A-Za-z0-9])?)*)(?::[0-9]{1,5})?";
// ':' as it is, or percent-encoded in a URL
static const char kSep[] = "(?::|%3[Aa])";

inline bool isServer(const QString &s)
{
    if (s.startsWith(QLatin1Char('[')))
        return true;
    const QString host = s.section(QLatin1Char(':'), 0, 0);
    if (host == QLatin1String("localhost"))
        return true;
    // a dot and a letter: no version number, no plain number
    if (!host.contains(QLatin1Char('.')))
        return false;
    for (const QChar c : host)
        if (c.isLetter())
            return true;
    return false;
}

inline QString replaceEach(const QString &text, const QRegularExpression &re,
                           const std::function<QString(const QRegularExpressionMatch &)> &with)
{
    QString out;
    int last = 0;
    QRegularExpressionMatchIterator it = re.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += text.midRef(last, m.capturedStart() - last);
        out += with(m);
        last = m.capturedEnd();
    }
    if (last == 0)
        return text;
    out += text.midRef(last);
    return out;
}

inline QRegularExpression re(const QString &pattern, bool caseless = false)
{
    QRegularExpression r(pattern, caseless ? QRegularExpression::CaseInsensitiveOption
                                           : QRegularExpression::NoPatternOption);
    r.optimize();
    return r;
}

// a percent-encoded sigil or colon read as itself, so an ID in a URL
// gets the number it has elsewhere
inline QString decoded(QString s)
{
    s.replace(QLatin1String("%3A"), QLatin1String(":")).replace(QLatin1String("%3a"), QLatin1String(":"));
    s.replace(QLatin1String("%40"), QLatin1String("@")).replace(QLatin1String("%21"), QLatin1String("!"));
    s.replace(QLatin1String("%23"), QLatin1String("#")).replace(QLatin1String("%24"), QLatin1String("$"));
    return s;
}

class Names
{
public:
    QString number(const QString &kind, const QString &key)
    {
        QHash<QString, QString> &names = m_names[kind];
        const auto found = names.constFind(key);
        if (found != names.constEnd())
            return found.value();
        const QString name = kind + QString::number(names.size() + 1);
        names.insert(key, name);
        return name;
    }
    void own(const QStringList &users)
    {
        int n = 0;
        for (const QString &u : users) {
            if (u.isEmpty() || m_own.contains(u))
                continue;
            m_own.insert(u, n == 0 ? QStringLiteral("me") : QStringLiteral("me") + QString::number(n + 1));
            ++n;
        }
    }
    QString user(const QString &id)
    {
        const auto own = m_own.constFind(id);
        if (own != m_own.constEnd())
            return own.value();
        return number(QStringLiteral("user"), id);
    }
    QString server(const QString &s)
    {
        if (keptServer(s.section(QLatin1Char(':'), 0, 0)))
            return s;
        // one server with or without the default port, in any case
        return number(QStringLiteral("server"), s.toLower());
    }
    void sawServer(const QString &s) { if (isServer(s)) server(s); }
    void sawLocalpart(const QString &part, const QString &name)
    {
        if (part.size() >= 4 && !m_localparts.contains(part))
            m_localparts.insert(part, name);
    }
    // a room's or event's opaque part, for where it stands without its sigil
    void sawOpaque(const QString &part, const QString &name) { m_opaque.insert(part, name); }
    QHash<QString, QString> servers() const { return m_names.value(QStringLiteral("server")); }
    QHash<QString, QString> localparts() const { return m_localparts; }
    QHash<QString, QString> opaque() const { return m_opaque; }

private:
    QHash<QString, QHash<QString, QString>> m_names;
    QHash<QString, QString> m_own;
    QHash<QString, QString> m_localparts;
    QHash<QString, QString> m_opaque;
};

// replaces every whole-word occurrence of the keys, longest first (a
// server's subdomain before the server)
inline QString replaceWords(const QString &text, const QHash<QString, QString> &words, const QString &before,
                            const QString &after, bool caseless = true)
{
    QStringList keys = words.keys();
    std::sort(keys.begin(), keys.end(), [](const QString &a, const QString &b) {
        return a.size() != b.size() ? a.size() > b.size() : a < b;
    });
    QString out = text;
    for (const QString &k : keys) {
        if (k.isEmpty() || words.value(k) == k)
            continue;
        const QRegularExpression r(before + QRegularExpression::escape(k) + after,
                                   caseless ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption);
        const QString name = words.value(k);
        out = replaceEach(out, r, [&](const QRegularExpressionMatch &) { return name; });
    }
    return out;
}

} // namespace detail

// `ownUsers`: the user IDs of one's own accounts, the shown one first
inline QString anonymise(const QString &text, const QStringList &ownUsers)
{
    using namespace detail;
    const QString server = QString::fromLatin1(kServer);
    const QString sep = QString::fromLatin1(kSep);
    Names names;
    names.own(ownUsers);
    for (const QString &u : ownUsers) {
        const int colon = u.indexOf(QLatin1Char(':'));
        if (u.startsWith(QLatin1Char('@')) && colon > 1) {
            names.sawLocalpart(u.mid(1, colon - 1), names.user(u));
            names.sawServer(u.mid(colon + 1));
        }
    }
    QString out = text;

    // paths under the home folder or on a memory card: the extension only
    // (file:///home/... too; a QML file's :line:column after it goes along)
    // a name may have spaces: up to its first extension where there is
    // one on the line, else up to the first space
    static const QRegularExpression home = re(QStringLiteral(
        "(?:file://)?(?:/home/|/run/media/|~/)(?:[^\\n\"'<>,;]{0,200}?\\.[A-Za-z0-9]{1,8}(?=$|[\\s\"'<>,;:)\\]])"
        "|[^\\s\"'<>,;:()\\[\\]{}]*)"));
    out = replaceEach(out, home, [](const QRegularExpressionMatch &m) {
        static const QRegularExpression ext(QStringLiteral("\\.([A-Za-z0-9]{1,8})$"));
        const QString last = m.captured(0).section(QLatin1Char('/'), -1);
        const QRegularExpressionMatch e = ext.match(last);
        return QStringLiteral("[file]") + (e.hasMatch() && e.capturedStart() > 0 ? QLatin1Char('.') + e.captured(1) : QString());
    });

    // e-mail addresses, before the user IDs (both have an @)
    static const QRegularExpression email = re(QStringLiteral(
        "(?<![\\w.+-])[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\\.[A-Za-z0-9-]+)*\\.[A-Za-z]{2,}(?![\\w-])"));
    out = replaceEach(out, email, [](const QRegularExpressionMatch &) { return QStringLiteral("[email]"); });

    // mxc://server/id, and the same media in a download or thumbnail URL
    const QRegularExpression mxc = re(QStringLiteral("mxc://(") + server + QStringLiteral(")/([A-Za-z0-9_-]+)"));
    out = replaceEach(out, mxc, [&](const QRegularExpressionMatch &m) {
        names.sawServer(m.captured(1));
        return names.number(QStringLiteral("media"), m.captured(1).toLower() + QLatin1Char('/') + m.captured(2));
    });
    const QRegularExpression mediaUrl = re(QStringLiteral(
        "(/_matrix/(?:media/(?:v3|r0|v1)|client/v1/media)/(?:download|thumbnail)/)(") + server
        + QStringLiteral(")/([A-Za-z0-9_-]+)"));
    out = replaceEach(out, mediaUrl, [&](const QRegularExpressionMatch &m) {
        names.sawServer(m.captured(2));
        return m.captured(1) + names.number(QStringLiteral("media"), m.captured(2).toLower() + QLatin1Char('/') + m.captured(3));
    });

    // user IDs: @localpart:server, %40localpart%3Aserver in a URL; also
    // after "_", as in MatrixRTC's state keys "_@u:server_DEVICE_m.call"
    // (review 12)
    const QRegularExpression user = re(QStringLiteral("(?<![A-Za-z0-9\\]])(?:@|%40)([A-Za-z0-9._=+-]+)") + sep
                                       + QStringLiteral("(") + server + QStringLiteral(")"));
    out = replaceEach(out, user, [&](const QRegularExpressionMatch &m) {
        if (!isServer(m.captured(2)))
            return m.captured(0);
        const QString id = QLatin1Char('@') + m.captured(1) + QLatin1Char(':') + m.captured(2);
        names.sawServer(m.captured(2));
        return names.user(id);
    });

    // room IDs (!opaque:server, or room version 12's !opaque alone) and
    // event IDs ($opaque, older ones with :server); without a server only
    // when long enough for one (a "$1" or "!=" stays)
    auto opaque = [&](QChar sigil, const QString &encoded, const QString &kind) {
        const QString lit = QRegularExpression::escape(QString(sigil));
        const QRegularExpression r = re(QStringLiteral("(?<![\\w") + lit + QStringLiteral("])(?:") + lit + QLatin1Char('|')
                                        + encoded + QStringLiteral(")([A-Za-z0-9+_=-]+)(?:") + sep
                                        + QStringLiteral("(") + server + QStringLiteral("))?"));
        out = replaceEach(out, r, [&](const QRegularExpressionMatch &m) {
            const QString host = m.captured(2);
            const bool withServer = !host.isEmpty() && isServer(host);
            if (!withServer && m.captured(1).size() < 16)
                return m.captured(0);
            const QString name = names.number(kind, withServer ? m.captured(1) + QLatin1Char(':') + host.toLower() : m.captured(1));
            if (m.captured(1).size() >= 16)
                names.sawOpaque(m.captured(1), name);
            if (withServer) {
                names.sawServer(host);
                return name;
            }
            // ":12" after it is no server: the ID alone, the rest stays
            return name + m.captured(0).mid(m.capturedEnd(1) - m.capturedStart(0));
        });
    };
    opaque(QLatin1Char('!'), QStringLiteral("%21"), QStringLiteral("room"));
    opaque(QLatin1Char('$'), QStringLiteral("%24"), QStringLiteral("event"));

    // aliases: #name:server (no HTML entity, no colour)
    const QRegularExpression alias = re(QStringLiteral("(?<![\\w&#])(?:#|%23)([^\\s:#\"'<>,;()\\[\\]{}/%]+)") + sep
                                        + QStringLiteral("(") + server + QStringLiteral(")"));
    out = replaceEach(out, alias, [&](const QRegularExpressionMatch &m) {
        if (!isServer(m.captured(2)))
            return m.captured(0);
        names.sawServer(m.captured(2));
        return names.number(QStringLiteral("alias"), m.captured(1) + QLatin1Char(':') + m.captured(2).toLower());
    });

    // device IDs, where a key names them: device_id=X, "device_id": "X",
    // DeviceId("X"), device_ids: ["X", "Y"], device=X (the native calls'
    // media attach)
    static const QRegularExpression deviceKey = re(QStringLiteral(
        "\\b([a-z_]*device_ids?|deviceIds?|from_device|DeviceId|OwnedDeviceId|device)(\"?\\s*[=:(]\\s*(?:Some\\()?)(\\[[^\\]]*\\]|\"[^\"]*\"|[A-Za-z0-9_+/=-]+)"));
    out = replaceEach(out, deviceKey, [&](const QRegularExpressionMatch &m) {
        static const QRegularExpression token(QStringLiteral("[A-Za-z0-9_+/=-]{4,}"));
        static const QStringList words = { QStringLiteral("None"), QStringLiteral("Some"), QStringLiteral("null"),
                                           QStringLiteral("true"), QStringLiteral("false") };
        const QString value = replaceEach(m.captured(3), token, [&](const QRegularExpressionMatch &t) {
            return words.contains(t.captured(0)) ? t.captured(0) : names.number(QStringLiteral("device"), t.captured(0));
        });
        return m.captured(1) + m.captured(2) + value;
    });

    // devices listed under their user, the user a name by now: the crypto
    // store's missing_devices_by_user={"user1": {"X", "Y"}}
    static const QRegularExpression devicesOfUser = re(QStringLiteral("(\"(?:me\\d*|user\\d+)\":\\s*\\{)([^{}]*)(\\})"));
    out = replaceEach(out, devicesOfUser, [&](const QRegularExpressionMatch &m) {
        static const QRegularExpression quoted(QStringLiteral("\"([A-Za-z0-9_+/=-]{4,})\""));
        const QString value = replaceEach(m.captured(2), quoted, [&](const QRegularExpressionMatch &t) {
            return QLatin1Char('"') + names.number(QStringLiteral("device"), t.captured(1)) + QLatin1Char('"');
        });
        return m.captured(1) + value + m.captured(3);
    });

    // MatrixRTC's member IDs (native calls, core rtc.rs): a user ID with its
    // device after it, "@u:server:DEVICE" or "@u:server/DEVICE", and the
    // call's slot label "!room:server/m.call#room/DEVICE"; the user is a
    // name by now, so the device follows "me", "user1" or "#room/". A device
    // ID has a capital or a digit, a URL's path word after a user does not
    // (".../profile/user1/displayname")
    static const QRegularExpression memberDevice = re(QStringLiteral(
        "\\b((?:me\\d*|user\\d+)[:/]|#room/)([A-Za-z0-9]{6,})\\b"));
    out = replaceEach(out, memberDevice, [&](const QRegularExpressionMatch &m) {
        static const QRegularExpression placeholder(QStringLiteral("^(?:server|room|user|me|device|event|media|alias)\\d*$"));
        static const QRegularExpression capitalOrDigit(QStringLiteral("[A-Z0-9]"));
        if (placeholder.match(m.captured(2)).hasMatch() || !capitalOrDigit.match(m.captured(2)).hasMatch())
            return m.captured(0);
        return m.captured(1) + names.number(QStringLiteral("device"), m.captured(2));
    });
    // and in a call membership's state key, "_user1_DEVICE_m.call"
    static const QRegularExpression stateKeyDevice = re(QStringLiteral(
        "(?<![A-Za-z0-9])((?:me\\d*|user\\d+)_)([A-Za-z0-9]{4,})(?=_m\\.call)"));
    out = replaceEach(out, stateKeyDevice, [&](const QRegularExpressionMatch &m) {
        return m.captured(1) + names.number(QStringLiteral("device"), m.captured(2));
    });

    // URL hosts, then servers named by a key
    const QRegularExpression urlHost = re(QStringLiteral("\\b([A-Za-z][A-Za-z0-9+.-]*://(?:\\[cut\\]@)?)(") + server
                                          + QStringLiteral(")"));
    out = replaceEach(out, urlHost, [&](const QRegularExpressionMatch &m) {
        if (!isServer(m.captured(2)))
            return m.captured(0);
        return m.captured(1) + names.server(m.captured(2));
    });
    const QRegularExpression serverKey = re(QStringLiteral(
        "\\b(server|server_name|servers|host|homeserver|via|origin|destination)(\"?\\s*[=:]\\s*(?:Some\\()?\"?)(") + server
        + QStringLiteral(")"));
    out = replaceEach(out, serverKey, [&](const QRegularExpressionMatch &m) {
        if (!isServer(m.captured(3)))
            return m.captured(0);
        return m.captured(1) + m.captured(2) + names.server(m.captured(3));
    });

    // the servers seen anywhere above where they stand alone ("your server
    // (example.org)"); a server's :port goes with it
    out = replaceWords(out, names.servers(), QStringLiteral("(?<![\\w.@-])"), QStringLiteral("(?![\\w-]|\\.[\\w])"));
    // one's own local part alone (a folder or a collection named after
    // it), as it is written: other people's could be any word ("info")
    out = replaceWords(out, names.localparts(), QStringLiteral("(?<![\\w.@])"), QStringLiteral("(?![\\w:])"), false);
    out = replaceWords(out, names.opaque(), QStringLiteral("(?<![\\w+=-])"), QStringLiteral("(?![\\w+=-])"), false);

    // addresses: IPv4 (with its port), IPv6 (with "::" or all eight parts,
    // so neither a time like 22:30:23 nor a Rust path::like_this)
    static const QRegularExpression ipv4 = re(QStringLiteral(
        "(?<![\\w.])(?:(?:25[0-5]|2[0-4]\\d|1?\\d?\\d)\\.){3}(?:25[0-5]|2[0-4]\\d|1?\\d?\\d)(?::\\d{1,5})?(?![\\w]|\\.\\d)"));
    out = replaceEach(out, ipv4, [](const QRegularExpressionMatch &) { return QStringLiteral("[ip]"); });
    static const QRegularExpression ipv6 = re(QStringLiteral(
        "\\[?(?<![\\w:.])(?:[0-9A-Fa-f]{0,4}:){2,7}[0-9A-Fa-f]{0,4}(?:%[\\w]+)?(?![\\w:])\\]?(?::\\d{1,5})?"));
    out = replaceEach(out, ipv6, [](const QRegularExpressionMatch &m) {
        const QString s = m.captured(0);
        const bool shape = s.contains(QLatin1String("::")) || s.count(QLatin1Char(':')) >= 7;
        bool digit = false;
        for (const QChar c : s)
            digit = digit || c.isDigit();
        return shape && digit && s.size() >= 3 ? QStringLiteral("[ip]") : s;
    });

    // phone numbers: international form only (+ and 7 to 15 digits), or
    // after a key that names one; plain numbers (ms, sizes) stay
    static const QRegularExpression phone = re(QStringLiteral("(?<![\\w+])\\+[1-9](?:[ -]?\\d){6,14}(?![\\w])"));
    out = replaceEach(out, phone, [](const QRegularExpressionMatch &) { return QStringLiteral("[phone]"); });
    static const QRegularExpression phoneKey = re(QStringLiteral("\\b(msisdn|phone|tel)(\"?\\s*[=:]\\s*\"?)\\+?\\d[\\d -]{5,}\\d"), true);
    out = replaceEach(out, phoneKey, [](const QRegularExpressionMatch &m) {
        return m.captured(1) + m.captured(2) + QStringLiteral("[phone]");
    });

    // query strings left (DebugLog::redact cuts those after a scheme)
    static const QRegularExpression query = re(QStringLiteral("(?<=[\\w/])\\?(?!\\[cut\\])(?=[\\w.%-]+=)[^\\s#\"'<>)]*"));
    out = replaceEach(out, query, [](const QRegularExpressionMatch &) { return QStringLiteral("?[cut]"); });

    // the safety net under the call sites (which log no names): what is
    // quoted after a key that holds a name or a text
    static const QRegularExpression nameKey = re(QStringLiteral(
        "\\b((?:display_?name|displayname|room_name|sender_name|name|topic|body|formatted_body|caption|title|reason|text|filename|file_name|alt_text)\"?\\s*[=:]\\s*(?:Some\\()?)\"(?:[^\"\\\\]|\\\\.)*\""),
        true);
    out = replaceEach(out, nameKey, [](const QRegularExpressionMatch &m) {
        return m.captured(1) + QStringLiteral("\"[cut]\"");
    });
    // names in a list after a key that holds people ("rb": who read it,
    // in an older test build's lines)
    static const QRegularExpression nameList = re(QStringLiteral(
        "\\b((?:rb|read_by|readers|names|members)\\s*[=:]\\s*)\\[([^\\]\\n]*)\\]"));
    out = replaceEach(out, nameList, [](const QRegularExpressionMatch &m) {
        static const QRegularExpression quoted(QStringLiteral("\"(?:[^\"\\\\]|\\\\.)*\""));
        return m.captured(1) + QLatin1Char('[')
                + replaceEach(m.captured(2), quoted, [](const QRegularExpressionMatch &) { return QStringLiteral("\"[cut]\""); })
                + QLatin1Char(']');
    });
    // the core's unread counts by room name (sync.rs, debug:
    // `rooms=Name:nc0/hc0/nu3/nn0 Other room:nc...`)
    static const QRegularExpression countNames = re(QStringLiteral(
        "(rooms=|/nn\\d+ )[^\\n]*?(?=:nc\\d+/hc\\d+/nu\\d+/nn\\d+)"));
    out = replaceEach(out, countNames, [](const QRegularExpressionMatch &m) {
        return m.captured(1) + QStringLiteral("[cut]");
    });
    // the chat trace's top row (ChatTrace.qml, dev only: `top=3 "the
    // row's first 16 characters"`), names and message texts in older logs
    static const QRegularExpression chatRow = re(QStringLiteral("\\b(top=-?\\d+ )\"(?:[^\"\\\\]|\\\\.)*\""));
    out = replaceEach(out, chatRow, [](const QRegularExpressionMatch &m) {
        return m.captured(1) + QStringLiteral("\"[cut]\"");
    });
    return out;
}

} // namespace LogAnonymiser

#endif
