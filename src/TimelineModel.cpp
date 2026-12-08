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
#include "TimelineModel.h"
#include "Blurhash.h"
#include "Perf.h"
#include "Twemoji.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QImageReader>
#include <QRegularExpression>
#include <QSet>
#include <QTextBoundaryFinder>
#include <QVector>

namespace {

const QRegularExpression &imgTag()
{
    static const QRegularExpression re(QStringLiteral("<img\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
    return re;
}

// The reply fallbacks (<mx-reply>...</mx-reply>) removed, each element
// to its own close, nested ones within it, as an HTML parser reads them
// (audit UC12: one greedy match from the first open to the last close
// hid the text between two of them). An open without its close stays,
// an unknown tag whose text shows, as before. One pass.
QString withoutReplyFallback(const QString &html)
{
    static const QLatin1String open("<mx-reply>"), close("</mx-reply>");
    if (html.indexOf(open, 0, Qt::CaseInsensitive) < 0)
        return html;
    // the next open and close at or after a place, each looked up again
    // only once the place has passed it (audit UC9: a search per tag from
    // every open was quadratic)
    int nextOpen = -2, nextClose = -2;
    auto openAt = [&](int i) {
        if (nextOpen != -1 && nextOpen < i)
            nextOpen = html.indexOf(open, i, Qt::CaseInsensitive);
        return nextOpen;
    };
    auto closeAt = [&](int i) {
        if (nextClose != -1 && nextClose < i)
            nextClose = html.indexOf(close, i, Qt::CaseInsensitive);
        return nextClose;
    };
    QString out;
    int last = 0;
    int from = openAt(0);
    while (from >= 0) {
        out += html.midRef(last, from - last);
        int depth = 0;
        int i = from;
        bool closed = false;
        for (;;) {
            const int o = openAt(i);
            const int c = closeAt(i);
            if (c < 0)
                break;
            if (o >= 0 && o < c) {
                ++depth;
                i = o + open.size();
                continue;
            }
            i = c + close.size();
            if (--depth <= 0) {
                closed = true;
                break;
            }
        }
        if (!closed) {
            // unclosed: the rest as it is
            out += html.midRef(from);
            return out;
        }
        last = i;
        from = openAt(last);
    }
    out += html.midRef(last);
    return out;
}

// An attribute value with its entities decoded, as HTML reads it: the
// five named ones StyledText knows, &apos; and numeric ones (audit UC11:
// an href kept "&amp;" and so opened another address than was sent).
// Other named ones stay as written.
QString decodedValue(const QString &v)
{
    if (!v.contains(QLatin1Char('&')))
        return v;
    static const QRegularExpression entity(QStringLiteral("&(?:#(x[0-9a-fA-F]+|[0-9]+)|(lt|gt|amp|quot|apos|nbsp));"),
                                           QRegularExpression::CaseInsensitiveOption);
    QString out;
    int at = 0;
    QRegularExpressionMatchIterator e = entity.globalMatch(v);
    while (e.hasNext()) {
        const QRegularExpressionMatch m = e.next();
        out += v.midRef(at, m.capturedStart() - at);
        at = m.capturedEnd();
        if (m.capturedLength(1)) {
            const QString n = m.captured(1);
            const uint code = n.startsWith(QLatin1Char('x'), Qt::CaseInsensitive) ? n.mid(1).toUInt(nullptr, 16) : n.toUInt();
            if (code > 0 && code <= 0x10FFFF)
                out += QString::fromUcs4(&code, 1);
            continue;
        }
        const QString name = m.captured(2).toLower();
        out += name == QLatin1String("lt") ? QChar('<') : name == QLatin1String("gt") ? QChar('>')
             : name == QLatin1String("amp") ? QChar('&') : name == QLatin1String("quot") ? QChar('"')
             : name == QLatin1String("apos") ? QChar('\'') : QChar(0xA0);
    }
    out += v.midRef(at);
    return out;
}

// An attribute of a tag ("<name ...>"), read as HTML reads it: names,
// each with an optional = and a value quoted either way or bare, the
// first of a name counting. A quoted value is never read for names (audit
// UC12: the first textual match could sit inside another attribute's
// value, title="href='...'", or be data-href). One pass, no expression.
// `found` says whether the tag has the attribute at all.
QString attribute(const QString &tag, const QString &name, bool *found = nullptr)
{
    if (found)
        *found = false;
    const int n = tag.endsWith(QLatin1Char('>')) ? tag.size() - 1 : tag.size();
    auto space = [](QChar c) { return c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\n')
                                      || c == QLatin1Char('\r') || c == QLatin1Char('\f'); };
    int i = tag.startsWith(QLatin1Char('<')) ? 1 : 0;
    // the tag's own name
    while (i < n && !space(tag.at(i)) && tag.at(i) != QLatin1Char('>') && tag.at(i) != QLatin1Char('/'))
        ++i;
    while (i < n) {
        while (i < n && (space(tag.at(i)) || tag.at(i) == QLatin1Char('/')))
            ++i;
        if (i >= n || tag.at(i) == QLatin1Char('>'))
            break;
        const int nameStart = i;
        // a name runs to white space, =, > or / (the first may be =)
        ++i;
        while (i < n && !space(tag.at(i)) && tag.at(i) != QLatin1Char('=') && tag.at(i) != QLatin1Char('>')
               && tag.at(i) != QLatin1Char('/'))
            ++i;
        const QStringRef attrName = tag.midRef(nameStart, i - nameStart);
        while (i < n && space(tag.at(i)))
            ++i;
        QStringRef value;
        bool hasValue = false;
        if (i < n && tag.at(i) == QLatin1Char('=')) {
            ++i;
            while (i < n && space(tag.at(i)))
                ++i;
            hasValue = true;
            if (i < n && (tag.at(i) == QLatin1Char('"') || tag.at(i) == QLatin1Char('\''))) {
                const QChar quote = tag.at(i++);
                const int start = i;
                while (i < n && tag.at(i) != quote)
                    ++i;
                // unclosed (the tag ended at a ">" inside it): no value,
                // and nothing after it is read
                if (i >= n)
                    return QString();
                value = tag.midRef(start, i - start);
                ++i;
            } else {
                const int start = i;
                while (i < n && !space(tag.at(i)) && tag.at(i) != QLatin1Char('>'))
                    ++i;
                value = tag.midRef(start, i - start);
            }
        }
        if (attrName.compare(name, Qt::CaseInsensitive) == 0) {
            if (found)
                *found = true;
            return hasValue ? decodedValue(value.toString()) : QString();
        }
    }
    return QString();
}

bool hasAttribute(const QString &tag, const QString &name)
{
    bool found = false;
    attribute(tag, name, &found);
    return found;
}

}

TimelineModel::TimelineModel(QObject *parent)
    : QAbstractListModel(parent)
{
    const char *names[] = { "id", "kind", "event_id", "txn_id", "sender", "sender_name", "is_own", "ts",
                            "editable", "highlight", "send_state", "type", "body", "html", "edited",
                            "reactions", "reply_to", "thread_root", "thread", "mime", "size", "w", "h", "has_thumb",
                            "filename", "duration", "geo_uri", "media_path", "thumb_path", "read_by",
                            "caption", "shield", "shared_by", "shared_by_name", "answers", "max_selections", "disclosed", "ended", "upload_done", "upload_total",
                            "emotes", "body_html", "caption_html", "thread_html", "send_error", "own_read",
                            "sender_ambiguous", "blurhash", "blur_url", "voice", "read_markers", "sender_avatar", "read_by_ids", "local_echo",
                            "live", "live_until", "located_at", "spoiler", "send_error_users", "server_notice", "send_error_devices",
                            "items", "gallery_media", "gallery_thumbs" };
    int role = Qt::UserRole + 1;
    for (const char *n : names) {
        m_roles.insert(role, QByteArray(n));
        m_keys.insert(role, QString::fromLatin1(n));
        m_roleOf.insert(QString::fromLatin1(n), role);
        ++role;
    }
    m_htmlRole = m_roleOf.value(QStringLiteral("html"));
    m_reactionsRole = m_roleOf.value(QStringLiteral("reactions"));
    m_replyRole = m_roleOf.value(QStringLiteral("reply_to"));
    m_emotesRole = m_roleOf.value(QStringLiteral("emotes"));
    m_mediaRole = m_roleOf.value(QStringLiteral("media_path"));
    m_thumbRole = m_roleOf.value(QStringLiteral("thumb_path"));
    m_galleryMediaRole = m_roleOf.value(QStringLiteral("gallery_media"));
    m_galleryThumbsRole = m_roleOf.value(QStringLiteral("gallery_thumbs"));
    m_blurRole = m_roleOf.value(QStringLiteral("blur_url"));
    m_bodyHtmlRole = m_roleOf.value(QStringLiteral("body_html"));
    m_captionHtmlRole = m_roleOf.value(QStringLiteral("caption_html"));
    m_threadHtmlRole = m_roleOf.value(QStringLiteral("thread_html"));
}

int TimelineModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_items.size();
}

QVariant TimelineModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_items.size())
        return QVariant();
    const QVariantMap item = m_items.at(index.row()).toMap();
    if (role == m_mediaRole)
        return m_media.value(item.value(QStringLiteral("event_id")).toString());
    if (role == m_thumbRole)
        return m_thumbs.value(item.value(QStringLiteral("event_id")).toString());
    if (role == m_galleryMediaRole || role == m_galleryThumbsRole)
        return galleryPaths(item, role == m_galleryThumbsRole);
    if (role == m_htmlRole)
        return m_plainText ? QString() : cachedHtml(item);
    if (role == m_reactionsRole)
        return cachedReactions(item);
    if (role == m_emotesRole)
        return cachedEmotes(item);
    if (role == m_replyRole)
        return cachedReply(item);
    if (role == m_bodyHtmlRole)
        return cachedBody(item);
    if (role == m_captionHtmlRole)
        return cachedCaption(item);
    if (role == m_threadHtmlRole)
        return cachedThread(item);
    // the blur while the picture loads, checked here (Blurhash.h)
    if (role == m_blurRole)
        return Blurhash::url(item.value(QStringLiteral("blurhash")).toString());
    return item.value(m_keys.value(role));
}

QHash<int, QByteArray> TimelineModel::roleNames() const
{
    return m_roles;
}

// QML reads a role at every binding that names it (Qt does not keep the
// values), so the rendering is done once per row and kept by the row's id
TimelineModel::Rendered &TimelineModel::rendered(const QVariantMap &item) const
{
    return m_rendered[item.value(QStringLiteral("id")).toString()];
}

QString TimelineModel::cachedHtml(const QVariantMap &item) const
{
    Rendered &r = rendered(item);
    if (!r.hasHtml) {
        r.html = renderHtml(item.value(QStringLiteral("html")).toString(), emojiHeightOf(item), false, true);
        r.hasHtml = true;
    }
    return r.html;
}

QVariant TimelineModel::cachedReply(const QVariantMap &item) const
{
    Rendered &r = rendered(item);
    if (!r.hasReply) {
        r.reply = renderReply(item.value(QStringLiteral("reply_to")));
        r.hasReply = true;
    }
    return r.reply;
}

QVariantList TimelineModel::cachedReactions(const QVariantMap &item) const
{
    Rendered &r = rendered(item);
    if (!r.hasReactions) {
        r.reactions = renderReactions(item.value(QStringLiteral("reactions")).toList());
        r.hasReactions = true;
    }
    return r.reactions;
}

QVariantList TimelineModel::cachedEmotes(const QVariantMap &item) const
{
    Rendered &r = rendered(item);
    if (!r.hasEmotes) {
        r.emotes = emotesOf(item);
        r.hasEmotes = true;
    }
    return r.emotes;
}

// A plain body as StyledText: an emote as "name text", text and notices
// with their addresses linked, both with Twemoji; other types have none
QString TimelineModel::cachedBody(const QVariantMap &item) const
{
    Rendered &r = rendered(item);
    if (!r.hasBody) {
        QString type = item.value(QStringLiteral("type")).toString();
        if (type.isEmpty())
            type = QStringLiteral("text");
        const QString body = item.value(QStringLiteral("body")).toString();
        if (type == QLatin1String("emote")) {
            QString name = item.value(QStringLiteral("sender_name")).toString();
            if (name.isEmpty())
                name = item.value(QStringLiteral("sender")).toString();
            r.body = Twemoji::inHtml(StyledText::escaped(name + QLatin1Char(' ') + body), m_emoteSize);
        } else if (type == QLatin1String("text") || type == QLatin1String("notice")) {
            if (body.contains(QLatin1String("```")))
                r.body = fencedBody(body, m_emoteSize);
            if (r.body.isEmpty())
                r.body = Twemoji::inHtml(StyledText::linkified(body), emojiHeightOf(item));
        }
        r.hasBody = true;
    }
    return r.body;
}

// The languages the highlighter knows (qml/code-blocks.js), by the names
// senders give them (a fence's info string, Markdown's "language-x"
// class): only one of these reaches the html role, whatever was sent.
QString TimelineModel::codeLanguage(const QString &named)
{
    static const QHash<QString, QString> names {
        { "rust", "rust" }, { "rs", "rust" },
        { "c", "c" }, { "h", "c" },
        { "cpp", "cpp" }, { "c++", "cpp" }, { "cc", "cpp" }, { "cxx", "cpp" }, { "hpp", "cpp" },
        { "python", "python" }, { "py", "python" }, { "python3", "python" },
        { "javascript", "js" }, { "js", "js" }, { "jsx", "js" }, { "mjs", "js" },
        { "typescript", "ts" }, { "ts", "ts" }, { "tsx", "ts" },
        { "qml", "qml" },
        { "java", "java" }, { "kotlin", "kotlin" }, { "kt", "kotlin" },
        { "go", "go" }, { "golang", "go" },
        { "csharp", "csharp" }, { "cs", "csharp" }, { "c#", "csharp" },
        { "swift", "swift" },
        { "sh", "sh" }, { "bash", "sh" }, { "shell", "sh" }, { "zsh", "sh" }, { "console", "sh" },
        { "fish", "sh" },
        { "json", "json" }, { "yaml", "yaml" }, { "yml", "yaml" }, { "toml", "toml" }, { "ini", "toml" },
        { "sql", "sql" }, { "lua", "lua" }, { "ruby", "ruby" }, { "rb", "ruby" },
        { "php", "php" }, { "html", "xml" }, { "xml", "xml" }, { "svg", "xml" },
        { "css", "css" }, { "diff", "diff" }, { "patch", "diff" },
        { "nix", "nix" }, { "dockerfile", "sh" }, { "makefile", "sh" }, { "cmake", "sh" },
    };
    return names.value(named.trimmed().toLower().left(16));
}

QString TimelineModel::codeOpen(const QString &language)
{
    QString open = QLatin1String(kCodeOpen);
    if (!language.isEmpty())
        open += QLatin1String(kCodeLangOpen) + language + QLatin1String(kCodeLangClose);
    return open;
}

// A plain body (a client that sent no HTML) with its ``` fences as code
// blocks, as CommonMark has them: a line of three or more backticks, at
// most three spaces in front and no backtick after them, opens one; a
// line of at least as many alone closes it, or the end of the text does.
// The lines between the blocks linkified with Twemoji, as a plain body.
// Empty when there is no block.
QString TimelineModel::fencedBody(const QString &body, int emojiHeight)
{
    static const QRegularExpression open(QStringLiteral("^ {0,3}(`{3,})[ \\t]*([^`\\s]*)[^`]*$"));
    static const QRegularExpression close(QStringLiteral("^ {0,3}(`{3,})[ \\t]*$"));
    QString out;
    QStringList run;      // the lines since the last fence
    int fence = 0;        // the open fence's backticks, 0 outside a block
    bool any = false;
    QString language;     // the open block's (its fence's info string)
    // the text between blocks, without the empty lines next to them
    auto text = [&]() {
        while (!run.isEmpty() && run.first().trimmed().isEmpty())
            run.removeFirst();
        while (!run.isEmpty() && run.last().trimmed().isEmpty())
            run.removeLast();
        if (!run.isEmpty())
            out += Twemoji::inHtml(StyledText::linkified(run.join(QLatin1Char('\n'))), emojiHeight);
        run.clear();
    };
    auto block = [&]() {
        out += codeOpen(language) + StyledText::escaped(run.join(QLatin1Char('\n'))) + QLatin1String(kCodeClose);
        run.clear();
        any = true;
    };
    for (const QString &line : body.split(QLatin1Char('\n'))) {
        if (fence == 0) {
            const QRegularExpressionMatch m = open.match(line);
            if (m.hasMatch()) {
                text();
                fence = m.capturedLength(1);
                language = codeLanguage(m.captured(2));
                continue;
            }
        } else {
            const QRegularExpressionMatch m = close.match(line);
            if (m.hasMatch() && m.capturedLength(1) >= fence) {
                block();
                fence = 0;
                continue;
            }
        }
        run << line;
    }
    if (fence > 0)
        block();
    else
        text();
    return any ? out : QString();
}

// the text sent with a picture, a video or a file, its addresses linked
QString TimelineModel::cachedCaption(const QVariantMap &item) const
{
    Rendered &r = rendered(item);
    if (!r.hasCaption) {
        r.caption = StyledText::linkified(item.value(QStringLiteral("caption")).toString());
        r.hasCaption = true;
    }
    return r.caption;
}

// a thread's latest reply in one line, "sender: text", or nothing
QString TimelineModel::cachedThread(const QVariantMap &item) const
{
    Rendered &r = rendered(item);
    if (!r.hasThread) {
        const QVariantMap t = item.value(QStringLiteral("thread")).toMap();
        const QString sender = t.value(QStringLiteral("latest_sender_name")).toString();
        if (!sender.isEmpty())
            r.thread = StyledText::escaped(sender) + QLatin1String(": ")
                       + Twemoji::inHtml(StyledText::escaped(StyledText::oneLine(t.value(QStringLiteral("latest_body")).toString())),
                                         m_smallEmojiSize);
        r.hasThread = true;
    }
    return r.thread;
}

void TimelineModel::forget(const QVariant &item)
{
    m_rendered.remove(item.toMap().value(QStringLiteral("id")).toString());
}

// the roles whose values differ between two versions of a row, with the
// ones made from them; no roles (all of them) when a key without a role
// changed
QVector<int> TimelineModel::changedRoles(const QVariantMap &from, const QVariantMap &to) const
{
    QVector<int> roles;
    bool unknown = false;
    auto add = [&](int role) {
        if (!roles.contains(role))
            roles << role;
    };
    auto note = [&](const QString &key) {
        const int role = m_roleOf.value(key, -1);
        if (role < 0) {
            unknown = true;
            return;
        }
        add(role);
        if (role == m_htmlRole || role == m_reactionsRole)
            add(m_emotesRole);
        if (key == QLatin1String("type") || key == QLatin1String("body")
                || key == QLatin1String("sender_name") || key == QLatin1String("sender"))
            add(m_bodyHtmlRole);
        if (key == QLatin1String("caption"))
            add(m_captionHtmlRole);
        if (key == QLatin1String("thread"))
            add(m_threadHtmlRole);
        if (key == QLatin1String("blurhash"))
            add(m_blurRole);
        // the media are looked up by the event's id (a gallery's items by
        // it and their index)
        if (key == QLatin1String("event_id")) {
            add(m_mediaRole);
            add(m_thumbRole);
        }
        if (key == QLatin1String("event_id") || key == QLatin1String("items")) {
            add(m_galleryMediaRole);
            add(m_galleryThumbsRole);
        }
    };
    for (auto it = from.constBegin(); it != from.constEnd(); ++it)
        if (it.value() != to.value(it.key()))
            note(it.key());
    for (auto it = to.constBegin(); it != to.constEnd(); ++it)
        if (!from.contains(it.key()))
            note(it.key());
    return unknown ? QVector<int>() : roles;
}

QVariantMap TimelineModel::withMedia(QVariantMap item) const
{
    const QString id = item.value("event_id").toString();
    item.insert("media_path", m_media.value(id));
    item.insert("thumb_path", m_thumbs.value(id));
    if (item.contains("items")) {
        item.insert("gallery_media", galleryPaths(item, false));
        item.insert("gallery_thumbs", galleryPaths(item, true));
    }
    if (item.contains("html"))
        item.insert("html", cachedHtml(item));
    if (item.contains("reactions"))
        item.insert("reactions", cachedReactions(item));
    if (item.contains("reply_to"))
        item.insert("reply_to", cachedReply(item));
    if (item.contains("blurhash"))
        item.insert("blur_url", Blurhash::url(item.value("blurhash").toString()));
    return item;
}

// A message's HTML as Text.StyledText (Qt 5.6) takes it. The spec's tags
// that StyledText knows pass, without attributes (with one it would not
// know them either); the others become the nearest it can draw, or only
// their text: em is italic, a quote italic in its own paragraph, a line a
// row of dashes, table cells a " | " row, colours (data-mx-color, #rrggbb)
// a font colour. A spoiler's text is covered: a row of full blocks as long
// as each of its lines, each a link to rustrx:spoiler that the room shows it on (shown: the
// text as it is, when the reader tapped it).
// Links keep only the spec's schemes (and matrix:); an address in the
// text, outside a link, code and a covered spoiler, is linked as in a
// plain body (emitSegment). Custom emoji (an <img>
// with an mxc:// address) become the cached picture at a little more than
// the text's height, their name until it is there; every other picture
// becomes its name, so a message cannot make the phone fetch from any
// address. A reply's quoted fallback (<mx-reply>) goes. A message that
// would draw more than kMaxDrawn characters is kTooLong instead.
// With codeMarks (the message itself, not its quote) a <pre> outside a
// spoiler becomes a code block: the tags open around it closed before it
// and opened again after it, between them kCodeOpen, the code's text
// escaped (tags inside it dropped, a <br> a new line, no Twemoji, a
// spoiler's characters covered by blocks) and kCodeClose; a <code>
// outside one stays a bare <code>. Without it a <pre> passes bare and a
// <code> keeps only its text, as StyledText takes them.
QString TimelineModel::renderHtml(const QString &html, int emojiHeight, bool spoilersShown, bool codeMarks) const
{
    if (emojiHeight <= 0)
        emojiHeight = m_emoteSize;
    if (html.isEmpty())
        return html;
    static const QRegularExpression tagRe(QStringLiteral("<(/?)([a-zA-Z][a-zA-Z0-9-]*)([^>]*)>"));
    static const QRegularExpression colourRe(QStringLiteral("^#[0-9a-fA-F]{6}$"));
    static const QRegularExpression schemeRe(QStringLiteral("^(https?|ftp|mailto|magnet|matrix):"),
                                             QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression namedEntity(QStringLiteral("&[a-zA-Z]+;"));
    static const QRegularExpression entityRe(QStringLiteral("&#(x[0-9a-fA-F]+|[0-9]+);|&apos;"));
    static const QSet<QString> plain = {
        QStringLiteral("b"), QStringLiteral("strong"), QStringLiteral("i"), QStringLiteral("u"),
        QStringLiteral("p"), QStringLiteral("pre"), QStringLiteral("ul"), QStringLiteral("ol"),
        QStringLiteral("li"), QStringLiteral("h1"), QStringLiteral("h2"), QStringLiteral("h3"),
        QStringLiteral("h4"), QStringLiteral("h5"), QStringLiteral("h6") };

    const QString in = withoutReplyFallback(html);

    // the text between tags: numeric entities decoded (StyledText knows
    // only the named few), then escaped again where needed. A bare "<" or
    // ">" here is text, not a tag (tagRe took those): StyledText would
    // still read "< img src=...>" as a picture, so it is escaped.
    auto text = [&](const QStringRef &t) {
        QString seg = t.toString();
        seg.replace(QLatin1Char('<'), QLatin1String("&lt;"));
        seg.replace(QLatin1Char('>'), QLatin1String("&gt;"));
        if (!seg.contains(QLatin1Char('&')))
            return seg;
        QString res;
        int at = 0;
        QRegularExpressionMatchIterator e = entityRe.globalMatch(seg);
        while (e.hasNext()) {
            const QRegularExpressionMatch m = e.next();
            res += seg.midRef(at, m.capturedStart() - at);
            at = m.capturedEnd();
            uint code = '\'';
            if (m.capturedLength(1)) {
                const QString n = m.captured(1);
                code = n.startsWith(QLatin1Char('x')) ? n.mid(1).toUInt(nullptr, 16) : n.toUInt();
            }
            if (code == '<') res += QLatin1String("&lt;");
            else if (code == '>') res += QLatin1String("&gt;");
            else if (code == '&') res += QLatin1String("&amp;");
            else if (code > 0 && code <= 0x10FFFF) res += QString::fromUcs4(&code, 1);
        }
        res += seg.midRef(at);
        // a bare "&" escaped (audit UC10): StyledText read from it to the
        // next ";" or space and, at a space, drew what it read as text,
        // tags included. One that starts a named entity stays (StyledText
        // knows five and drops the rest, as before).
        static const QRegularExpression bare(QStringLiteral("&(?![a-zA-Z][a-zA-Z0-9]*;)"));
        res.replace(bare, QStringLiteral("&amp;"));
        return res;
    };

    // open: what was emitted for it (opened again after a code block);
    // code: the <pre> of a code block; codeHides: a spoiler inside one
    struct Open { QString name; QString close; bool hides; bool list; QString open; bool code; bool codeHides; };
    QVector<Open> stack;
    // how many of each name are open: a close with none open is dropped
    // without a walk down the stack (audit UC9)
    QHash<QString, int> openCount;
    int hidden = 0;        // inside a spoiler: its text is not shown
    // what StyledText will draw, in characters (audit UC1): the text, one
    // per picture or break, and for each list item the indent of 6 per
    // open list (Qt's tabsize) and its bullet or number
    qint64 drawn = 0;
    int lists = 0;
    int covered = 0;       // the characters of its line so far, one block each
    bool coveredLine = false;   // a line of it has been covered already
    QString out;
    bool inCode = false;   // inside a code block: its text goes to codeText
    int codeHidden = 0;    // inside a spoiler inside it
    QString codeText;
    QString codeLang;      // the block's language (<code class="language-x">)
    // text in a code block: as escaped, no Twemoji; a spoiler's covered
    // character by character, its lines kept
    auto codeAdd = [&](const QString &s) {
        if (codeHidden) {
            for (const uint c : QString(s).replace(namedEntity, QStringLiteral("x")).toUcs4())
                codeText += c == '\n' ? QChar('\n') : QChar(0x2588);
        } else {
            codeText += s;
        }
        drawn += s.size();
    };
    auto emit_ = [&](const QString &s) { if (!hidden) out += s; };
    // text between tags, its emoji as Twemoji pictures
    auto emitText = [&](const QString &s) {
        if (inCode)
            codeAdd(s);
        else if (!hidden)
            drawn += s.size(), out += Twemoji::inHtml(s, emojiHeight);
        else
            covered += QString(s).replace(namedEntity, QStringLiteral("x")).toUcs4().size();
    };
    // what a stretch of text reads as, character for character, with where
    // each character starts in it: entities decoded as text() and StyledText
    // take them (numeric ones, the five named ones StyledText knows and
    // &apos;); one it drops, or an unknown name, reads as a space, so no
    // address runs through it
    auto decoded = [&](const QStringRef &t, QVector<int> *at) {
        static const QRegularExpression entity(QStringLiteral("^&(?:#(x[0-9a-fA-F]+|[0-9]+)|([a-zA-Z][a-zA-Z0-9]*));"));
        QString plainText;
        for (int i = 0; i < t.size();) {
            at->append(i);
            const QRegularExpressionMatch m = t.at(i) == QLatin1Char('&')
                    ? entity.match(t.string()->mid(t.position() + i, qMin(40, t.size() - i))) : QRegularExpressionMatch();
            if (!m.hasMatch()) {
                plainText += t.at(i++);
                continue;
            }
            i += m.capturedLength();
            uint code = ' ';
            if (m.capturedLength(1)) {
                const QString n = m.captured(1);
                const uint c = n.startsWith(QLatin1Char('x')) ? n.mid(1).toUInt(nullptr, 16) : n.toUInt();
                if (c > 0 && c <= 0x10FFFF)
                    code = c;
            } else {
                const QString n = m.captured(2);
                code = n == QLatin1String("lt") ? '<' : n == QLatin1String("gt") ? '>' : n == QLatin1String("amp") ? '&'
                     : n == QLatin1String("quot") ? '"' : n == QLatin1String("apos") ? '\''
                     : n == QLatin1String("nbsp") ? 0xA0 : ' ';
            }
            // a character past the first 16 bits: both halves start here
            const QString c = QString::fromUcs4(&code, 1);
            for (int k = 1; k < c.size(); ++k)
                at->append(at->last());
            plainText += c;
        }
        at->append(t.size());
        return plainText;
    };
    // text between tags with its addresses as links, as a plain body has
    // them (StyledText::addressEnd on what the text reads as). The link's
    // text is text() of the address as sent, its href the address as read.
    // Not in a link, a code block, inline code or a spoiler: there the
    // text is the text alone, as before. The tags are not drawn: drawn
    // counts the text only.
    auto emitSegment = [&](const QStringRef &t) {
        if (inCode || hidden || openCount.value(QStringLiteral("a")) > 0
                || openCount.value(QStringLiteral("code")) > 0 || openCount.value(QStringLiteral("pre")) > 0
                || (t.indexOf(QLatin1Char(':')) < 0 && t.indexOf(QLatin1Char('.')) < 0 && t.indexOf(QLatin1Char('&')) < 0)) {
            emitText(text(t));
            return;
        }
        // QStringRef::mid is Qt 5.8; the phone has 5.6
        auto sub = [&](int a, int n) { return QStringRef(t.string(), t.position() + a, n); };
        QVector<int> at;
        const QString s = decoded(t, &at);
        int from = 0;
        for (int i = 0; i < s.size();) {
            QString href;
            const int end = StyledText::addressEnd(s, i, &href);
            if (end < 0) {
                ++i;
                continue;
            }
            emitText(text(sub(from, at.at(i) - from)));
            out += QLatin1String("<a href=\"") + StyledText::hrefSafe(href) + QLatin1String("\">");
            emitText(text(sub(at.at(i), at.at(end) - at.at(i))));
            out += QLatin1String("</a>");
            from = at.at(end);
            i = end;
        }
        emitText(text(sub(from, t.size() - from)));
    };
    // the blocks for a spoiler's line so far
    auto cover = [&]() {
        out += QStringLiteral("<a href=\"%1\">%2</a>").arg(QLatin1String(kSpoilerLink), QString(covered, QChar(0x2588)));
        drawn += covered;
        covered = 0;
        coveredLine = true;
    };
    auto closeTop = [&]() {
        const Open o = stack.takeLast();
        --openCount[o.name];
        if (o.codeHides)
            --codeHidden;
        if (o.code) {
            // the new line after <pre> and before </pre> is not the code's
            if (codeText.startsWith(QLatin1Char('\n')))
                codeText.remove(0, 1);
            if (codeText.endsWith(QLatin1Char('\n')))
                codeText.chop(1);
            out += codeOpen(codeLang) + codeText + QLatin1String(kCodeClose);
            codeLang.clear();
            ++drawn;
            codeText.clear();
            inCode = false;
            // the ones open around it go on after it
            for (const Open &a : stack)
                out += a.open;
            return;
        }
        if (o.list)
            --lists;
        if (o.hides && --hidden == 0) {
            // an empty spoiler still shows that there is one
            if (covered > 0 || !coveredLine)
                covered = qMax(covered, 1), cover();
            coveredLine = false;
        }
        emit_(o.close);
    };

    int last = 0;
    QRegularExpressionMatchIterator it = tagRe.globalMatch(in);
    while (it.hasNext()) {
        if (drawn > kMaxDrawn)
            return QLatin1String(kTooLong);
        const QRegularExpressionMatch m = it.next();
        emitSegment(in.midRef(last, m.capturedStart() - last));
        last = m.capturedEnd();
        const bool closing = m.capturedLength(1) > 0;
        const QString name = m.captured(2).toLower();
        const QString tag = m.captured();

        if (closing) {
            if (openCount.value(name) <= 0)
                continue;   // a close without its open: dropped
            // the walk ends at most where the closes it makes end
            int i = stack.size() - 1;
            while (i >= 0 && stack.at(i).name != name)
                --i;
            if (i < 0)
                continue;   // a close without its open: dropped
            while (stack.size() > i)
                closeTop();
            continue;
        }

        // inside a code block: only its text and lines; every other tag
        // is kept on the stack for its close, drawing nothing
        if (inCode) {
            if (name == QLatin1String("br") || name == QLatin1String("hr")) {
                codeAdd(QStringLiteral("\n"));
            } else if (name == QLatin1String("img")) {
                QString alt = attribute(tag, QStringLiteral("alt"));
                if (alt.isEmpty())
                    alt = attribute(tag, QStringLiteral("title"));
                codeAdd(StyledText::escaped(alt));
            } else {
                // the language, from the <code> in it (CommonMark's class)
                if (name == QLatin1String("code") && codeLang.isEmpty()) {
                    const QString cls = attribute(tag, QStringLiteral("class"));
                    static const QRegularExpression langRe(QStringLiteral("(?:^|\\s)language-(\\S+)"));
                    const QRegularExpressionMatch lm = langRe.match(cls);
                    if (lm.hasMatch())
                        codeLang = codeLanguage(lm.captured(1));
                }
                const bool spoiler = !spoilersShown && (name == QLatin1String("span") || name == QLatin1String("font"))
                                     && hasAttribute(tag, QStringLiteral("data-mx-spoiler"));
                if (spoiler)
                    ++codeHidden;
                ++openCount[name];
                stack.append(Open { name, QString(), false, false, QString(), false, spoiler });
            }
            continue;
        }

        // a code block: what is open closed before it (opened again after)
        if (codeMarks && !hidden && name == QLatin1String("pre")) {
            for (int i = stack.size() - 1; i >= 0; --i)
                out += QString(stack.at(i).close).remove(QLatin1String("<br>")).remove(QLatin1String(" | "));
            inCode = true;
            ++openCount[name];
            stack.append(Open { name, QString(), false, false, QString(), true, false });
            continue;
        }

        // the ones without content
        if (name == QLatin1String("br")) {
            // inside a spoiler: its line so far as blocks, then the break
            if (hidden && covered > 0)
                cover();
            out += QStringLiteral("<br>");
            ++drawn;
            continue;
        }
        if (name == QLatin1String("hr")) {
            if (!hidden) drawn += 7;
            emit_(QStringLiteral("<br>―――――<br>"));
            continue;
        }
        if (name == QLatin1String("img")) {
            if (hidden) { ++covered; continue; }   // a picture: one block
            const QString src = attribute(tag, QStringLiteral("src"));
            const auto e = m_emotes.constFind(src);
            if (src.startsWith(QLatin1String("mxc://")) && e != m_emotes.constEnd()) {
                const int h = m_emoteSize;
                const int w = e->size.height() > 0 ? qRound(h * qreal(e->size.width()) / e->size.height()) : h;
                emit_(QStringLiteral("<img src=\"file://%1\" width=\"%2\" height=\"%3\" align=\"middle\">")
                          .arg(e->path.toHtmlEscaped()).arg(w).arg(h));
                ++drawn;
            } else {
                QString alt = attribute(tag, QStringLiteral("alt"));
                if (alt.isEmpty())
                    alt = attribute(tag, QStringLiteral("title"));
                // decoded (attribute()), so escaped whole (audit UC10)
                drawn += alt.size();
                emit_(StyledText::escaped(alt));
            }
            continue;
        }

        Open o { name, QString(), false, false, QString(), false, false };
        QString open;
        if (plain.contains(name)) {
            // the tags themselves, bare
            open = QLatin1Char('<') + name + QLatin1Char('>');
            o.close = QStringLiteral("</") + name + QLatin1Char('>');
            if (!hidden) {
                if (name == QLatin1String("ul") || name == QLatin1String("ol"))
                    o.list = true, ++lists;
                else if (name == QLatin1String("li"))
                    drawn += 6 * lists + 4;
                else if (name == QLatin1String("p") || name.startsWith(QLatin1Char('h')))
                    ++drawn;   // a paragraph's or heading's line
            }
        } else if (name == QLatin1String("em")) {
            open = QStringLiteral("<i>"); o.close = QStringLiteral("</i>");
        } else if (name == QLatin1String("blockquote")) {
            open = QStringLiteral("<p><i>"); o.close = QStringLiteral("</i></p>");
        } else if (name == QLatin1String("a")) {
            const QString href = attribute(tag, QStringLiteral("href"));
            if (schemeRe.match(href).hasMatch()) {
                open = QStringLiteral("<a href=\"%1\">").arg(StyledText::hrefSafe(href));
                o.close = QStringLiteral("</a>");
            }
        } else if (name == QLatin1String("span") || name == QLatin1String("font")) {
            if (!spoilersShown && hasAttribute(tag, QStringLiteral("data-mx-spoiler"))) {
                o.hides = true;
                ++hidden;
            } else {
                QString colour = attribute(tag, QStringLiteral("data-mx-color"));
                if (colour.isEmpty() && name == QLatin1String("font"))
                    colour = attribute(tag, QStringLiteral("color"));
                if (colourRe.match(colour).hasMatch()) {
                    open = QStringLiteral("<font color=\"%1\">").arg(colour);
                    o.close = QStringLiteral("</font>");
                }
            }
        } else if (name == QLatin1String("td") || name == QLatin1String("th")) {
            o.close = QStringLiteral(" | ");
        } else if (name == QLatin1String("tr") || name == QLatin1String("div")) {
            o.close = QStringLiteral("<br>");
        } else if (name == QLatin1String("caption") || name == QLatin1String("summary")) {
            open = QStringLiteral("<b>"); o.close = QStringLiteral("</b><br>");
        } else if (codeMarks && name == QLatin1String("code")) {
            open = QStringLiteral("<code>"); o.close = QStringLiteral("</code>");
        }
        // anything else (code, del, s, sup, sub, table, details, unknown):
        // its text only
        o.open = open;
        emit_(open);
        ++openCount[o.name];
        stack.append(o);
    }
    emitSegment(in.midRef(last));
    while (!stack.isEmpty())
        closeTop();
    return drawn > kMaxDrawn ? QLatin1String(kTooLong) : out;
}

// A reaction with a custom emoji has its mxc address as the key (MSC4027):
// it gets "emote", the cached picture, when there is one. Any other gets
// "label", its key as StyledText with Twemoji, cut when long.
QVariantList TimelineModel::renderReactions(const QVariantList &reactions) const
{
    QVariantList out = reactions;
    for (QVariant &v : out) {
        QVariantMap r = v.toMap();
        const QString key = r.value("key").toString();
        if (key.startsWith(QLatin1String("mxc://"))) {
            const auto e = m_emotes.constFind(key);
            r.insert("emote", e != m_emotes.constEnd() ? QStringLiteral("file://") + e->path : QString());
        } else {
            const QString shown = key.size() > Keys::kReactionKeyMax ? key.left(Keys::kReactionKeyMax - 1) + QChar(0x2026) : key;
            r.insert("label", Twemoji::inHtml(StyledText::escaped(shown), m_smallEmojiSize));
        }
        v = r;
    }
    return out;
}

// the quoted original of a reply: its HTML rendered like a message's
QVariant TimelineModel::renderReply(const QVariant &reply) const
{
    if (!reply.isValid())
        return reply;
    QVariantMap r = reply.toMap();
    if (r.contains("html"))
        // the quote's text is smaller
        r.insert("html", renderHtml(r.value("html").toString(), qRound(m_emoteSize * 0.75)));
    return r;
}

// the custom emoji an item shows that are not cached: asked for once
void TimelineModel::askEmotes(const QVariantMap &item)
{
    QStringList wanted;
    const QString html = item.value("html").toString()
                         + item.value("reply_to").toMap().value("html").toString();
    if (html.contains(QLatin1String("mxc://"))) {
        QRegularExpressionMatchIterator it = imgTag().globalMatch(html);
        while (it.hasNext()) {
            const QString src = attribute(it.next().captured(), QStringLiteral("src"));
            if (src.startsWith(QLatin1String("mxc://")))
                wanted << src;
        }
    }
    for (const QVariant &v : item.value("reactions").toList()) {
        const QString key = v.toMap().value("key").toString();
        if (key.startsWith(QLatin1String("mxc://")))
            wanted << key;
    }
    // the first kMaxEmotesPerItem distinct ones only (audit FFI-2: one
    // message could ask some 2000); the rest stay their names. Counted
    // before the cached ones are left out, so the same ones are asked
    // whenever the item comes again
    wanted.removeDuplicates();
    if (wanted.size() > kMaxEmotesPerItem)
        wanted.erase(wanted.begin() + kMaxEmotesPerItem, wanted.end());
    for (const QString &mxc : wanted) {
        if (m_emotes.contains(mxc) || m_emotesAsked.contains(mxc))
            continue;
        m_emotesAsked.insert(mxc);
        emit emoteWanted(mxc);
    }
}

// the custom emoji in a message and its reactions, once each, with their
// shortcodes: "Add to my emoji" offers them
QVariantList TimelineModel::emotesOf(const QVariantMap &item) const
{
    QVariantList out;
    QSet<QString> seen;
    auto add = [&](const QString &url, QString name) {
        if (!url.startsWith(QLatin1String("mxc://")) || seen.contains(url))
            return;
        seen.insert(url);
        name.remove(QLatin1Char(':'));
        // a reaction carries no shortcode here: the picture's id gives one
        if (name.trimmed().isEmpty())
            name = url.section(QLatin1Char('/'), -1).left(12);
        out << QVariantMap{ { "mxc", url }, { "shortcode", name.trimmed() },
                            { "path", m_emotes.contains(url) ? QStringLiteral("file://") + m_emotes.value(url).path : QString() } };
    };
    const QString html = item.value("html").toString();
    if (html.contains(QLatin1String("mxc://"))) {
        QRegularExpressionMatchIterator it = imgTag().globalMatch(html);
        while (it.hasNext()) {
            const QString tag = it.next().captured();
            QString name = attribute(tag, QStringLiteral("alt"));
            if (name.isEmpty())
                name = attribute(tag, QStringLiteral("title"));
            add(attribute(tag, QStringLiteral("src")), name);
        }
    }
    for (const QVariant &v : item.value("reactions").toList()) {
        const QVariantMap r = v.toMap();
        add(r.value("key").toString(), r.value("shortcode").toString());
    }
    return out;
}

bool TimelineModel::usesEmote(const QVariantMap &item, const QString &mxc) const
{
    if (item.value("html").toString().contains(mxc)
            || item.value("reply_to").toMap().value("html").toString().contains(mxc))
        return true;
    for (const QVariant &v : item.value("reactions").toList())
        if (v.toMap().value("key").toString() == mxc)
            return true;
    return false;
}

void TimelineModel::setEmotePath(const QString &mxc, const QString &path)
{
    m_emotes.insert(mxc, Emote { path, QImageReader(path).size() });
    const QVector<int> roles { m_htmlRole, m_replyRole, m_reactionsRole, m_emotesRole };
    for (int i = 0; i < m_items.size(); ++i) {
        if (usesEmote(m_items.at(i).toMap(), mxc)) {
            forget(m_items.at(i));
            emit dataChanged(index(i), index(i), roles);
        }
    }
}

void TimelineModel::clearEmotes()
{
    m_emotes.clear();
    m_emotesAsked.clear();
    // rendered rows hold the pictures' paths
    m_rendered.clear();
    m_askAll = true;
}

void TimelineModel::setEmoteSize(int size)
{
    if (size == m_emoteSize || size <= 0)
        return;
    m_emoteSize = size;
    m_rendered.clear();
    emit emoteSizeChanged();
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1), { m_htmlRole, m_replyRole, m_bodyHtmlRole });
}

int TimelineModel::emojiHeightOf(const QVariantMap &item) const
{
    if (m_bigEmojiSize <= 0)
        return m_emoteSize;
    const QString type = item.value(QStringLiteral("type")).toString();
    if (type != QLatin1String("text") && type != QLatin1String("notice"))
        return m_emoteSize;
    return emojiOnly(item.value(QStringLiteral("body")).toString()) ? m_bigEmojiSize : m_emoteSize;
}

bool TimelineModel::emojiOnly(const QString &body)
{
    // a long text is no emoji-only message; the check stays cheap
    if (body.isEmpty() || body.size() > 400)
        return false;
    QTextBoundaryFinder graphemes(QTextBoundaryFinder::Grapheme, body);
    int from = 0, emoji = 0;
    while (graphemes.toNextBoundary() >= 0) {
        const int to = graphemes.position();
        const QString g = body.mid(from, to - from);
        from = to;
        if (g.trimmed().isEmpty())
            continue;
        if (Twemoji::picture(g).isEmpty())
            return false;
        ++emoji;
    }
    return emoji > 0;
}

void TimelineModel::redraw()
{
    m_rendered.clear();
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1), { m_htmlRole, m_replyRole, m_bodyHtmlRole, m_reactionsRole,
                                                                m_captionHtmlRole, m_threadHtmlRole });
}

void TimelineModel::setBigEmojiSize(int size)
{
    if (size == m_bigEmojiSize || size < 0)
        return;
    m_bigEmojiSize = size;
    m_rendered.clear();
    emit bigEmojiSizeChanged();
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1), { m_htmlRole, m_bodyHtmlRole });
}

void TimelineModel::setPlainText(bool plain)
{
    if (plain == m_plainText)
        return;
    m_plainText = plain;
    emit plainTextChanged();
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1), { m_htmlRole });
}

void TimelineModel::setSmallEmojiSize(int size)
{
    if (size == m_smallEmojiSize || size <= 0)
        return;
    m_smallEmojiSize = size;
    for (Rendered &r : m_rendered)
        r.hasReactions = r.hasThread = false;
    emit smallEmojiSizeChanged();
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1), { m_reactionsRole, m_threadHtmlRole });
}

// the rows of the events and of our read receipt, made again after the
// rows changed and when first asked for (not on every change: a sync burst
// changes the rows more often than anyone asks)
void TimelineModel::indexRows() const
{
    if (!m_rowsDirty)
        return;
    m_rowOf.clear();
    m_rowOf.reserve(m_items.size());
    m_ownReadRow = -1;
    for (int i = 0; i < m_items.size(); ++i) {
        const QVariantMap m = m_items.at(i).toMap();
        const QString eventId = m.value(QStringLiteral("event_id")).toString();
        if (!eventId.isEmpty() && !m_rowOf.contains(eventId))
            m_rowOf.insert(eventId, i);
        if (m_ownReadRow < 0 && m.value(QStringLiteral("own_read")).toBool())
            m_ownReadRow = i;
    }
    m_rowsDirty = false;
}

int TimelineModel::rowOfEvent(const QString &eventId) const
{
    if (eventId.isEmpty())
        return -1;
    indexRows();
    return m_rowOf.value(eventId, -1);
}

int TimelineModel::rowOfKind(const QString &kind) const
{
    for (int i = 0; i < m_items.size(); ++i)
        if (m_items.at(i).toMap().value(QStringLiteral("kind")).toString() == kind)
            return i;
    return -1;
}

QStringList TimelineModel::pictureIds(const QString &opened) const
{
    QStringList ids;
    for (const QVariant &v : m_items) {
        const QVariantMap m = v.toMap();
        const QString id = m.value(QStringLiteral("event_id")).toString();
        if (id.isEmpty())
            continue;
        if (id == opened || (m.value(QStringLiteral("type")).toString() == QLatin1String("image")
                             && m.value(QStringLiteral("kind")).toString() == QLatin1String("event")))
            ids.append(id);
    }
    return ids;
}

int TimelineModel::rowLastEditable() const
{
    for (int i = 0; i < m_items.size(); ++i) {
        const QVariantMap m = m_items.at(i).toMap();
        const QString type = m.value(QStringLiteral("type")).toString();
        if (m.value(QStringLiteral("is_own")).toBool() && m.value(QStringLiteral("editable")).toBool()
                && !m.value(QStringLiteral("event_id")).toString().isEmpty()
                && (type.isEmpty() || type == QLatin1String("text") || type == QLatin1String("emote")
                    || type == QLatin1String("notice")))
            return i;
    }
    return -1;
}

// a sent message one can read: no date, join or state line, nothing
// removed or unreadable
static bool searchable(const QVariantMap &item)
{
    if (item.value(QStringLiteral("kind")).toString() != QLatin1String("event")
            || item.value(QStringLiteral("event_id")).toString().isEmpty())
        return false;
    const QString type = item.value(QStringLiteral("type")).toString();
    return !(type == QLatin1String("membership") || type == QLatin1String("state") || type == QLatin1String("redacted")
             || type == QLatin1String("utd") || type == QLatin1String("unknown"));
}

bool TimelineModel::searchMatches(const QVariantMap &item, const QString &text)
{
    if (text.isEmpty() || !searchable(item))
        return false;
    for (const char *key : { "body", "caption", "filename", "sender_name", "sender" })
        if (item.value(QLatin1String(key)).toString().contains(text, Qt::CaseInsensitive))
            return true;
    for (const QVariant &a : item.value(QStringLiteral("answers")).toList())
        if (a.toMap().value(QStringLiteral("text")).toString().contains(text, Qt::CaseInsensitive))
            return true;
    return false;
}

QVariantList TimelineModel::search(const QString &text, int limit) const
{
    QVariantList out;
    const QString t = text.trimmed();
    if (t.isEmpty())
        return out;
    for (int i = 0; i < m_items.size() && out.size() < limit; ++i) {
        const QVariantMap m = m_items.at(i).toMap();
        if (!searchMatches(m, t))
            continue;
        out.append(QVariantMap {
            { QStringLiteral("event_id"), m.value(QStringLiteral("event_id")) },
            { QStringLiteral("sender"), m.value(QStringLiteral("sender")) },
            { QStringLiteral("sender_name"), m.value(QStringLiteral("sender_name")) },
            { QStringLiteral("body"), m.value(QStringLiteral("body")) },
            { QStringLiteral("ts"), m.value(QStringLiteral("ts")) },
        });
    }
    return out;
}

bool TimelineModel::mentionMatches(const QVariantMap &item, const QString &text)
{
    if (!item.value(QStringLiteral("highlight")).toBool() || item.value(QStringLiteral("is_own")).toBool())
        return false;
    // a call notifies (the push rule for calls) but mentions nobody
    if (item.value(QStringLiteral("type")).toString() == QLatin1String("call"))
        return false;
    return text.isEmpty() ? searchable(item) : searchMatches(item, text);
}

QVariantList TimelineModel::searchMentions(const QString &text, int limit) const
{
    QVariantList out;
    const QString t = text.trimmed();
    for (int i = 0; i < m_items.size() && out.size() < limit; ++i) {
        const QVariantMap m = m_items.at(i).toMap();
        if (!mentionMatches(m, t))
            continue;
        out.append(QVariantMap {
            { QStringLiteral("event_id"), m.value(QStringLiteral("event_id")) },
            { QStringLiteral("sender"), m.value(QStringLiteral("sender")) },
            { QStringLiteral("sender_name"), m.value(QStringLiteral("sender_name")) },
            { QStringLiteral("body"), m.value(QStringLiteral("body")) },
            { QStringLiteral("ts"), m.value(QStringLiteral("ts")) },
        });
    }
    return out;
}

int TimelineModel::rowAtTimeIn(const QVariantList &items, qint64 ms, bool *covered)
{
    *covered = false;
    int found = -1;
    // newest first: older rows have higher indexes
    for (int i = 0; i < items.size(); ++i) {
        const QVariantMap m = items.at(i).toMap();
        if (m.value(QStringLiteral("kind")).toString() != QLatin1String("event")
                || m.value(QStringLiteral("event_id")).toString().isEmpty())
            continue;
        if (m.value(QStringLiteral("ts")).toLongLong() >= ms) {
            found = i;
        } else {
            *covered = true;
            break;
        }
    }
    return found;
}

QVariantMap TimelineModel::rowAtTime(double ms) const
{
    bool covered = false;
    const int row = rowAtTimeIn(m_items, qint64(ms), &covered);
    return { { QStringLiteral("row"), row }, { QStringLiteral("covered"), covered } };
}

int TimelineModel::rowOwnRead() const
{
    indexRows();
    return m_ownReadRow;
}

int TimelineModel::readFromIn(const QVariantList &items)
{
    for (int i = 0; i < items.size(); ++i) {
        const QVariantMap m = items.at(i).toMap();
        if (m.value(QStringLiteral("kind")).toString() != QLatin1String("event"))
            continue;
        if (!m.value(QStringLiteral("read_by")).toList().isEmpty())
            return i;
        const QString type = m.value(QStringLiteral("type")).toString();
        // another's message: ours older than it are read, not one beside it
        if (!m.value(QStringLiteral("is_own")).toBool() && type != QLatin1String("membership")
                && type != QLatin1String("state"))
            return i + 1;
    }
    return -1;
}

void TimelineModel::updateReadFrom()
{
    const int from = readFromIn(m_items);
    if (from == m_othersReadFrom)
        return;
    m_othersReadFrom = from;
    emit othersReadFromChanged();
}

QString TimelineModel::seenEventId(int row) const
{
    // newest first: older rows have higher indexes
    for (int i = qMax(row, 0); i < m_items.size(); ++i) {
        const QVariantMap m = m_items.at(i).toMap();
        const QString eventId = m.value(QStringLiteral("event_id")).toString();
        if (m.value(QStringLiteral("kind")).toString() == QLatin1String("event") && !eventId.isEmpty())
            return eventId;
    }
    return QString();
}

QVariantMap TimelineModel::linkHosts(int row, const QString &link) const
{
    if (row < 0 || row >= m_items.size())
        return QVariantMap();
    const QVariantMap item = m_items.at(row).toMap();
    // the text as it is drawn (entities decoded, pictures as their names,
    // spoilers shown, the reply fallback gone), not the sender's markup
    const QVariantMap found = linkHostsIn(renderHtml(item.value(QStringLiteral("html")).toString(), 0, true), link);
    if (!found.isEmpty())
        return found;
    return linkHostsIn(renderHtml(item.value(QStringLiteral("reply_to")).toMap().value(QStringLiteral("html")).toString(), 0, true), link);
}

// In renderHtml's output: the text of every link to `link`, its tags taken
// out; when one of them reads as an address, a bare domain or a URL, and
// names another host than the link, the two hosts. A leading "www." does
// not count; invisible characters in the text do not hide an address.
QVariantMap TimelineModel::linkHostsIn(const QString &rendered, const QString &link)
{
    static const QRegularExpression aRe(QStringLiteral("<a href=\"([^\"]*)\">"));
    static const QRegularExpression anyTag(QStringLiteral("<[^>]*>"));
    static const QRegularExpression invisible(QStringLiteral("[\\x{200B}-\\x{200F}\\x{202A}-\\x{202E}\\x{2066}-\\x{2069}\\x{FEFF}\\x{00AD}]"));
    // a URL's host: after the scheme's "//" and any user part
    static const QRegularExpression urlHost(QStringLiteral("^[a-z][a-z0-9+.-]*://(?:[^/?#@]*@)?(\\[[^\\]]*\\]|[^/?#:]+)"),
                                            QRegularExpression::CaseInsensitiveOption);
    // text that reads as an address: a host with a dot and letters at the
    // end, with or without a scheme and a path, and nothing else
    static const QRegularExpression textHost(
            QStringLiteral("^(?:[a-z][a-z0-9+.-]*://)?(?:[^\\s/?#@]*@)?((?:[\\w-]+\\.)+[^\\W\\d_]{2,})\\.?(?:[:/?#]\\S*)?$"),
            QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const QRegularExpressionMatch u = urlHost.match(link);
    if (rendered.isEmpty() || !u.hasMatch())
        return QVariantMap();
    auto bare = [](QString h) {
        h = h.toLower();
        if (h.endsWith(QLatin1Char('.'))) h.chop(1);
        return h.startsWith(QLatin1String("www.")) ? h.mid(4) : h;
    };
    const QString goesHost = bare(u.captured(1));
    QRegularExpressionMatchIterator it = aRe.globalMatch(rendered);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString href = m.captured(1);
        if (href != link && QString(href).replace(QLatin1String("&amp;"), QLatin1String("&")) != link)
            continue;
        const int close = rendered.indexOf(QLatin1String("</a>"), m.capturedEnd());
        QString shown = rendered.mid(m.capturedEnd(), close < 0 ? -1 : close - m.capturedEnd());
        shown.remove(anyTag);
        shown.remove(invisible);
        shown.replace(QLatin1String("&lt;"), QLatin1String("<")).replace(QLatin1String("&gt;"), QLatin1String(">"))
             .replace(QLatin1String("&quot;"), QLatin1String("\"")).replace(QLatin1String("&amp;"), QLatin1String("&"));
        const QRegularExpressionMatch t = textHost.match(shown.trimmed());
        if (!t.hasMatch())
            continue;
        const QString shownHost = bare(t.captured(1));
        if (shownHost != goesHost)
            return QVariantMap { { QStringLiteral("shown"), shownHost }, { QStringLiteral("goes"), goesHost } };
    }
    return QVariantMap();
}

QString TimelineModel::spoilersShown(int row) const
{
    if (row < 0 || row >= m_items.size())
        return QString();
    const QVariantMap item = m_items.at(row).toMap();
    m_spoilersOpen.insert(item.value(QStringLiteral("event_id")).toString());
    return renderHtml(item.value(QStringLiteral("html")).toString(), 0, true, true);
}

bool TimelineModel::spoilersOpen(int row) const
{
    return row >= 0 && row < m_items.size()
            && m_spoilersOpen.contains(m_items.at(row).toMap().value(QStringLiteral("event_id")).toString());
}

QVariantMap TimelineModel::get(int row) const
{
    return row >= 0 && row < m_items.size() ? withMedia(m_items.at(row).toMap()) : QVariantMap();
}

QVariantMap TimelineModel::runRow(int row) const
{
    if (row < 0 || row >= m_items.size())
        return QVariantMap();
    const QVariantMap item = m_items.at(row).toMap();
    QVariantMap out;
    for (const char *key : { "kind", "sender", "type", "ts" }) {
        const QString k = QString::fromLatin1(key);
        out.insert(k, item.value(k));
    }
    // a removed message of a run the reader opened (openRun)
    if (!m_runsOpen.isEmpty() && m_runsOpen.contains(item.value(QStringLiteral("id")).toString()))
        out.insert(QStringLiteral("open"), true);
    return out;
}

static bool isRemoved(const QVariantMap &m)
{
    return m.value(QStringLiteral("kind")).toString() == QLatin1String("event")
            && m.value(QStringLiteral("type")).toString() == QLatin1String("redacted");
}

void TimelineModel::openRun(int row)
{
    if (row < 0 || row >= m_items.size() || !isRemoved(m_items.at(row).toMap()))
        return;
    int from = row, to = row;
    while (from > 0 && isRemoved(m_items.at(from - 1).toMap()))
        --from;
    while (to + 1 < m_items.size() && isRemoved(m_items.at(to + 1).toMap()))
        ++to;
    for (int i = from; i <= to; ++i)
        m_runsOpen.insert(m_items.at(i).toMap().value(QStringLiteral("id")).toString());
    ++m_revision;
    emit revisionChanged();
}

// The whole timeline, oldest first (the model holds it newest first);
// every row compared in depth.
void TimelineModel::setItems(const QVariantList &items)
{
    QVariantList target;
    QVector<QString> ids;
    target.reserve(items.size());
    ids.reserve(items.size());
    for (int i = items.size() - 1; i >= 0; --i) {
        target.append(items.at(i));
        ids.append(items.at(i).toMap().value(QStringLiteral("id")).toString());
    }
    apply(ids, target, nullptr);
}

// A core event: `order`, all ids oldest first, and `items`, by id, the new
// and changed ones (all of them when `full`). Every stream starts full; its
// next events have to follow one by one (`seq`), and each id has to be
// known, else nothing is applied and everything is asked for again. A
// later stream's event before its full one means one was missed; an
// earlier stream's (an earlier open of the room) is old and dropped.
bool TimelineModel::applyTimeline(const QVariantMap &ev)
{
    const qint64 stream = ev.value(QStringLiteral("stream")).toLongLong();
    const qint64 seq = ev.value(QStringLiteral("seq")).toLongLong();
    const bool full = ev.value(QStringLiteral("full")).toBool();
    const QVariantMap items = ev.value(QStringLiteral("items")).toMap();
    const QVariantList order = ev.value(QStringLiteral("order")).toList();
    if (m_stream != 0 && stream < m_stream)
        return false;
    if (!full && (stream != m_stream || seq != m_seq + 1)) {
        if (m_stream == 0 || m_resyncAsked)
            return false;
        qInfo() << "timeline: stream" << stream << "event" << seq << "after" << m_stream << m_seq << ", all again";
        m_resyncAsked = true;
        return true;
    }
    QVector<QString> ids;
    ids.reserve(order.size());
    for (int i = order.size() - 1; i >= 0; --i)
        ids.append(order.at(i).toString());
    if (!full) {
        for (const QString &id : ids) {
            if (!items.contains(id) && !m_store.contains(id)) {
                if (m_resyncAsked)
                    return false;
                qInfo() << "timeline: an unknown item" << id << ", all again";
                m_resyncAsked = true;
                return true;
            }
        }
    } else {
        m_store.clear();
        m_resyncAsked = false;
    }
    m_stream = stream;
    m_seq = seq;
    QSet<QString> changed;
    for (auto it = items.constBegin(); it != items.constEnd(); ++it) {
        m_store.insert(it.key(), it.value());
        changed.insert(it.key());
    }
    QVariantList target;
    target.reserve(ids.size());
    for (const QString &id : ids)
        target.append(m_store.value(id));
    if (m_store.size() != ids.size()) {
        QHash<QString, QVariant> kept;
        kept.reserve(ids.size());
        for (int i = 0; i < ids.size(); ++i)
            kept.insert(ids.at(i), target.at(i));
        m_store.swap(kept);
    }
    // a full one compares every row: the ids are the stream's, an earlier
    // stream's rows may have the same ids for other items
    apply(ids, target, full ? nullptr : &changed);
    return false;
}

// Rows are matched by their unique id: removed rows go, new ones are
// inserted where they belong, moved ones move, and only rows whose content
// changed are reported (with `changed`, only those rows are looked at).
// Neighbouring rows go and come in one step. A page of older history
// therefore arrives as one insertion at the far end and the view stays
// where it is (a reset used to throw a reader back to the newest message).
void TimelineModel::apply(const QVector<QString> &ids, const QVariantList &target, const QSet<QString> *changedIds)
{
    QElapsedTimer took;
    took.start();
    int removed = 0, moved = 0, inserted = 0, changed = 0;
    const int before = m_items.size();
    m_rowsDirty = true;
    QSet<QString> wanted;
    wanted.reserve(ids.size());
    for (const QString &id : ids)
        wanted.insert(id);
    // the custom emoji are looked for in new and changed rows only (all of
    // them once after the emoji cache was emptied)
    const bool askAll = m_askAll;
    m_askAll = false;
    QVector<int> ask;

    // 1. rows that are gone, from the end so the indices stay valid
    for (int i = m_items.size() - 1; i >= 0; --i) {
        if (wanted.contains(m_ids.at(i)))
            continue;
        int first = i;
        while (first > 0 && !wanted.contains(m_ids.at(first - 1)))
            --first;
        beginRemoveRows(QModelIndex(), first, i);
        for (int j = i; j >= first; --j) {
            forget(m_items.at(j));
            m_items.removeAt(j);
            m_ids.removeAt(j);
        }
        m_rowsDirty = true;
        endRemoveRows();
        removed += i - first + 1;
        i = first;
    }
    QSet<QString> present;
    present.reserve(m_ids.size());
    for (const QString &id : m_ids)
        present.insert(id);

    // a row with new content: rendered anew, and only its changed roles told
    auto update = [&](int i) {
        if (changedIds && !changedIds->contains(ids.at(i)))
            return;
        if (m_items.at(i) == target.at(i))
            return;
        ++changed;
        const QVector<int> roles = changedRoles(m_items.at(i).toMap(), target.at(i).toMap());
        forget(m_items.at(i));
        m_items[i] = target.at(i);
        m_rowsDirty = true;
        if (!askAll)
            ask << i;
        emit dataChanged(index(i), index(i), roles);
    };

    // 2. walk the target order: keep, move up, or insert
    for (int i = 0; i < target.size(); ++i) {
        const QString &id = ids.at(i);
        if (i < m_ids.size() && m_ids.at(i) == id) {
            update(i);
            continue;
        }
        const int from = present.contains(id) ? m_ids.indexOf(id, i + 1) : -1;
        if (from >= 0) {
            beginMoveRows(QModelIndex(), from, from, QModelIndex(), i);
            m_items.move(from, i);
            m_ids.move(from, i);
            m_rowsDirty = true;
            endMoveRows();
            ++moved;
            update(i);
            continue;
        }
        int end = i + 1;
        while (end < target.size() && !present.contains(ids.at(end)))
            ++end;
        beginInsertRows(QModelIndex(), i, end - 1);
        for (int j = i; j < end; ++j) {
            forget(target.at(j));
            m_items.insert(j, target.at(j));
            m_ids.insert(j, ids.at(j));
            if (!askAll)
                ask << j;
        }
        m_rowsDirty = true;
        endInsertRows();
        inserted += end - i;
        i = end - 1;
    }
    if (askAll) {
        for (const QVariant &v : target)
            askEmotes(v.toMap());
    } else {
        for (int i : ask)
            askEmotes(target.at(i).toMap());
    }
    if (m_items.size() != before)
        emit countChanged();
    // a row changed in place (a message removed) changes its neighbours'
    // lines too (the delegate's run of removed messages)
    if (changed || inserted || removed || moved) {
        ++m_revision;
        emit revisionChanged();
    }
    updateReadFrom();
    qCDebug(Perf::category).noquote().nospace() << "perf: set_items items=" << m_items.size() << " changed=" << changed
            << " inserted=" << inserted << " removed=" << removed << " moved=" << moved
            << " delta=" << (changedIds ? changedIds->size() : -1) << " us=" << took.nsecsElapsed() / 1000;
}

void TimelineModel::setMediaPath(const QString &eventId, bool thumb, const QString &path)
{
    (thumb ? m_thumbs : m_media).insert(eventId, path);
    emit mediaChanged(eventId);
    const bool item = indexOfKey(eventId) >= 0;
    const int row = rowOfEvent(eventOfKey(eventId));
    if (row >= 0)
        emit dataChanged(index(row), index(row), item ? QVector<int>{ m_galleryMediaRole, m_galleryThumbsRole }
                                                      : QVector<int>{ m_mediaRole, m_thumbRole });
}

QString TimelineModel::galleryKey(const QString &eventId, int index)
{
    return eventId + QLatin1Char('|') + QString::number(index);
}

// the last "|" and a number after it: an event id may hold a "|" itself
// (a room of version 1 or 2), never one with only digits after it here,
// as only galleryKey adds them
QString TimelineModel::eventOfKey(const QString &key)
{
    return indexOfKey(key) >= 0 ? key.left(key.lastIndexOf(QLatin1Char('|'))) : key;
}

int TimelineModel::indexOfKey(const QString &key)
{
    const int bar = key.lastIndexOf(QLatin1Char('|'));
    if (bar < 0)
        return -1;
    bool ok = false;
    const int i = key.midRef(bar + 1).toInt(&ok);
    return ok && i >= 0 && bar + 1 < key.size() && key.at(bar + 1).isDigit() ? i : -1;
}

QStringList TimelineModel::galleryPaths(const QVariantMap &item, bool thumb) const
{
    QStringList out;
    const int n = item.value(QStringLiteral("items")).toList().size();
    if (n == 0)
        return out;
    const QString id = item.value(QStringLiteral("event_id")).toString();
    const QHash<QString, QString> &paths = thumb ? m_thumbs : m_media;
    for (int i = 0; i < n; ++i)
        out << (id.isEmpty() ? QString() : paths.value(galleryKey(id, i)));
    return out;
}

QVector<QPair<QString, bool>> TimelineModel::clearMediaPaths()
{
    QVector<QPair<QString, bool>> shown;
    for (const QVariant &v : m_items) {
        const QVariantMap m = v.toMap();
        const QString id = m.value(QStringLiteral("event_id")).toString();
        // a gallery's items each by their key
        QStringList keys{ id };
        const int n = m.value(QStringLiteral("items")).toList().size();
        for (int i = 0; i < n; ++i)
            keys << galleryKey(id, i);
        for (const QString &key : keys) {
            if (m_thumbs.contains(key))
                shown.append(qMakePair(key, true));
            else if (m_media.contains(key))
                shown.append(qMakePair(key, false));
        }
    }
    m_media.clear();
    m_thumbs.clear();
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1),
                         { m_mediaRole, m_thumbRole, m_galleryMediaRole, m_galleryThumbsRole });
    return shown;
}

void TimelineModel::clear()
{
    m_rendered.clear();
    m_runsOpen.clear();
    m_spoilersOpen.clear();
    m_store.clear();
    m_stream = m_seq = 0;
    m_resyncAsked = false;
    if (m_items.isEmpty())
        return;
    beginResetModel();
    m_items.clear();
    m_ids.clear();
    m_rowsDirty = true;
    endResetModel();
    emit countChanged();
    updateReadFrom();
}
