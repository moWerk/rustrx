// SPDX-License-Identifier: GPL-3.0-or-later
// TimelineModel::renderHtml: a message's HTML, as other people's servers
// and clients sent it, made into what Text.StyledText (Qt 5.6) is given.
// Reached through the model's "html" and "reply_to" roles, as the app
// reads them. Every tag the code knows is tested for what it becomes, and
// hostile input for what must not come through.
//
// Each test names the bug it exists to catch ("Planted-bug:"); it was
// trusted only after failing against that bug planted on purpose.

#include "timeline.h"
#include "Twemoji.h"

#include <QElapsedTimer>
#include <QImage>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QSignalSpy>
#include <QtTest>

namespace {

const QString kDir = QStringLiteral(RUSTRX_ROOT "/qml/twemoji");
const int kEmote = 30;   // the model's emoteSize in these tests

QString U(const char *utf8) { return QString::fromUtf8(utf8); }

QString twemoji(const QString &name, int h)
{
    return QStringLiteral("<img src=\"file://%1/%2.png\" width=\"%3\" height=\"%3\" align=\"middle\">")
            .arg(kDir, name).arg(h);
}

// a covered spoiler of n characters
QString spoiler(int n) { return QStringLiteral("<a href=\"rustrx:spoiler\">") + QString(n, QChar(0x2588)) + QStringLiteral("</a>"); }

// what may be in the output: the tags the renderer makes itself, nothing
// else. Every "<" must start one of them.
bool onlyOwnTags(const QString &out, QString *bad)
{
    static const QRegularExpression own(QStringLiteral(
        "^(?:</?(?:b|strong|i|u|p|pre|ul|ol|li|h[1-6])>"
        "|<br>"
        "|</a>|<a href=\"(?:https?|ftp|mailto|magnet|matrix):[^\"<>]*\">|<a href=\"rustrx:spoiler\">"
        "|</font>|<font color=\"#[0-9a-fA-F]{6}\">"
        "|</?rustrx-code>|</?rustrx-lang>|</?code>"
        "|<img src=\"file://[^\"<>]*\" width=\"\\d+\" height=\"\\d+\" align=\"middle\">)"),
        QRegularExpression::CaseInsensitiveOption);
    for (int i = out.indexOf(QLatin1Char('<')); i >= 0; i = out.indexOf(QLatin1Char('<'), i + 1)) {
        if (!own.match(out.mid(i, 300)).hasMatch()) {
            *bad = out.mid(i, 60);
            return false;
        }
    }
    return true;
}

}

class TestRenderHtml : public QObject
{
    Q_OBJECT

    Timeline t;
    QTemporaryDir tmp;
    QString emotePath;

private slots:
    void initTestCase()
    {
        Twemoji::init(kDir);
        t.model.setEmoteSize(kEmote);
        // a custom emoji twice as wide as high, its path with a quote in it
        QVERIFY(tmp.isValid());
        emotePath = tmp.path() + QStringLiteral("/a\"b.png");
        QImage pic(40, 20, QImage::Format_ARGB32);
        pic.fill(Qt::red);
        QVERIFY(pic.save(emotePath, "PNG"));
        t.model.setEmotePath(QStringLiteral("mxc://example.org/wide"), emotePath);
    }

    // Planted-bug: the reply's quote is drawn with Twemoji at the full
    // size (qRound(m_emoteSize * 0.75) becomes m_emoteSize).
    void plainAndEmpty()
    {
        QCOMPARE(t.html(QString()), QString());
        QCOMPARE(t.html(U("just text")), U("just text"));
        QCOMPARE(t.html(U("a 😀")), U("a ") + twemoji("1f600", kEmote));
        QCOMPARE(t.replyHtml(U("a 😀")), U("a ") + twemoji("1f600", qRound(kEmote * 0.75)));
    }

    // Planted-bug: a known tag keeps its attributes (open = tag instead of
    // the bare "<name>").
    void allowedTagsPassBare_data()
    {
        QTest::addColumn<QString>("name");
        for (const char *n : { "b", "strong", "i", "u", "p", "pre", "ul", "ol", "li",
                               "h1", "h2", "h3", "h4", "h5", "h6" })
            QTest::newRow(n) << QString::fromLatin1(n);
    }
    void allowedTagsPassBare()
    {
        QFETCH(QString, name);
        // a message's <pre> is a code block (codeBlocks); a quote keeps it
        const QString bare = QStringLiteral("<%1>x</%1>").arg(name);
        const QString out = name == QLatin1String("pre") ? U("<rustrx-code>x</rustrx-code>") : bare;
        QCOMPARE(t.html(QStringLiteral("<%1 class=\"c\" onclick=\"evil()\" style=\"color:red\">x</%1>").arg(name)), out);
        QCOMPARE(t.html(QStringLiteral("<%1>x</%1>").arg(name.toUpper())), out);
        QCOMPARE(t.replyHtml(QStringLiteral("<%1 class=\"c\" onclick=\"evil()\">x</%1>").arg(name)), bare);
    }

    // Planted-bug: a quote closes with "</p>" only, leaving the <i> open.
    void mappedTags_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        QTest::newRow("em") << U("<em>x</em>") << U("<i>x</i>");
        QTest::newRow("blockquote") << U("<blockquote>q</blockquote>a") << U("<p><i>q</i></p>a");
        QTest::newRow("br") << U("a<br>b<br/>c<BR />d") << U("a<br>b<br>c<br>d");
        QTest::newRow("hr") << U("a<hr>b") << U("a<br>―――――<br>b");
        QTest::newRow("table") << U("<table><tr><th>h</th></tr><tr><td>a</td><td>b</td></tr></table>")
                               << U("h | <br>a | b | <br>");
        QTest::newRow("div") << U("<div>a</div>b") << U("a<br>b");
        QTest::newRow("details") << U("<details><summary>S</summary>D</details>") << U("<b>S</b><br>D");
        QTest::newRow("caption") << U("<table><caption>C</caption></table>") << U("<b>C</b><br>");
    }
    void mappedTags()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.html(in), out);
    }

    // Planted-bug: an unknown tag is passed through as it came (open =
    // tag), attributes and all.
    void droppedTagsKeepText_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        // the text of a script or style is shown, not run: StyledText runs
        // nothing, and hiding it would hide what was sent
        QTest::newRow("script") << U("<script>alert(1)</script>") << U("alert(1)");
        QTest::newRow("style") << U("<style>p{color:red}</style>x") << U("p{color:red}x");
        for (const char *n : { "del", "s", "sup", "sub", "table", "iframe", "object", "svg",
                               "x-foo", "mx-reply", "marquee", "font", "span", "a", "rustrx-code", "rustrx-too-long" })
            QTest::newRow(n) << QStringLiteral("<%1 src=\"http://e/\" onload=\"x()\">t</%1>").arg(QLatin1String(n)) << U("t");
        QTest::newRow("comment") << U("a<!-- c -->b") << U("a&lt;!-- c --&gt;b");
    }
    void droppedTagsKeepText()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.html(in), out);
    }

    // Planted-bug: the scheme check loses its "^" anchor, so any href with
    // "http:" somewhere in it is a link.
    void linkSchemes_data()
    {
        QTest::addColumn<QString>("href");
        QTest::addColumn<QString>("link");   // empty: no link, text only
        // the href's entities decoded: the address sent opens (audit UC11)
        QTest::newRow("https") << U("https://e.org/x?a=1&amp;b=2") << U("https://e.org/x?a=1&b=2");
        QTest::newRow("http") << U("http://e.org") << U("http://e.org");
        QTest::newRow("HTTPS") << U("HTTPS://E.ORG") << U("HTTPS://E.ORG");
        QTest::newRow("ftp") << U("ftp://e.org/f") << U("ftp://e.org/f");
        QTest::newRow("mailto") << U("mailto:a@e.org") << U("mailto:a@e.org");
        QTest::newRow("magnet") << U("magnet:?xt=urn:x") << U("magnet:?xt=urn:x");
        QTest::newRow("matrix") << U("matrix:r/a:e.org") << U("matrix:r/a:e.org");
        QTest::newRow("matrix.to") << U("https://matrix.to/#/@a:e.org") << U("https://matrix.to/#/@a:e.org");
        QTest::newRow("javascript") << U("javascript:alert(1)") << QString();
        QTest::newRow("JavaScript") << U("JaVaScRiPt:alert(1)") << QString();
        QTest::newRow("javascript with http in it") << U("javascript:x//http://e.org") << QString();
        QTest::newRow("entity in scheme") << U("jav&#x61;script:alert(1)") << QString();
        QTest::newRow("data") << U("data:text/html;base64,PHNjcmlwdD4=") << QString();
        QTest::newRow("file") << U("file:///etc/passwd") << QString();
        QTest::newRow("vbscript") << U("vbscript:x") << QString();
        QTest::newRow("tel") << U("tel:+491234") << QString();
        QTest::newRow("leading space") << U(" https://e.org") << QString();
        QTest::newRow("relative") << U("/x") << QString();
        QTest::newRow("empty") << QString() << QString();
    }
    void linkSchemes()
    {
        QFETCH(QString, href);
        QFETCH(QString, link);
        const QString out = t.html(QStringLiteral("<a href=\"%1\">t</a>").arg(href));
        QCOMPARE(out, link.isEmpty() ? U("t") : QStringLiteral("<a href=\"%1\">t</a>").arg(link));
    }

    // Planted-bug: the quote in an href is not made %22, so it ends the
    // attribute early in what StyledText reads.
    void linkAttributes_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        QTest::newRow("single quotes") << U("<a href='http://e.org'>t</a>") << U("<a href=\"http://e.org\">t</a>");
        QTest::newRow("quote inside") << U("<a href='http://e.org/\"onclick=\"x'>t</a>")
                                      << U("<a href=\"http://e.org/%22onclick=%22x\">t</a>");
        // read as HTML reads it (audit UC12)
        QTest::newRow("unquoted") << U("<a href=http://e.org>t</a>") << U("<a href=\"http://e.org\">t</a>");
        QTest::newRow("other attributes") << U("<a title=\"x\" target=\"_blank\" href=\"http://e.org\" onclick=\"y\">t</a>")
                                          << U("<a href=\"http://e.org\">t</a>");
        // data-href is another attribute, and a quoted value is never read
        // for names (audit UC12: the first textual match won). Planted-bug:
        // the old expression back.
        QTest::newRow("data-href first, bad") << U("<a data-href=\"javascript:x\" href=\"http://e.org\">t</a>")
                                              << U("<a href=\"http://e.org\">t</a>");
        QTest::newRow("data-href first, good") << U("<a data-href=\"http://e.org\" href=\"javascript:x\">t</a>") << U("t");
        QTest::newRow("href in a title") << U("<a title=\"href='https://evil.example'\" href=\"https://good.example\">t</a>")
                                         << U("<a href=\"https://good.example\">t</a>");
        QTest::newRow("first of a name") << U("<a href=\"https://a.example\" href=\"https://b.example\">t</a>")
                                         << U("<a href=\"https://a.example\">t</a>");
        // a decoded "&gt;" in an href cannot end StyledText's tag
        QTest::newRow("gt entity in href") << U("<a href=\"http://e.org/&gt;x&quot;\">t</a>") << U("<a href=\"http://e.org/%3Ex%22\">t</a>");
        QTest::newRow("gt in href") << U("<a href=\"http://e.org/>x\">t</a>") << U("x\"&gt;t");
        QTest::newRow("nested a") << U("<a href=\"http://a\">1<a href=\"http://b\">2</a>3</a>")
                                  << U("<a href=\"http://a\">1<a href=\"http://b\">2</a>3</a>");
    }
    void linkAttributes()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.html(in), out);
    }

    // Planted-bug: an <img>'s alt text is put out with its "<" as it is.
    void imagesBecomeText_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        QTest::newRow("remote picture") << U("<img src=\"https://e.org/track.png\" alt=\"pic\">") << U("pic");
        QTest::newRow("title instead") << U("<img src=\"https://e.org/p.png\" title=\"T\">") << U("T");
        QTest::newRow("onerror") << U("<img src=x onerror=alert(1)>") << QString();
        QTest::newRow("lt in alt") << U("<img alt='a<b' src=\"x\">") << U("a&lt;b");
        QTest::newRow("uncached mxc") << U("<img src=\"mxc://e.org/none\" alt=\":blob:\">") << U(":blob:");
        QTest::newRow("mxc without alt") << U("<img src=\"mxc://e.org/none\">") << QString();
        // the alt goes out as it is: no Twemoji for an emoji in it
        QTest::newRow("emoji alt") << U("<img alt=\"😀\" src=\"x\">") << U("😀");
        QTest::newRow("entity alt") << U("<img alt=\"&lt;b&gt;\" src=\"x\">") << U("&lt;b&gt;");
    }
    void imagesBecomeText()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.html(in), out);
    }

    // Planted-bug: the custom emoji's width is computed from the wrong
    // side (height over width), so a wide one comes out narrow.
    // A bare "&" is escaped; one that starts a named entity stays, so Qt
    // decodes its five and drops the rest as before (audit UC10). Alt text
    // is decoded, then escaped whole. Planted-bug: no escape of a bare
    // "&" (Qt read "&T<b>bold</b> and" to the space and drew the tags as
    // text). Planted-bug: every "&" escaped (&hellip; would show).
    void auditUC10BareAmpersand_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        QTest::newRow("before a tag") << U("AT&T<b>bold</b> and more;tail") << U("AT&amp;T<b>bold</b> and more;tail");
        QTest::newRow("alone") << U("a & b") << U("a &amp; b");
        QTest::newRow("at the end") << U("a&") << U("a&amp;");
        QTest::newRow("known entity") << U("a&amp;b&lt;") << U("a&amp;b&lt;");
        QTest::newRow("unknown entity stays") << U("a&hellip;b") << U("a&hellip;b");
        QTest::newRow("not an entity") << U("&#xZZ; &1;") << U("&amp;#xZZ; &amp;1;");
        QTest::newRow("alt with &") << U("<img alt=\"x&y\" src=\"x\"><a href=\"http://e\">l</a>") << U("x&amp;y<a href=\"http://e\">l</a>");
        QTest::newRow("alt entity") << U("<img alt=\"a &amp; b\" src=\"x\">") << U("a &amp; b");
    }
    void auditUC10BareAmpersand()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.html(in), out);
    }

    // Attributes as HTML reads them (audit UC12): data-src is not src, and
    // a spoiler is one by its attribute, not by the text in another one.
    // Planted-bug: tag.contains("data-mx-spoiler") back.
    void auditUC12Attributes()
    {
        QCOMPARE(t.html(U("<img data-src=\"mxc://example.org/wide\" src=\"https://e.org/p\" alt=\"n\">")), U("n"));
        QCOMPARE(t.html(U("<span title=\"data-mx-spoiler\">t</span>")), U("t"));
        QCOMPARE(t.html(U("<span DATA-MX-SPOILER>t</span>")), t.html(U("<span data-mx-spoiler>t</span>")));
        QVERIFY(t.html(U("<span data-mx-spoiler>t</span>")) != U("t"));
    }

    void customEmoji()
    {
        const QString pic = QStringLiteral("<img src=\"file://%1\" width=\"60\" height=\"30\" align=\"middle\">")
                .arg(emotePath.toHtmlEscaped());
        QVERIFY(pic.contains(QStringLiteral("a&quot;b.png")));
        QCOMPARE(t.html(U("a<img src=\"mxc://example.org/wide\" alt=\":w:\">b")), U("a") + pic + U("b"));
        // in a reply's quote the Twemoji are smaller, a custom emoji is not
        QCOMPARE(t.replyHtml(U("<img src=\"mxc://example.org/wide\" alt=\":w:\">😀")),
                 pic + twemoji("1f600", qRound(kEmote * 0.75)));
    }

    // Planted-bug: closing a spoiler does not count it out (no --hidden),
    // so everything after the first spoiler is hidden. Planted-bug: the
    // blocks are emitted at every close, so a nested spoiler shows twice.
    // Planted-bug: a break inside does not end the line's blocks ("lines"
    // becomes one bar).
    void spoilers_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        QTest::newRow("span") << U("a<span data-mx-spoiler>secret</span>b") << U("a") + spoiler(6) + U("b");
        QTest::newRow("with reason") << U("<span data-mx-spoiler=\"why\">s</span>b") << spoiler(1) + U("b");
        QTest::newRow("font") << U("<font data-mx-spoiler>s</font>b") << spoiler(1) + U("b");
        QTest::newRow("case") << U("<SPAN DATA-MX-SPOILER>s</SPAN>b") << spoiler(1) + U("b");
        QTest::newRow("nested") << U("<span data-mx-spoiler>x<span data-mx-spoiler>y</span>z</span>w") << spoiler(3) + U("w");
        QTest::newRow("two") << U("<span data-mx-spoiler>x</span>-<span data-mx-spoiler>y</span>.")
                             << spoiler(1) + U("-") + spoiler(1) + U(".");
        QTest::newRow("link, picture, emoji inside")
                << U("<span data-mx-spoiler><a href=\"http://e\">l</a><img src=\"mxc://example.org/wide\">😀<br></span>")
                << spoiler(3) + U("<br>");
        QTest::newRow("entities count once") << U("<span data-mx-spoiler>a&amp;b&#233;</span>") << spoiler(4);
        QTest::newRow("empty") << U("<span data-mx-spoiler></span>x") << spoiler(1) + U("x");
        QTest::newRow("lines") << U("<span data-mx-spoiler>My first<br>Multiline<br />Spoiler</span>")
                               << spoiler(8) + U("<br>") + spoiler(9) + U("<br>") + spoiler(7);
        QTest::newRow("empty line") << U("<span data-mx-spoiler>ab<br><br>c</span>") << spoiler(2) + U("<br><br>") + spoiler(1);
        QTest::newRow("ends in a break") << U("<span data-mx-spoiler>ab<br></span>x") << spoiler(2) + U("<br>x");
        QTest::newRow("closed by its parent") << U("<b><span data-mx-spoiler>s</b>after") << U("<b>") + spoiler(1) + U("</b>after");
        QTest::newRow("unclosed hides the rest") << U("<span data-mx-spoiler>s<b>t</b>") << spoiler(2);
        QTest::newRow("only span and font") << U("<div data-mx-spoiler>s</div>") << U("s<br>");
    }
    void spoilers()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.html(in), out);
    }

    // Planted-bug: spoilersShown renders like the html role (spoilers
    // still covered), so a tap shows nothing new.
    void spoilersShownOnTap()
    {
        QCOMPARE(t.html(U("a<span data-mx-spoiler>s<b>t</b></span>b")), U("a") + spoiler(2) + U("b"));
        QCOMPARE(t.model.spoilersShown(0), U("as<b>t</b>b"));
        QCOMPARE(t.model.spoilersShown(1), QString());
    }

    // Planted-bug: the reply expression loses DotMatchesEverything, so a
    // quoted fallback with a line break in it stays.
    void replyFallback_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        QTest::newRow("stripped") << U("<mx-reply><blockquote><a href=\"https://matrix.to/#/!r\">In reply to</a> q</blockquote></mx-reply>answer")
                                  << U("answer");
        QTest::newRow("line breaks") << U("<mx-reply>a\nb\n</mx-reply>c") << U("c");
        QTest::newRow("case") << U("<MX-REPLY>q</Mx-Reply>c") << U("c");
        // each to its own close, as an HTML parser reads them (audit UC12:
        // greedy, the text between went too). Planted-bug: the greedy
        // expression back.
        QTest::newRow("two, the text between shows") << U("shown<mx-reply>a</mx-reply>HIDDEN<mx-reply>b</mx-reply>end")
                                                     << U("shownHIDDENend");
        QTest::newRow("nested") << U("<mx-reply><mx-reply>x</mx-reply>y</mx-reply>z") << U("z");
        // without its close it is an unknown tag: its text shows
        QTest::newRow("unclosed") << U("<mx-reply>q</b>c") << U("qc");
    }
    void replyFallback()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.html(in), out);
    }

    // Planted-bug: the colour check loses its "$", so a longer value
    // ("#ff00001") gets through.
    void colours_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        const QString red = U("<font color=\"#ff0000\">x</font>");
        QTest::newRow("span data-mx-color") << U("<span data-mx-color=\"#ff0000\">x</span>") << red;
        QTest::newRow("font data-mx-color") << U("<font data-mx-color=\"#ff0000\">x</font>") << red;
        QTest::newRow("font color") << U("<font color=\"#ff0000\">x</font>") << red;
        QTest::newRow("upper case kept") << U("<font color=\"#FF00aa\">x</font>") << U("<font color=\"#FF00aa\">x</font>");
        QTest::newRow("data-mx wins") << U("<font data-mx-color=\"#ff0000\" color=\"#00ff00\">x</font>") << red;
        QTest::newRow("span color ignored") << U("<span color=\"#ff0000\">x</span>") << U("x");
        QTest::newRow("name") << U("<font color=\"red\">x</font>") << U("x");
        QTest::newRow("short") << U("<font color=\"#f00\">x</font>") << U("x");
        QTest::newRow("long") << U("<font color=\"#ff00001\">x</font>") << U("x");
        QTest::newRow("injection") << U("<font color='#ff0000\" size=\"99'>x</font>") << U("x");
        QTest::newRow("background only") << U("<span data-mx-bg-color=\"#ff0000\">x</span>") << U("x");
        QTest::newRow("unclosed") << U("<font color=\"#ff0000\">x") << red;
    }
    void colours()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.html(in), out);
    }

    // Planted-bug: a close tag only closes the innermost open tag, not
    // everything down to its own open.
    void nesting_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        QTest::newRow("misnested") << U("<b><i>x</b>y</i>") << U("<b><i>x</i></b>y");
        QTest::newRow("close without open") << U("</b>x</p>") << U("x");
        QTest::newRow("unclosed, closed at the end") << U("<b><i><u>x") << U("<b><i><u>x</u></i></b>");
        QTest::newRow("list items unclosed") << U("<ul><li>a<li>b</ul>") << U("<ul><li>a<li>b</li></li></ul>");
        QTest::newRow("skips a dropped tag") << U("<b><del>x</b>y") << U("<b>x</b>y");
    }
    void nesting()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.html(in), out);
    }

    // Planted-bug: "&#60;" decodes to a bare "<" instead of "&lt;".
    void entities_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        QTest::newRow("lt gt decimal") << U("&#60;b&#62;") << U("&lt;b&gt;");
        QTest::newRow("lt hex") << U("&#x3C;img src=x&#x3e;") << U("&lt;img src=x&gt;");
        QTest::newRow("amp") << U("&#38;lt;") << U("&amp;lt;");
        QTest::newRow("apos") << U("it&apos;s &#39;") << U("it's '");
        QTest::newRow("letter") << U("&#65;&#x42;") << U("AB");
        QTest::newRow("emoji, then Twemoji") << U("&#128512;") << twemoji("1f600", kEmote);
        QTest::newRow("zero dropped") << U("a&#0;b") << U("ab");
        QTest::newRow("too large dropped") << U("a&#x110000;b") << U("ab");
        QTest::newRow("named pass") << U("&lt;&gt;&amp;&quot;&nbsp;") << U("&lt;&gt;&amp;&quot;&nbsp;");
        QTest::newRow("in attribute not decoded") << U("<a href=\"&#106;avascript:x\">t</a>") << U("t");
    }
    void entities()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.html(in), out);
    }

    // Planted-bug: an <img>'s alt text is put out with its "<" as it is
    // (the same plant as imagesBecomeText, caught here by the tag check).
    // The last four rows failed before the fix of audit finding I2.
    void outputHasOnlyOwnTags_data()
    {
        QTest::addColumn<QString>("in");
        QTest::newRow("script") << U("<script>alert(1)</script>");
        QTest::newRow("img onerror") << U("<img src=x onerror=alert(1)>");
        QTest::newRow("alt with lt") << U("<img alt='<b' src=x>");
        QTest::newRow("svg") << U("<svg><a xlink:href=\"javascript:x\">t</a></svg>");
        QTest::newRow("iframe") << U("<iframe src=\"https://e.org\"></iframe>");
        QTest::newRow("entities") << U("&#60;img src=&#34;http://e.org/p.png&#34;&#62;");
        QTest::newRow("unclosed tag") << U("<b");
        // a "<" that starts no tag the expression knows is text, escaped;
        // before the fix it went out raw, the next tag's "<x>" was dropped
        // and what followed the stray "<" read as a tag of its own
        QTest::newRow("stray lt, picture") << U("<<x>img src=\"http://e.org/p.png\">");
        QTest::newRow("stray lt, link") << U("<<x>a href=\"javascript:alert(1)\">t</a>");
        QTest::newRow("lt and digit") << U("1 <2 and 3> 0");
        QTest::newRow("tags in code") << U("<pre><code><img src=x alt='<b'><a href=\"javascript:x\">t</a><b>u</b>&#60;i&#62;</code></pre>");
        QTest::newRow("marker as text") << U("&lt;rustrx-code&gt;x&#60;/rustrx-code&#62;<pre>&lt;/rustrx-code&gt;<b>y</b></pre>");
        QTest::newRow("inline code") << U("<code class=\"x\" style=\"background:url(http://e/)\"><a href=\"https://e.org\">t</a></code>");
    }
    void outputHasOnlyOwnTags()
    {
        QFETCH(QString, in);
        QString bad;
        const bool ok = onlyOwnTags(t.html(in), &bad);
        QVERIFY2(ok, qPrintable(bad));
    }

    // Audit finding I2 (2026-11-17), test first: the text between tags is
    // not escaped, and StyledText skips white space after "<", so "< img"
    // is a picture it fetches and "< a" a link with any scheme. The
    // hostile rows fail until the fix and are marked so; the last row is
    // the guard that must keep passing.
    // Planted-bug (guard row): "&#60;" decodes to a bare "<".
    void auditI2SpaceAfterLessThan_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");   // empty: only "no tag StyledText would parse"
        QTest::newRow("I2 img") << U("< img src=\"https://x/p.png\">") << QString();
        QTest::newRow("I2 img, two spaces") << U("<  img src=\"https://x/p.png\">after") << QString();
        QTest::newRow("I2 img, tab") << U("<\timg src=\"https://x/p.png\">") << QString();
        QTest::newRow("I2 link") << U("< a href=\"javascript:alert(1)\">t</a>") << QString();
        QTest::newRow("guard: entity stays text") << U("&#60;img src=x&#62;") << U("&lt;img src=x&gt;");
    }
    // Since 0.9.2 the text between tags has its addresses linked, so an
    // "<a" in the output may be Rustrx's own link around the address in
    // the text: the check is that no picture and no "< a" is there, every
    // <a> is one of the renderer's own (one quoted http(s) or matrix:
    // href, no quote, angle bracket or space in it), the stray "<" is
    // still "&lt;", and onlyOwnTags holds.
    void auditI2SpaceAfterLessThan()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        const QString got = t.html(in);
        if (!out.isEmpty())
            QCOMPARE(got, out);
        static const QRegularExpression picture(QStringLiteral("<\\s*img\\b"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression spacedLink(QStringLiteral("<\\s+a\\b"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression anyLink(QStringLiteral("<a\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression ownLink(QStringLiteral("^<a href=\"(?:https?|matrix):[^\"'\\s<>]*\">$"));
        QVERIFY2(!picture.match(got).hasMatch(), qPrintable(got));
        QVERIFY2(!spacedLink.match(got).hasMatch(), qPrintable(got));
        QRegularExpressionMatchIterator a = anyLink.globalMatch(got);
        while (a.hasNext()) {
            const QString tag = a.next().captured();
            QVERIFY2(ownLink.match(tag).hasMatch(), qPrintable(tag));
        }
        QVERIFY2(got.startsWith(QLatin1String("&lt;")), qPrintable(got));
        QString bad;
        QVERIFY2(onlyOwnTags(got, &bad), qPrintable(bad));
    }

    // Rustrx 0.9.2, from a user report: an address in a formatted body
    // (Element sends one as soon as the text has any formatting) stayed
    // text, while the same text sent plain was a link. The text between
    // tags is now linked as a plain body is (StyledText::addressEnd on
    // what it reads as, entities decoded), never in a link, inline code,
    // a code block or a covered spoiler. The link's text is the text as
    // before; its href the address as read, made safe by hrefSafe.
    // Planted-bugs: no check for an open <a> (a link inside a link); the
    // href taken from the escaped text ("&amp;" in it, UC11 again);
    // hrefSafe left out (a quote ends the href); the entity map off by
    // one (the link's text cut short); inline <code> linked.
    void addressesInFormattedText_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        auto a = [](const QString &href, const QString &shown) {
            return QStringLiteral("<a href=\"%1\">%2</a>").arg(href, shown);
        };
        const QString eo = QStringLiteral("https://example.org");
        QTest::newRow("report: text and address") << U("<strong>see</strong> https://example.org")
                                                  << U("<strong>see</strong> ") + a(eo, eo);
        QTest::newRow("paragraph") << U("<p><em>see</em> https://example.org now</p>")
                                   << U("<p><i>see</i> ") + a(eo, eo) + U(" now</p>");
        QTest::newRow("matrix:") << U("<b>x</b> matrix:r/a:e.org") << U("<b>x</b> ") + a("matrix:r/a:e.org", "matrix:r/a:e.org");
        QTest::newRow("bare domain") << U("<b>x</b> example.org.") << U("<b>x</b> ") + a(eo, "example.org") + U(".");
        QTest::newRow("in a word") << U("<b>x</b> xhttps://a.org") << U("<b>x</b> x") + a("https://a.org", "https://a.org");
        QTest::newRow("two") << U("<b>x</b> https://a.org and b.de") << U("<b>x</b> ") + a("https://a.org", "https://a.org")
                                                                       + U(" and ") + a("https://b.de", "b.de");
        QTest::newRow("amp") << U("<b>x</b> https://e.org/?a=1&amp;b=2")
                             << U("<b>x</b> ") + a("https://e.org/?a=1&b=2", "https://e.org/?a=1&amp;b=2");
        QTest::newRow("bare amp") << U("<b>x</b> https://e.org/?a=1&b=2")
                                  << U("<b>x</b> ") + a("https://e.org/?a=1&b=2", "https://e.org/?a=1&amp;b=2");
        QTest::newRow("quot entity") << U("<b>x</b> https://e.org/&quot;x")
                                     << U("<b>x</b> ") + a("https://e.org/%22x", "https://e.org/&quot;x");
        QTest::newRow("raw quotes") << U("<b>x</b> https://e.org/\"'x")
                                    << U("<b>x</b> ") + a("https://e.org/%22%27x", "https://e.org/\"'x");
        QTest::newRow("numeric entities") << U("<b>x</b> http&#58;//e.org/&#x61;")
                                          << U("<b>x</b> ") + a("http://e.org/a", "http://e.org/a");
        QTest::newRow("nbsp ends it") << U("<b>x</b> https://e.org&nbsp;y")
                                      << U("<b>x</b> ") + a("https://e.org", "https://e.org") + U("&nbsp;y");
        QTest::newRow("numeric space ends it") << U("<b>x</b> https://e.org&#32;y")
                                               << U("<b>x</b> ") + a("https://e.org", "https://e.org") + U(" y");
        QTest::newRow("unknown entity ends it") << U("<b>x</b> https://e.org&hellip;")
                                                << U("<b>x</b> ") + a("https://e.org", "https://e.org") + U("&hellip;");
        QTest::newRow("lt ends it") << U("<b>x</b> https://e.org&lt;b&gt;")
                                    << U("<b>x</b> ") + a("https://e.org", "https://e.org") + U("&lt;b&gt;");
        QTest::newRow("stray lt ends it") << U("<b>x</b> https://e.org<<x>b>")
                                          << U("<b>x</b> ") + a("https://e.org", "https://e.org") + U("&lt;b&gt;");
        QTest::newRow("emoji after") << U("<b>x</b> https://e.org 😀")
                                     << U("<b>x</b> ") + a("https://e.org", "https://e.org") + U(" ") + twemoji("1f600", kEmote);
        QTest::newRow("split by a tag") << U("https://a.<b>org</b>") << a("https://a.", "https://a.") + U("<b>org</b>");
        QTest::newRow("new line is no break") << U("<p>a</p>\n<p>https://e.org</p>")
                                              << U("<p>a</p>\n<p>") + a("https://e.org", "https://e.org") + U("</p>");
        QTest::newRow("in a colour") << U("<font color=\"#ff0000\">https://e.org</font>")
                                     << U("<font color=\"#ff0000\">") + a("https://e.org", "https://e.org") + U("</font>");
        QTest::newRow("inside a link") << U("<a href=\"https://a.org\">see https://b.org</a> c.de")
                                       << a("https://a.org", "see https://b.org") + U(" ") + a("https://c.de", "c.de");
        QTest::newRow("inside a link, nested") << U("<a href=\"https://a.org\"><b>https://b.org</b></a>")
                                               << a("https://a.org", "<b>https://b.org</b>");
        QTest::newRow("inside a refused link") << U("<a href=\"javascript:x\">https://b.org</a>") << U("https://b.org");
        QTest::newRow("inline code") << U("<code>https://e.org</code> f.de")
                                     << U("<code>https://e.org</code> ") + a("https://f.de", "f.de");
        QTest::newRow("code block") << U("<pre><code>https://e.org</code></pre>")
                                    << U("<rustrx-code>https://e.org</rustrx-code>");
        QTest::newRow("covered spoiler") << U("<span data-mx-spoiler>https://e.org</span>") << spoiler(13);
        QTest::newRow("no address") << U("<b>v1.2</b> file.txt e.g. a:b") << U("<b>v1.2</b> file.txt e.g. a:b");
        // the I2 text: the address in it linked, nothing a tag
        QTest::newRow("I2 img") << U("< img src=\"https://x/p.png\">")
                                << U("&lt; img src=\"") + a("https://x/p.png%22%3E", "https://x/p.png\"&gt;");
        QTest::newRow("I2 entities") << U("&#60;img src=&#34;http://e.org/p.png&#34;&#62;")
                                     << U("&lt;img src=\"") + a("http://e.org/p.png%22%3E", "http://e.org/p.png\"&gt;");
    }
    void addressesInFormattedText()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        const QString got = t.html(in);
        QCOMPARE(got, out);
        QString bad;
        QVERIFY2(onlyOwnTags(got, &bad), qPrintable(bad));
    }

    // Planted-bug: the openCount check for "code" and "pre" left out: in a
    // quote (no code marks) the code's text is linked. A shown spoiler's
    // address is linked; a covered one's counts its characters only.
    void addressesInQuotesAndSpoilers()
    {
        const QString link = QStringLiteral("<a href=\"https://e.org\">https://e.org</a>");
        QCOMPARE(t.replyHtml(U("<b>x</b> https://e.org")), U("<b>x</b> ") + link);
        QCOMPARE(t.replyHtml(U("<code>https://e.org</code>")), U("https://e.org"));
        QCOMPARE(t.replyHtml(U("<pre>https://e.org</pre>")), U("<pre>https://e.org</pre>"));
        QCOMPARE(t.html(U("a<span data-mx-spoiler>https://e.org</span>")), U("a") + spoiler(13));
        QCOMPARE(t.model.spoilersShown(0), U("a") + link);
    }

    // Planted-bug: the link's tags counted as drawn characters, so a
    // message of addresses under the cap is kTooLong.
    void linkTagsDoNotCount()
    {
        QString in;
        // each "https://e.org " draws 14 characters and its tags add 30
        for (int i = 0; i < TimelineModel::kMaxDrawn / 14 - 10; ++i)
            in += QStringLiteral("https://e.org ");
        const QString got = t.html(U("<b>x</b>") + in);
        QVERIFY(got != QLatin1String(TimelineModel::kTooLong));
        QVERIFY(got.contains(QLatin1String("<a href=")));
    }

    // Audit finding I3 (2026-11-17), test first: a "'" in an href is
    // passed on, and StyledText ends the value there and takes the second
    // href it then finds. Every <a> must be one href, quoted with '"',
    // holding no quote. The I3 row fails until the fix; the guard rows
    // must keep passing.
    // Planted-bug (guard rows): the '"' in an href is not made %22.
    void auditI3QuoteInHtmlHref_data()
    {
        QTest::addColumn<QString>("in");
        QTest::newRow("I3 single quote") << U("<a href=\"https://a/'href='file:///etc/passwd'\">x</a>");
        QTest::newRow("guard: double quote in single-quoted href") << U("<a href='https://a/\"href=\"file:///p'>x</a>");
        QTest::newRow("guard: plain link") << U("<a href=\"https://a/b?c=1&amp;d=2\">x</a>");
    }
    void auditI3QuoteInHtmlHref()
    {
        QFETCH(QString, in);
        const QString got = t.html(in);
        QVERIFY(got.contains(QLatin1String("<a ")));
        static const QRegularExpression one(QStringLiteral("^<a href=\"https://[^\"'\\s<>]*\">"));
        QVERIFY2(one.match(got.mid(got.indexOf(QLatin1String("<a ")))).hasMatch(), qPrintable(got));
    }

    // Planted-bug: the tags still open at the end are not closed (the last
    // loop of renderHtml dropped).
    void hugeInput()
    {
        QElapsedTimer timer;
        timer.start();
        // 1 MB of text; a Matrix event is at most 64 KiB, so this is far
        // past anything a server delivers
        // (drawn, that much is too long: auditUC1)
        const QString words = QStringLiteral("word ").repeated(200000);
        QCOMPARE(t.html(words), QLatin1String(TimelineModel::kTooLong));
        const QString event = QStringLiteral("word ").repeated(13000);
        QCOMPARE(t.html(event), event);
        const int n = 100000;
        const QString nested = t.html(QStringLiteral("<b>").repeated(n) + QStringLiteral("x"));
        QCOMPARE(nested, QStringLiteral("<b>").repeated(n) + QStringLiteral("x") + QStringLiteral("</b>").repeated(n));
        QCOMPARE(t.html(QStringLiteral("<span data-mx-spoiler>").repeated(n) + QStringLiteral("x")), spoiler(1));
        QCOMPARE(t.html(QStringLiteral("</i>").repeated(n) + QStringLiteral("x")), QStringLiteral("x"));
        QVERIFY2(timer.elapsed() < 30000, qPrintable(QString::number(timer.elapsed())));
    }

    // Planted-bug: the same as hugeInput (the last closing loop dropped):
    // the 64 KiB worst cases also check their closing tags.
    void worstCaseEventSize()
    {
        // inputs that make a regular expression scan to the end from every
        // position; at the 64 KiB a Matrix event can have, each must stay
        // well under a second on the host (the phone is some 5 to 10 times
        // slower)
        const int size = 65536;
        struct Case { const char *name; QString in; };
        const Case cases[] = {
            { "open tags without >", QStringLiteral("<a").repeated(size / 2) },
            { "reply opens without close", QStringLiteral("<mx-reply>").repeated(size / 10) },
            { "entities without ;", QStringLiteral("&#1").repeated(size / 3) },
            { "lt only", QStringLiteral("<").repeated(size) },
        };
        for (const Case &c : cases) {
            QElapsedTimer timer;
            timer.start();
            t.html(c.in);
            qInfo("%s: %lld ms", c.name, static_cast<long long>(timer.elapsed()));
            QVERIFY2(timer.elapsed() < 1000, c.name);
        }
        const QString closed = t.html(QStringLiteral("<i>").repeated(size / 3));
        QCOMPARE(closed.count(QStringLiteral("</i>")), size / 3);
    }

    // Planted-bug: a close tag walks the whole stack for an opener that is
    // not there, or attribute() compiles its expression per call (audit
    // UC9: over a second each on the host before, quadratic in the input).
    void auditUC9NoQuadraticWork()
    {
        const int n = 9000;
        QElapsedTimer timer;
        timer.start();
        const QString unmatched = t.html(QStringLiteral("<b>").repeated(n) + QStringLiteral("</q>").repeated(n));
        const qint64 closes = timer.restart();
        const QString images = t.html(QStringLiteral("<img alt=\"a\">").repeated(4000));
        const qint64 alts = timer.elapsed();
        qInfo("unmatched closes: %lld ms, image alts: %lld ms", static_cast<long long>(closes), static_cast<long long>(alts));
        QCOMPARE(unmatched, QStringLiteral("<b>").repeated(n) + QStringLiteral("</b>").repeated(n));
        QCOMPARE(images, QStringLiteral("a").repeated(4000));
        QVERIFY2(closes < 250, qPrintable(QString::number(closes)));
        QVERIFY2(alts < 250, qPrintable(QString::number(alts)));
        // reply fallbacks: many opens and one close, many pairs (UC12's
        // removal; planted-bug: the close searched again from every open)
        timer.restart();
        t.html(QStringLiteral("<mx-reply>").repeated(n) + QStringLiteral("</mx-reply>x"));
        t.html(QStringLiteral("<mx-reply>q</mx-reply>").repeated(n) + QStringLiteral("x"));
        const qint64 replies = timer.elapsed();
        qInfo("reply fallbacks: %lld ms", static_cast<long long>(replies));
        QVERIFY2(replies < 250, qPrintable(QString::number(replies)));
        QCOMPARE(t.html(QStringLiteral("<mx-reply>q</mx-reply>").repeated(50) + QStringLiteral("x")), QStringLiteral("x"));
        // a close still finds its opener under others, and closes them
        QCOMPARE(t.html(QStringLiteral("<i>").repeated(3) + QStringLiteral("<b>x") + QStringLiteral("</i>")),
                 QStringLiteral("<i><i><i><b>x</b></i></i></i>"));
    }

    // Planted-bug: a list item's indent is not counted (drawn += 6 * lists
    // dropped), so nested lists pass whole and Qt 5.6 draws 6 characters
    // per open list for each item: 2.4 KB drew 540 000, 12.8 KB 15 million
    // (585 MB on the host, audit UC1). Checked by what StyledText would
    // draw from the output, not by the renderer's own time.
    void auditUC1DrawnLengthCap()
    {
        const QString tooLong = QLatin1String(TimelineModel::kTooLong);
        // Qt 5.6 qquickstyledtext.cpp: each <li> adds tabsize (6) no-break
        // spaces per open list, plus the text between the tags
        auto drawn = [](const QString &out) {
            static const QRegularExpression tag(QStringLiteral("<(/?)([a-z0-9]+)[^>]*>"));
            qint64 n = 0;
            int lists = 0, at = 0;
            QRegularExpressionMatchIterator it = tag.globalMatch(out);
            while (it.hasNext()) {
                const QRegularExpressionMatch m = it.next();
                n += m.capturedStart() - at;
                at = m.capturedEnd();
                const QString name = m.captured(2);
                if (name == QLatin1String("ul") || name == QLatin1String("ol"))
                    lists += m.capturedLength(1) ? -1 : 1;
                else if (name == QLatin1String("li") && !m.capturedLength(1))
                    n += 6 * lists;
            }
            return n + out.size() - at;
        };
        const int size = 65536;
        QString deep4;
        for (int i = 0; i < 4; ++i) deep4 += QStringLiteral("<ul>");
        // hostile: deep and short, deep and the whole event, deep under a
        // spoiler's cover, deep inside a quote's markup
        const QStringList hostile = {
            QStringLiteral("<ul>").repeated(300) + QStringLiteral("<li>").repeated(300),
            QStringLiteral("<ol>").repeated(size / 8) + QStringLiteral("<li>").repeated(size / 8),
            QStringLiteral("<ul><li>").repeated(size / 8),
            QStringLiteral("<blockquote><ul>").repeated(400) + QStringLiteral("<li>x</li>").repeated(400),
        };
        for (const QString &in : hostile) {
            const QString out = t.html(in);
            QVERIFY2(out == tooLong || drawn(out) <= TimelineModel::kMaxDrawn,
                     qPrintable(QStringLiteral("%1 bytes draw %2").arg(in.size()).arg(drawn(out))));
            QCOMPARE(t.replyHtml(in), tooLong);
        }
        // the spoilers shown at a tap go through the same cap
        t.html(QStringLiteral("<span data-mx-spoiler>") + hostile.first() + QStringLiteral("</span>"));
        QCOMPARE(t.model.spoilersShown(0), tooLong);
        // the longest ordinary messages a 64 KiB event holds still show
        QString prose, flat = QStringLiteral("<ul>"), lists = deep4;
        while (prose.size() < size - 100) prose += QStringLiteral("Lorem ipsum dolor sit amet. ");
        while (flat.size() < size - 100) flat += QStringLiteral("<li>an item</li>");
        while (lists.size() < size - 100) lists += QStringLiteral("<li>x</li>");
        for (const QString &in : { prose, flat, lists }) {
            const QString out = t.html(in);
            QVERIFY2(out != tooLong, qPrintable(in.left(40)));
            QVERIFY(drawn(out) <= TimelineModel::kMaxDrawn);
        }
        // a short list two levels deep is not affected at all
        QCOMPARE(t.html(QStringLiteral("<ul><li>a<ul><li>b</li></ul></li></ul>")),
                 QStringLiteral("<ul><li>a<ul><li>b</li></ul></li></ul>"));
    }

    // Planted-bug: askEmotes without the cap (every distinct address of a
    // message asked: FFI-2, some 2000 downloads from one message), or the
    // cap counted after the cached ones are left out (each new showing of
    // the row asks the next 64).
    void auditFFI2EmotesPerMessage()
    {
        Timeline fresh;
        QSignalSpy asked(&fresh.model, &TimelineModel::emoteWanted);
        QString html;
        for (int i = 0; i < 2000; ++i)
            html += QStringLiteral("<img src=\"mxc://example.org/e%1\" alt=\":e%1:\">").arg(i);
        QVariantList reactions;
        for (int i = 0; i < 10; ++i)
            reactions << QVariantMap { { "key", QStringLiteral("mxc://example.org/r%1").arg(i) }, { "count", 1 } };
        const QVariantMap item { { "id", "a" }, { "html", html }, { "reactions", reactions } };
        fresh.model.setItems({ item });
        QCOMPARE(asked.count(), TimelineModel::kMaxEmotesPerItem);
        QCOMPARE(asked.first().first().toString(), QStringLiteral("mxc://example.org/e0"));
        // the first ones arrive; the item comes again: nothing new is asked
        for (int i = 0; i < TimelineModel::kMaxEmotesPerItem; ++i)
            fresh.model.setEmotePath(QStringLiteral("mxc://example.org/e%1").arg(i), emotePath);
        asked.clear();
        QVariantMap again = item;
        again.insert(QStringLiteral("id"), QStringLiteral("b"));
        fresh.model.setItems({ again });
        QCOMPARE(asked.count(), 0);
        // past the cap an emoji stays its name
        QVERIFY(fresh.model.data(fresh.model.index(0), fresh.role("html")).toString().contains(QStringLiteral(":e64:")));
    }

    // Planted-bug: linkHostsIn compares the whole text with the link (every
    // linked word asks), or not at all (the look-alike opens), takes the
    // text only up to a nested tag (a split "bank.<b>example</b>" passes),
    // stops at the first link to the address (a decoy before it), or reads
    // the sender's markup instead of what is drawn (entities, a picture's
    // name, invisible characters).
    void auditUC8LinkTextNamesAnotherHost_data()
    {
        QTest::addColumn<QString>("html");
        QTest::addColumn<QString>("link");
        QTest::addColumn<QString>("shown");
        QTest::addColumn<QString>("goes");
        QTest::newRow("look-alike") << "<a href=\"https://evil.example/x\">https://bank.example</a>"
                                    << "https://evil.example/x" << "bank.example" << "evil.example";
        QTest::newRow("bare domain") << "see <a href=\"https://evil.example\">bank.example</a>"
                                     << "https://evil.example" << "bank.example" << "evil.example";
        QTest::newRow("split by tags") << "<a href=\"https://evil.example\">bank.<b>exa</b>mple/login</a>"
                                       << "https://evil.example" << "bank.example" << "evil.example";
        QTest::newRow("user part") << "<a href=\"https://bank.example@evil.example/\">bank.example</a>"
                                   << "https://bank.example@evil.example/" << "bank.example" << "evil.example";
        QTest::newRow("same host") << "<a href=\"https://bank.example/a?b=1\">https://bank.example</a>"
                                   << "https://bank.example/a?b=1" << "" << "";
        QTest::newRow("www and case") << "<a href=\"https://www.Bank.example\">bank.example</a>"
                                      << "https://www.Bank.example" << "" << "";
        QTest::newRow("words") << "<a href=\"https://evil.example\">click here</a>"
                               << "https://evil.example" << "" << "";
        QTest::newRow("number") << "<a href=\"https://evil.example\">version 1.5</a>"
                                << "https://evil.example" << "" << "";
        QTest::newRow("other link") << "<a href=\"https://a.example\">b.example</a>"
                                    << "https://c.example" << "" << "";
        QTest::newRow("decoy first") << "<a href=\"https://evil.example\">x</a> and <a href=\"https://evil.example\">https://bank.example</a>"
                                     << "https://evil.example" << "bank.example" << "evil.example";
        QTest::newRow("decoy in reply fallback") << "<mx-reply><a href=\"https://evil.example\">x</a></mx-reply><a href=\"https://evil.example\">bank.example</a>"
                                                 << "https://evil.example" << "bank.example" << "evil.example";
        QTest::newRow("numeric entities") << "<a href=\"https://evil.example\">https&#58;//bank&#46;example</a>"
                                          << "https://evil.example" << "bank.example" << "evil.example";
        QTest::newRow("picture's name") << "<a href=\"https://evil.example\"><img alt=\"https://bank.example\"></a>"
                                        << "https://evil.example" << "bank.example" << "evil.example";
        QTest::newRow("zero-width inside") << QString::fromUtf8("<a href=\"https://evil.example\">bank\xE2\x80\x8B.example</a>")
                                           << "https://evil.example" << "bank.example" << "evil.example";
        QTest::newRow("under a spoiler") << "<a href=\"https://evil.example\"><span data-mx-spoiler>bank.example</span></a>"
                                         << "https://evil.example" << "bank.example" << "evil.example";
        // 0.9.2: an address linked by Rustrx names its own host
        QTest::newRow("auto-linked address") << "<b>see</b> https://bank.example/x" << "https://bank.example/x" << "" << "";
        QTest::newRow("auto-linked domain") << "<b>see</b> bank.com" << "https://bank.com" << "" << "";
        QTest::newRow("mail") << "<a href=\"mailto:x@evil.example\">bank.example</a>"
                              << "mailto:x@evil.example" << "" << "";
    }
    void auditUC8LinkTextNamesAnotherHost()
    {
        QFETCH(QString, html);
        QFETCH(QString, link);
        QFETCH(QString, shown);
        QFETCH(QString, goes);
        // through the model, as the delegate asks: the message, and a quote
        Timeline m;
        m.model.setItems({ QVariantMap { { "id", "m" }, { "html", html } } });
        const QVariantMap got = m.model.linkHosts(0, link);
        QCOMPARE(got.value(QStringLiteral("shown")).toString(), shown);
        QCOMPARE(got.value(QStringLiteral("goes")).toString(), goes);
        m.model.setItems({ QVariantMap { { "id", "q" }, { "reply_to", QVariantMap { { "html", html } } } } });
        QCOMPARE(m.model.linkHosts(0, link).value(QStringLiteral("goes")).toString(), goes);
    }

    // The author's spec of 12-05: a <pre> (with or without <code>) in a
    // message is a code block between kCodeOpen and kCodeClose, its text
    // escaped and as sent, the text around it going on before and after;
    // a <code> outside one stays a bare <code>.
    // Planted-bugs: the reopen loop after a block left out (the bold
    // after the block lost); the leading/trailing new line kept; tags
    // inside a block put out (open = tag); a spoiler in a block shown.
    void codeBlocks_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        QTest::newRow("text, block, text")
                << U("<p>a</p>\n<pre><code class=\"language-rust\">fn x() {\n    1 &lt; 2\n}\n</code></pre>\n<p>b</p>")
                << U("<p>a</p>\n<rustrx-code><rustrx-lang>rust</rustrx-lang>fn x() {\n    1 &lt; 2\n}</rustrx-code>\n<p>b</p>");
        QTest::newRow("two blocks") << U("<pre>a</pre>x<pre>b</pre>")
                                    << U("<rustrx-code>a</rustrx-code>x<rustrx-code>b</rustrx-code>");
        QTest::newRow("open tags closed and opened again")
                << U("<b>x<pre>c</pre>y</b>") << U("<b>x</b><rustrx-code>c</rustrx-code><b>y</b>");
        QTest::newRow("in a quote") << U("<blockquote>q<pre>c</pre></blockquote>")
                                    << U("<p><i>q</i></p><rustrx-code>c</rustrx-code><p><i></i></p>");
        QTest::newRow("in a link") << U("<a href=\"https://e.org\">l<pre>c</pre></a>")
                                   << U("<a href=\"https://e.org\">l</a><rustrx-code>c</rustrx-code><a href=\"https://e.org\"></a>");
        QTest::newRow("tags inside dropped") << U("<pre><b>a</b><br>b<font color=\"#ff0000\">c</font><a href=\"https://e.org\">d</a></pre>")
                                             << U("<rustrx-code>a\nbcd</rustrx-code>");
        QTest::newRow("no Twemoji, entities") << U("<pre>\xf0\x9f\x98\x80 &#60;b&#62; &amp; &quot;</pre>")
                                              << U("<rustrx-code>\xf0\x9f\x98\x80 &lt;b&gt; &amp; &quot;</rustrx-code>");
        QTest::newRow("picture's name") << U("<pre>a<img src=\"mxc://example.org/wide\" alt=\":w&lt;:\">b</pre>")
                                        << U("<rustrx-code>a:w&lt;:b</rustrx-code>");
        QTest::newRow("spoiler inside covered") << U("<pre>a<span data-mx-spoiler>s\u00e9\nt</span>b</pre>")
                                                << U("<rustrx-code>a\u2588\u2588\n\u2588b</rustrx-code>");
        QTest::newRow("block inside a spoiler stays covered") << U("<span data-mx-spoiler><pre>abc</pre></span>")
                                                              << spoiler(3);
        QTest::newRow("unclosed block") << U("x<pre>a\nb") << U("x<rustrx-code>a\nb</rustrx-code>");
        QTest::newRow("only the first and last new line go") << U("<pre>\n\na\n\n</pre>")
                                                              << U("<rustrx-code>\na\n</rustrx-code>");
        QTest::newRow("inline") << U("a <code>x &lt; y</code> b") << U("a <code>x &lt; y</code> b");
        QTest::newRow("inline in a block is the block's") << U("<pre><code>x</code></pre>")
                                                          << U("<rustrx-code>x</rustrx-code>");
        QTest::newRow("inline in a spoiler covered") << U("<span data-mx-spoiler><code>ab</code></span>") << spoiler(2);
        // 0.9.3 B2: the language as one of the highlighter's names, the
        // sender's word never as it was. Planted-bugs: the class put out
        // as sent (a tag or quote in the mark), an alias not mapped, a
        // second <code> in the block naming another language
        QTest::newRow("alias mapped") << U("<pre><code class=\"language-py\">x</code></pre>")
                                      << U("<rustrx-code><rustrx-lang>python</rustrx-lang>x</rustrx-code>");
        QTest::newRow("other classes beside it") << U("<pre><code class=\"hljs language-JS other\">x</code></pre>")
                                                 << U("<rustrx-code><rustrx-lang>js</rustrx-lang>x</rustrx-code>");
        QTest::newRow("unknown language: none") << U("<pre><code class=\"language-brainfuck\">x</code></pre>")
                                                << U("<rustrx-code>x</rustrx-code>");
        QTest::newRow("markup in the class: none")
                << U("<pre><code class=\"language-rust&quot;&gt;&lt;b&gt;\">x</code></pre>") << U("<rustrx-code>x</rustrx-code>");
        QTest::newRow("the first code's language")
                << U("<pre><code class=\"language-rust\">a</code><code class=\"language-sh\">b</code></pre>")
                << U("<rustrx-code><rustrx-lang>rust</rustrx-lang>ab</rustrx-code>");
        QTest::newRow("each block its own")
                << U("<pre><code class=\"language-rust\">a</code></pre><pre>b</pre>")
                << U("<rustrx-code><rustrx-lang>rust</rustrx-lang>a</rustrx-code><rustrx-code>b</rustrx-code>");
    }
    void codeBlocks()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.html(in), out);
    }

    // Planted-bug: renderReply passes codeMarks (a quote gets the markers,
    // which its StyledText label would show as nothing).
    void quoteKeepsPreBare()
    {
        QCOMPARE(t.replyHtml(U("a<pre>c</pre><code>d</code>")), U("a<pre>c</pre>d"));
    }

    // The spoilers a reader opened: the block's text shown.
    // Planted-bug: spoilersShown without codeMarks.
    void codeBlockSpoilerShown()
    {
        Timeline m;
        m.model.setItems({ QVariantMap { { "id", "m" }, { "event_id", "$e" },
                                         { "html", U("<pre>a<span data-mx-spoiler>s</span></pre>") } } });
        QCOMPARE(m.model.spoilersShown(0), U("<rustrx-code>as</rustrx-code>"));
    }

    // A code block counts its characters to the drawn cap (audit UC1).
    // Planted-bug: codeAdd without drawn += (a 300 000 character block
    // drawn).
    void codeBlockCountsToTheCap()
    {
        const QString big = QStringLiteral("<pre>") + QString(TimelineModel::kMaxDrawn + 10, QLatin1Char('x')) + QStringLiteral("</pre>");
        QCOMPARE(t.html(big), QString::fromLatin1(TimelineModel::kTooLong));
    }

    // A plain body's ``` fences (spec item 4, a client that sends no
    // HTML). Planted-bugs: the closing fence matched with fewer backticks
    // than the opening one; the code linkified; the empty lines next to a
    // fence kept (an empty line above the box); an info string with a
    // backtick taken as a fence.
    void plainBodyFences_data()
    {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("out");
        QTest::newRow("text, block, text") << U("look:\n\n```rust\nfn x() {\n\tlet a = 1 < 2; // https://e.org\n}\n```\nthere")
                                           << U("look:<rustrx-code><rustrx-lang>rust</rustrx-lang>fn x() {\n\tlet a = 1 &lt; 2; // https://e.org\n}</rustrx-code>there");
        QTest::newRow("two blocks") << U("```\na\n```\nb\n```\nc\n```")
                                    << U("<rustrx-code>a</rustrx-code>b<rustrx-code>c</rustrx-code>");
        QTest::newRow("longer fence holds a shorter one") << U("````\n```\nx\n````")
                                                          << U("<rustrx-code>```\nx</rustrx-code>");
        QTest::newRow("unclosed runs to the end") << U("a\n```\nb\n\nc") << U("a<rustrx-code>b\n\nc</rustrx-code>");
        QTest::newRow("indented up to three") << U("   ```\n  x\n   ```") << U("<rustrx-code>  x</rustrx-code>");
        QTest::newRow("four spaces are no fence") << U("    ```\nx") << U("    ```<br>x");
        QTest::newRow("inline backticks are no fence") << U("use ```x``` here") << U("use ```x``` here");
        QTest::newRow("info string with a backtick") << U("```a`b\nx") << U("```a`b<br>x");
        // 0.9.3 B2: the info string's first word, mapped; unknown: none
        QTest::newRow("info string") << U("``` Python extra\nx\n```") << U("<rustrx-code><rustrx-lang>python</rustrx-lang>x</rustrx-code>");
        QTest::newRow("unknown info string") << U("```<b>\nx\n```") << U("<rustrx-code>x</rustrx-code>");
        QTest::newRow("no fence: linkified as before") << U("see https://e.org\nok") << U("see <a href=\"https://e.org\">https://e.org</a><br>ok");
    }
    void plainBodyFences()
    {
        QFETCH(QString, in);
        QFETCH(QString, out);
        QCOMPARE(t.bodyHtml(in), out);
    }

    // Big emoji (0.9.1): a message of emoji only, white space aside, draws
    // them at bigEmojiSize; text beside them, a symbol Twemoji has no
    // picture for, or 0 (off) leaves the usual size. Planted-bugs: return
    // true for an empty text; skip the Twemoji check (letters counted);
    // forget m_rendered on a new size (the old height stayed).
    void bigEmoji()
    {
        QVERIFY(TimelineModel::emojiOnly(U("\xF0\x9F\x98\x80")));
        QVERIFY(TimelineModel::emojiOnly(U(" \xF0\x9F\x98\x80 \xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD\n")));
        QVERIFY(!TimelineModel::emojiOnly(U("hi \xF0\x9F\x98\x80")));
        QVERIFY(!TimelineModel::emojiOnly(QString()));
        QVERIFY(!TimelineModel::emojiOnly(U("   ")));
        QVERIFY(!TimelineModel::emojiOnly(U("1")));
        t.model.setBigEmojiSize(3 * kEmote);
        QCOMPARE(t.bodyHtml(U("\xF0\x9F\x98\x80")), twemoji("1f600", 3 * kEmote));
        QCOMPARE(t.bodyHtml(U("a \xF0\x9F\x98\x80")), QStringLiteral("a ") + twemoji("1f600", kEmote));
        // the same row again after the size changed: drawn anew
        QVariantMap item { { "id", "same" }, { "type", "text" }, { "body", U("\xF0\x9F\x98\x80") } };
        t.model.setItems({ item });
        QCOMPARE(t.model.data(t.model.index(0), t.role("body_html")).toString(), twemoji("1f600", 3 * kEmote));
        t.model.setBigEmojiSize(0);
        QCOMPARE(t.model.data(t.model.index(0), t.role("body_html")).toString(), twemoji("1f600", kEmote));
    }

    // revision goes up when a row changes in place (a message removed:
    // its neighbours' run of removed messages is read again), not when
    // nothing changed. Planted-bug: bump it only when the count changes.
    void revisionOnInPlaceChange()
    {
        QVariantMap a { { "id", "ra" }, { "kind", "event" }, { "type", "text" }, { "body", "x" } };
        t.model.setItems({ a });
        const int before = t.model.revision();
        t.model.setItems({ a });
        QCOMPARE(t.model.revision(), before);
        a.insert("type", "redacted");
        t.model.setItems({ a });
        QVERIFY(t.model.revision() > before);
    }

    // a tap on a run of removed messages opens the whole run (runRow's
    // "open" on each of its rows), not the rows beyond it, and bumps the
    // revision; a new room forgets it. Planted-bugs: open the tapped row
    // only; walk past a row that is no removed message.
    void openRun()
    {
        auto row = [](const char *id, const char *type) {
            return QVariant(QVariantMap { { "id", id }, { "kind", "event" }, { "type", type } });
        };
        // oldest first: rows newest first are b2, x3, x2, x1, a1
        t.model.setItems({ row("a1", "text"), row("x1", "redacted"), row("x2", "redacted"), row("x3", "redacted"), row("b2", "text") });
        const int before = t.model.revision();
        t.model.openRun(2);
        QVERIFY(t.model.revision() > before);
        QCOMPARE(t.model.runRow(1).value("open").toBool(), true);
        QCOMPARE(t.model.runRow(2).value("open").toBool(), true);
        QCOMPARE(t.model.runRow(3).value("open").toBool(), true);
        QVERIFY(!t.model.runRow(0).contains("open"));
        QVERIFY(!t.model.runRow(4).contains("open"));
        t.model.clear();
        t.model.setItems({ row("x1", "redacted") });
        QVERIFY(!t.model.runRow(0).contains("open"));
    }

    // the server notice's mark reaches QML as a role (the delegate's icon).
    // Planted-bug: leave "server_notice" out of the role names.
    void serverNoticeRole()
    {
        QVERIFY(t.role("server_notice") >= 0);
        QCOMPARE(t.row({ { "type", "text" }, { "body", "limit" }, { "server_notice", true } }, "server_notice").toBool(), true);
    }

    // the devices a refused send names reach QML as a list of maps (the
    // failed message's Block, the author's 12-08).
    // Planted-bug: leave "send_error_devices" out of the role names.
    void sendErrorDevicesRole()
    {
        QVERIFY(t.role("send_error_devices") >= 0);
        const QVariantList devices { QVariantMap { { "user_id", "@bob:x" }, { "device_id", "DEV" } } };
        const QVariantList got = t.row({ { "type", "text" }, { "body", "hi" }, { "send_state", "failed" },
                                         { "send_error", "unsigned_device" }, { "send_error_devices", devices } },
                                       "send_error_devices").toList();
        QCOMPARE(got.size(), 1);
        QCOMPARE(got.at(0).toMap().value("device_id").toString(), QStringLiteral("DEV"));
        QCOMPARE(got.at(0).toMap().value("user_id").toString(), QStringLiteral("@bob:x"));
    }

    // "Show formatting" off: the html role is empty, so the row shows its
    // plain body; on again, the HTML is back. Planted-bug: ignore
    // m_plainText in data().
    void plainText()
    {
        QVariantMap item { { "id", "p" }, { "type", "text" }, { "body", "bold" }, { "html", "<b>bold</b>" } };
        t.model.setItems({ item });
        QVERIFY(!t.model.data(t.model.index(0), t.role("html")).toString().isEmpty());
        t.model.setPlainText(true);
        QVERIFY(t.model.data(t.model.index(0), t.role("html")).toString().isEmpty());
        QCOMPARE(t.model.data(t.model.index(0), t.role("body_html")).toString(), QStringLiteral("bold"));
        t.model.setPlainText(false);
        QVERIFY(!t.model.data(t.model.index(0), t.role("html")).toString().isEmpty());
    }

    // Only mentions (room search): others' messages with the highlight,
    // readable and sent; an empty text lists them all; a call (highlighted
    // by the call push rule) is none. Planted-bugs: keep own highlighted
    // rows; let a removed one through; drop the call check.
    void mentions()
    {
        auto row = [](const char *id, bool hl, bool own, const char *type, const char *body) {
            return QVariant(QVariantMap { { "id", id }, { "kind", "event" }, { "event_id", QString("$") + id },
                                          { "highlight", hl }, { "is_own", own }, { "type", type }, { "body", body } });
        };
        t.model.setItems({ row("a", true, false, "text", "hi Mo"), row("b", false, false, "text", "hi all"),
                           row("c", true, true, "text", "me Mo"), row("d", true, false, "redacted", ""),
                           row("e", true, false, "notice", "Mo: build failed"), row("f", true, false, "call", "Call") });
        QVariantList all = t.model.searchMentions(QString(), 10);
        QCOMPARE(all.size(), 2);
        // newest first, as the rows (setItems takes them oldest first)
        QCOMPARE(all.at(0).toMap().value("event_id").toString(), QStringLiteral("$e"));
        QCOMPARE(all.at(1).toMap().value("event_id").toString(), QStringLiteral("$a"));
        QCOMPARE(t.model.searchMentions(QStringLiteral("Call"), 10).size(), 0);
        QCOMPARE(t.model.searchMentions(QStringLiteral("build"), 10).size(), 1);
        QCOMPARE(t.model.searchMentions(QString(), 1).size(), 1);
    }
};

QTEST_GUILESS_MAIN(TestRenderHtml)
#include "tst_renderhtml.moc"
