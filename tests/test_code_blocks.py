# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/code-blocks.js, a message's code blocks and inline code (the author's
spec of 12-05), run under node (skipped without it), and the delegate's
wiring and text colour. Each test names the bug it catches."""

import json
import re
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
needs_node = pytest.mark.skipif(not NODE, reason="node not installed")


def run(expr):
    # its .import of markup.js as Qt does it: that file's functions as Markup
    markup = (ROOT / "qml/markup.js").read_text(encoding="utf-8").replace(".pragma library", "")
    src = (ROOT / "qml/code-blocks.js").read_text(encoding="utf-8").replace(".pragma library", "") \
        .replace('.import "markup.js" as Markup', "")
    src = "var Markup = (function () {\n" + markup + "\nreturn { escaped: escaped } })()\n" + src
    script = src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def code(rel):
    """A QML file without its // comments."""
    text = (ROOT / rel).read_text(encoding="utf-8")
    return re.sub(r"(?m)^\s*//.*$", "", text)


@needs_node
@pytest.mark.parametrize("html, parts", [
    # text, block, text: the blank text between </p> and the block left out
    # (planted-bug: blank() not checked, an empty Label above each box)
    # and each text part without its paragraph's open and close at its ends
    # (planted-bug: trimmed() left out, an empty line above and below each
    # box, seen on the C2)
    ("<p>a</p>\n<rustrx-code>x &lt; 1</rustrx-code>\n<p>b</p>",
     [{"code": False, "text": "a"}, {"code": True, "text": "x < 1"}, {"code": False, "text": "b"}]),
    ("<p>a</p><p>b</p><rustrx-code>c</rustrx-code><p>d <b>e</b></p>\n<p>f</p>",
     [{"code": False, "text": "a</p><p>b"}, {"code": True, "text": "c"}, {"code": False, "text": "d <b>e</b></p>\n<p>f"}]),
    # two blocks, nothing between them
    ("<rustrx-code>a</rustrx-code><rustrx-code>b</rustrx-code>",
     [{"code": True, "text": "a"}, {"code": True, "text": "b"}]),
    # the closed and reopened tags around a block draw nothing: left out
    ("<p><i>q</i></p><rustrx-code>c</rustrx-code><p><i></i></p>",
     [{"code": False, "text": "<i>q</i>"}, {"code": True, "text": "c"}]),
    # a picture alone is not blank
    ('<img src="file:///e.png" width="1" height="1" align="middle"><rustrx-code>c</rustrx-code>',
     [{"code": False, "text": '<img src="file:///e.png" width="1" height="1" align="middle">'}, {"code": True, "text": "c"}]),
    # no block (inline code only): one text part as it is
    ("<p>plain <code>x</code></p>", [{"code": False, "text": "<p>plain <code>x</code></p>"}]),
    # an unclosed mark (never made by the model) stays text
    ("a<rustrx-code>b", [{"code": False, "text": "a<rustrx-code>b"}]),
])
def test_parts(html, parts):
    assert run("parts(%s)" % json.dumps(html)) == parts


@needs_node
@pytest.mark.parametrize("escaped, plain", [
    # planted-bug: "&amp;" decoded first, so code that shows "&lt;" became "<"
    ("&amp;lt; &lt;b&gt;", "&lt; <b>"),
    ("&quot;x&quot; it&apos;s a&nbsp;b &amp;&amp;", "\"x\" it's a b &&"),
    # indents and lines kept (planted-bug: a trim())
    ("  a\n\tb\n", "  a\n\tb\n"),
])
def test_code_as_sent(escaped, plain):
    assert run("parts(%s)[0].text" % json.dumps("<rustrx-code>" + escaped + "</rustrx-code>")) == plain


@needs_node
def test_marked():
    """A block goes to MessageText, inline code alone stays in the Label as
    RichText. Planted-bug: marked() true on inline code (every such row
    built as a Column of parts, slower on the C2)."""
    assert run("[marked('a <code>b</code>'), marked('<rustrx-code>x</rustrx-code>'), marked('a &lt;code&gt;'), marked('')]") \
        == [False, True, False, False]
    assert run("[rich('a <code>b</code>'), rich('<rustrx-code>x</rustrx-code>'), rich(null)]") == [True, False, False]


@needs_node
def test_rich_text():
    """Inline code as RichText: the span with the given look and a space on
    each side, links in the link colour (planted-bug: left out, RichText
    draws them blue), paragraphs without margins."""
    look = '{link: "#aabbcc", background: "#101010", colour: "#ffffff", font: "Liberation Mono", size: 24}'
    out = run("richText(%s, %s)" % (json.dumps('<p>a <code>x&lt;y</code> <a href="https://e.org">l</a></p>'), look))
    assert out == ('<p style="margin-top:0;margin-bottom:0">a <span style="background-color:#101010;color:#ffffff;'
                   "font-family:'Liberation Mono';font-size:24px\">&nbsp;x&lt;y&nbsp;</span> "
                   '<a style="color:#aabbcc" href="https://e.org">l</a></p>')
    assert run("[rich('a <code>b</code>'), rich('a <b>b</b>')]") == [True, False]


def test_delegate_text_colour():
    """The author's spec of 12-05: one text colour. Planted-bugs: the own
    tint back in mainColor; the mention's highlight colour back on the
    body."""
    s = code("qml/components/MessageDelegate.qml")
    main = re.search(r"readonly property color mainColor: ([^\n]*)", s).group(1)
    assert "own" not in main and main.strip() == "highlighted ? Theme.highlightColor : Theme.primaryColor"
    body = re.search(r"id: body\n(.*?)\n                            text: \{", s, re.S).group(1)
    colour = re.search(r"\n\s*color: ([^\n]*)", body).group(1)
    assert "mention" not in colour and "highlightColor" not in colour


def test_delegate_draws_code_through_message_text():
    """Planted-bug: the body Label left visible beside MessageText (the
    text twice), or MessageText given the html without the mention
    colours or the opened spoilers."""
    s = code("qml/components/MessageDelegate.qml")
    assert "visible: !codeShown" in s
    assert 'if (codeShown) return ""' in s
    m = re.search(r"MessageText \{(.*?)\n                                \}", s, re.S).group(1)
    assert "SenderColours.colourMentions(spoilersShown.length ? spoilersShown : htmlText" in m
    assert "onLinkTapped: msg.linkTapped(link)" in m
    # inline code alone: the Label as RichText through richText (planted-bug:
    # textFormat left StyledText, the code without its box)
    assert "textFormat: codeInline ? Text.RichText" in s
    assert "if (codeInline) return CodeBlocks.richText(SenderColours.colourMentions(spoilersShown.length ? spoilersShown : htmlText" in s


def test_code_box_look():
    """The code's look comes from Tunables (the author's numbers): white on
    near-black in Liberation Mono, the code plain text, so nothing in it is
    read as markup. Planted-bug: the code Label as StyledText."""
    t = code("qml/singletons/Tunables.qml")
    assert 'codeBackground: "#101010"' in t and 'codeColour: "#ffffff"' in t and 'codeFont: "Liberation Mono"' in t
    m = code("qml/components/MessageText.qml")
    box = m[m.index("id: codeBox"):]
    # plain text unless highlight() gave the coloured StyledText (0.9.3)
    assert "textFormat: box.coloured.length ? Text.StyledText : Text.PlainText" in box
    assert "text: box.coloured.length ? box.coloured : box.partText" in box
    assert "color: Tunables.codeColour" in box and "font.family: Tunables.codeFont" in box
    assert "color: Tunables.codeBackground" in box


# ---- 0.9.3 B2: syntax colours ----

PALETTE = '{keyword: "#k", string: "#s", comment: "#c", number: "#n", added: "#a", removed: "#r"}'


def hl(src, lang=""):
    return run("highlight(%s, %s, %s)" % (json.dumps(src), json.dumps(lang), PALETTE))


def toks(src, lang):
    return [(t["k"], t["s"]) for t in run("tokens(%s, %s)" % (json.dumps(src), json.dumps(lang)))]


@needs_node
def test_parts_carry_the_language():
    """The model's language mark is taken off the code and kept beside it
    (planted-bug: the mark left in the text, "<rustrx-lang>rust" shown in
    the box)."""
    assert run("parts(%s)" % json.dumps("<rustrx-code><rustrx-lang>rust</rustrx-lang>x &lt; 1</rustrx-code>")) \
        == [{"code": True, "text": "x < 1", "lang": "rust"}]
    # a block without one: as before, no lang field
    assert run("parts('<rustrx-code>x</rustrx-code>')") == [{"code": True, "text": "x"}]


@needs_node
@pytest.mark.parametrize("src, lang, want", [
    ("let x = 1; // n", "rust", [("keyword", "let"), ("", " x = "), ("number", "1"), ("", "; "), ("comment", "// n")]),
    # a lifetime is no string, a char is (planted-bug: "'a" ran to the line's end)
    ("fn f<'a>(c: char) { 'x' }", "rust", [("keyword", "fn"), ("", " f<'a>(c: "), ("keyword", "char"), ("", ") { "),
                                          ("string", "'x'"), ("", " }")]),
    # an escaped quote stays in the string
    ('"a\\"b" c', "js", [("string", '"a\\"b"'), ("", " c")]),
    ("def f(): # x", "python", [("keyword", "def"), ("", " f(): "), ("comment", "# x")]),
    ('"""a\n#b"""', "python", [("string", '"""a\n#b"""')]),
    # "$#" and "a#b" are no comment in a shell (planted-bug: the rest of the line grey)
    ("echo $# a#b # c", "sh", [("keyword", "echo"), ("", " $# a#b "), ("comment", "# c")]),
    ("SELECT a FROM t -- x", "sql", [("keyword", "SELECT"), ("", " a "), ("keyword", "FROM"), ("", " t "), ("comment", "-- x")]),
    # a number inside a word is the word's
    ("x1 = 0x1F", "js", [("", "x1 = "), ("number", "0x1F")]),
    ("<a href='x'><!-- c --></a>", "xml", [("keyword", "<a"), ("", " href="), ("string", "'x'"), ("", ">"),
                                          ("comment", "<!-- c -->"), ("keyword", "</a"), ("", ">")]),
    ("@@ -1 +1 @@\n-a\n+b\n c", "diff", [("keyword", "@@ -1 +1 @@\n"), ("removed", "-a\n"), ("added", "+b\n"), ("", " c")]),
])
def test_tokens(src, lang, want):
    assert toks(src, lang) == want


@needs_node
def test_styled_keeps_the_layout_and_escapes():
    """StyledText folds spaces and new lines, so they come as &nbsp; and
    <br> where PlainText would draw them (planted-bug: indents lost, every
    line one); the code's own "<", "&" and quotes escaped, never markup
    (planted-bug: "</font><b>" in a string closed the colour)."""
    out = hl("fn x() {\n    a  b\n\tc\n}", "rust")
    assert out == ('<font color="#k">fn</font> x() {<br>&nbsp;&nbsp;&nbsp;&nbsp;a &nbsp;b<br>'
                   '&nbsp;&nbsp;&nbsp;&nbsp;c<br>}')
    out = hl('let s = "</font><b>&amp;";', "rust")
    assert "<b>" not in out and "&lt;/font&gt;&lt;b&gt;&amp;amp;" in out
    assert re.sub(r'<font color="#[a-z]">|</font>|<br>', "", out).count("<") == 0


@needs_node
def test_no_colours_without_a_language_or_when_long():
    """Prose in a block, an unknown language and code past maxHighlight
    stay plain (planted-bug: every block guessed as something)."""
    assert hl("hello there, this is text", "") == ""
    assert hl("x", "brainfuck") == ""
    assert hl("let a = 1;\n" * 2000, "rust") == ""
    # a guess only where the code says so
    assert run("[guess('#!/bin/bash\\necho'), guess('#include <a.h>\\nint x;'), guess('[1, 2]'), guess('[not json')]") \
        == ["sh", "cpp", "json", ""]


@needs_node
def test_cache_is_bounded():
    """Scrolling back finds a block coloured already, and the cache keeps
    at most cacheMax blocks (planted-bug: unbounded, every code block of a
    long chat held)."""
    out = run("(function(){ for (var i = 0; i < 100; i++) highlight('let a = ' + i + ';', 'rust', %s);"
              " return [cacheKeys.length, Object.keys(cache).length, cacheMax] })()" % PALETTE)
    assert out[0] == out[1] == out[2] == 48


def test_language_mark_is_the_models_only():
    """Only TimelineModel::codeLanguage's names reach the mark, and every
    name it gives is one code-blocks.js knows (planted-bug: an alias mapped
    to a name without keywords, the block silently plain)."""
    cpp = (ROOT / "src/TimelineModel.cpp").read_text(encoding="utf-8")
    table = cpp[cpp.index("QString TimelineModel::codeLanguage"):]
    table = table[:table.index("};")]
    names = set(re.findall(r'\{ "[^"]+", "([^"]+)" \}', table))
    js = (ROOT / "qml/code-blocks.js").read_text(encoding="utf-8")
    langs = js[js.index("var langs = {"):js.index("\n}\n", js.index("var langs = {"))]
    known = set(re.findall(r"^    (\w+): \{", langs, re.M))
    assert names and names <= known, names - known
