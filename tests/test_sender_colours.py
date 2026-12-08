# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/sender-colours.js, the sender cues of group rooms (the author's
spec of 12-03): each person's colour from their Matrix ID and the
ambience, and where a run of one sender's messages starts. Run under node
(skipped without it). Each test names the bug it catches."""

import colorsys
import json
import re
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "qml/sender-colours.js"
NODE = shutil.which("node")
needs_node = pytest.mark.skipif(not NODE, reason="node not installed")


def js(expr):
    # its .import of markup.js as Qt does it: that file's functions as Markup
    markup = (ROOT / "qml/markup.js").read_text(encoding="utf-8").replace(".pragma library", "")
    src = SRC.read_text(encoding="utf-8").replace(".pragma library", "").replace('.import "markup.js" as Markup', "")
    src = "var Markup = (function () {\n" + markup + "\nreturn { escaped: escaped } })()\n" + src
    out = subprocess.run([NODE, "-e", src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr],
                         capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def hls(hexcolour):
    r, g, b = (int(hexcolour[i:i + 2], 16) / 255 for i in (1, 3, 5))
    return colorsys.rgb_to_hls(r, g, b)


def hue_distance(a, b):
    d = abs(a - b) % 1
    return min(d, 1 - d)


def test_es5_only():
    """Planted-bugs: Math.imul, let, const or an arrow function: node runs
    them, Qt 5.6's engine does not, and every group room fails to load;
    a bit operation on the 32-bit hash, which node gets right and Qt 5.6's
    compiled code does not for numbers above 2^31 (most senders in one
    colour on the C2, 12-03): ^, << and >>> only on bytes, never on h."""
    src = re.sub(r"//.*", "", SRC.read_text(encoding="utf-8"))
    for bad in ("Math.imul", "=>", "let ", "const ", "`", ">>>", "h <<", "h ^", "h >>"):
        assert bad not in src, bad


@needs_node
def test_fnv1a_is_the_standard_one():
    """Planted-bug: a wrong offset basis or prime, or a multiply that loses
    bits above 2^53: the colours differ from any other implementation."""
    got = js('[fnv1a(""), fnv1a("a"), fnv1a("foobar"), fnv1a("@anna:example.org")]')
    assert got[:3] == [0x811c9dc5, 0xe40c292c, 0xbf9cf968]
    h = 0x811c9dc5
    for byte in "@anna:example.org".encode():
        h = ((h ^ byte) * 16777619) % 2**32
    assert got[3] == h


@needs_node
def test_fnv1a_hashes_utf8_bytes():
    """Planted-bug: hash UTF-16 code units: a non-ASCII ID gets another
    colour than the same hash over its bytes gives elsewhere."""
    h = 0x811c9dc5
    for byte in "@jörg:example.org".encode():
        h = ((h ^ byte) * 16777619) % 2**32
    assert js('fnv1a("@jörg:example.org")') == h


@needs_node
def test_slots_are_stable_and_all_used():
    """Planted-bug: a slot from the name's length or first letter: most
    people of a room share a few colours."""
    ids = ["@user%d:example.org" % i for i in range(200)]
    slots = js("%s.map(function (u) { return slotOf(u) })" % json.dumps(ids))
    assert all(0 <= s < 10 for s in slots)
    assert len(set(slots)) == 10
    assert slots == js("%s.map(function (u) { return slotOf(u) })" % json.dumps(ids))


@needs_node
def test_palette_hues_are_even_and_half_a_step_off_the_highlight():
    """Planted-bugs: hues from k / N (slot 0 is the highlight's own colour,
    the same as one's own bubbles and mentions); hues not spread evenly."""
    # Sailfish's default blue-ish highlight
    r, g, b = 0x00 / 255, 0xb2 / 255, 0xff / 255
    colours = js("palette(%r, %r, %r, false, 10)" % (r, g, b))
    assert len(colours) == len(set(colours)) == 10
    base = colorsys.rgb_to_hls(r, g, b)[0]
    hues = [hls(c)[0] for c in colours]
    assert min(hue_distance(h, base) for h in hues) == pytest.approx(0.05, abs=0.01)
    ordered = sorted(hues)
    steps = [ordered[i + 1] - ordered[i] for i in range(9)] + [1 - ordered[-1] + ordered[0]]
    for s in steps:
        assert s == pytest.approx(0.1, abs=0.01)


@needs_node
def test_grey_ambience_still_gives_colours():
    """Planted-bug: no saturation floor: a grey highlight makes ten greys."""
    colours = js("palette(0.6, 0.6, 0.6, false, 10)")
    assert len(set(colours)) == 10
    for c in colours:
        assert hls(c)[2] >= 0.45 - 0.01


@needs_node
def test_lightness_suits_the_ambience():
    """Planted-bug: the highlight's lightness taken as it is: a dark
    highlight on a dark ambience gives names hard to read, a pale one on a
    light ambience too."""
    dark = js("palette(0.1, 0.1, 0.4, false, 10)")
    light = js("palette(0.6, 0.8, 1.0, true, 10)")
    assert all(hls(c)[1] >= 0.55 - 0.01 for c in dark)
    assert all(hls(c)[1] <= 0.45 + 0.01 for c in light)


@needs_node
def test_a_pale_highlight_still_gives_distinct_hues():
    """Planted-bug: no upper bound on a dark ambience: Flow's highlight
    (#88b0fe, lightness 0.77) made ten pastels the author could not tell
    apart on the C2 (12-03); a near-black one on a light ambience the same."""
    flow = js("palette(0x88 / 255, 0xb0 / 255, 0xfe / 255, false, 10)")
    assert all(0.55 - 0.01 <= hls(c)[1] <= 0.68 + 0.01 for c in flow)
    dim = js("palette(0.05, 0.05, 0.1, true, 10)")
    assert all(0.28 - 0.01 <= hls(c)[1] <= 0.45 + 0.01 for c in dim)


@needs_node
def test_colour_of_follows_the_slot():
    """Planted-bug: the colour from the list's position of the person (the
    order the room shows them in): one person changes colour between rooms."""
    got = js('[colourOf("@anna:example.org", ["#000001","#000002","#000003"]),'
             ' slotOf("@anna:example.org", 3), colourOf("@anna:example.org", [])]')
    assert got[0] == "#00000%d" % (got[1] + 1)
    assert got[2] == ""


def row(sender="@a:x", ts=0, kind="event", type_="text"):
    return {"kind": kind, "sender": sender, "ts": ts, "type": type_}


def continues(older, newer, gap=None):
    extra = "" if gap is None else ", %d" % gap
    return js("continues(%s, %s%s)" % (json.dumps(older), json.dumps(newer), extra))


@needs_node
def test_same_sender_within_the_gap_continues():
    """Planted-bug: compare the names, not the IDs: two people of one name
    become one run; or compare nothing and every message is its own run."""
    assert continues(row(ts=0), row(ts=60_000)) is True
    assert continues(row(ts=0), row(sender="@b:x", ts=1000)) is False


@needs_node
def test_a_pause_breaks_the_run():
    """Planted-bug: no gap check: yesterday evening's last message and this
    morning's first are one run (no day row between them in a thread)."""
    assert continues(row(ts=0), row(ts=5 * 60_000)) is True
    assert continues(row(ts=0), row(ts=5 * 60_000 + 1)) is False
    assert continues(row(ts=0), row(ts=10_000), 5000) is False


@needs_node
def test_a_local_echo_just_before_keeps_the_run():
    """Planted-bug: a newer row whose time is a little earlier (this
    phone's clock against the server's) breaks the run of one's own."""
    assert continues(row(ts=10_000), row(ts=9_000)) is True


@needs_node
def test_other_rows_break_the_run():
    """Planted-bugs: a day row, the unread line or a membership or state
    line between two messages of one sender leaves the second without its
    name and picture."""
    assert continues(row(kind="date"), row()) is False
    assert continues(row(), row(kind="readmarker")) is False
    assert continues(row(type_="membership"), row()) is False
    assert continues(row(), row(type_="state")) is False
    assert continues(None, row()) is False
    assert continues(row(), None) is False


@needs_node
def test_an_older_page_takes_the_run_over():
    """Planted-bug: the run's first message judged without its older
    neighbour: after an older page of the same sender loads, the former
    first keeps its name and picture in the middle of the run. The
    delegate asks continues(older, self) again on each count change; here
    the same question with the new older row."""
    first = row(ts=100_000)
    assert continues(None, first) is False
    assert continues(row(ts=90_000), first) is True


# Names everywhere in their person's colour (the author's spec of 12-03):
# quotes, read by, typing, mention pills, members, the direct chat's header.

COLOURS = ["#00000%d" % i for i in range(10)]


def colour(user_id):
    return js("colourOf(%s, %s)" % (json.dumps(user_id), json.dumps(COLOURS)))


@needs_node
def test_no_id_no_colour():
    """Planted-bug: colourOf("") gives the slot of the empty string: every
    name without an ID (an old core's typing line, a read by without ids)
    takes one and the same colour as if it were a person."""
    assert js('[colourOf("", %s), colourOf(undefined, %s)]' % (json.dumps(COLOURS), json.dumps(COLOURS))) == ["", ""]


@needs_node
def test_styled_name_is_escaped_and_coloured():
    """Planted-bugs: the name not escaped (a display name "<b>x" adds a
    tag to the line); the colour from the name, not the ID."""
    got = js('styledName("A<b>&", "@anna:example.org", %s)' % json.dumps(COLOURS))
    assert got == '<font color="%s">A&lt;b&gt;&amp;</font>' % colour("@anna:example.org")
    assert js('styledName("A<b>", "", %s)' % json.dumps(COLOURS)) == "A&lt;b&gt;"


@needs_node
def test_styled_names_pair_by_position():
    """Planted-bugs: the ids not taken by position (every reader in the
    first reader's colour); a missing ids list throws and the time line
    goes empty."""
    got = js('styledNames(["Anna", "Ben"], ["@anna:x", "@ben:x"], %s)' % json.dumps(COLOURS))
    assert got == '<font color="%s">Anna</font>, <font color="%s">Ben</font>' % (colour("@anna:x"), colour("@ben:x"))
    assert js('styledNames(["Anna", "Ben"], undefined, %s)' % json.dumps(COLOURS)) == "Anna, Ben"
    assert js('styledNames(["Anna", "Ben"], ["@anna:x"], %s)' % json.dumps(COLOURS)) == \
        '<font color="%s">Anna</font>, Ben' % colour("@anna:x")


@needs_node
def test_linked_user_reads_the_forms_clients_send():
    """Planted-bugs: only the bare form read (Element's percent-encoded
    "@" or a "?via=" leaves the pill uncoloured); a room, alias or event
    link taken as a person (a room link in someone's colour)."""
    got = js('["https://matrix.to/#/@anna:example.org", "https://matrix.to/#/%40anna%3Aexample.org",'
             ' "https://matrix.to/#/@anna:example.org?via=x&amp;via=y", "matrix:u/anna:example.org?action=chat",'
             ' "https://matrix.to/#/#room:example.org", "https://matrix.to/#/!id:example.org/$ev",'
             ' "https://example.org/#/@anna:example.org", "https://matrix.to/#/%E0%A4%A", "matrix:r/room:x"]'
             '.map(linkedUser)')
    assert got[:4] == ["@anna:example.org"] * 4
    assert got[4:] == [""] * 5


@needs_node
def test_mention_pills_take_their_colour_inside_the_link():
    """Planted-bugs: the <font> outside the <a> (StyledText's link colour
    wins and every pill stays the link colour); the href changed (the tap
    opens another address); a web link or room link coloured."""
    html = ('Hi <a href="https://matrix.to/#/@anna:example.org">Anna</a>, see '
            '<a href="https://example.org/a?b=1&amp;c=2">this</a> in '
            '<a href="https://matrix.to/#/#room:example.org">#room</a>')
    got = js('colourMentions(%s, %s)' % (json.dumps(html), json.dumps(COLOURS)))
    assert got == ('Hi <a href="https://matrix.to/#/@anna:example.org"><font color="%s">Anna</font></a>, see '
                   '<a href="https://example.org/a?b=1&amp;c=2">this</a> in '
                   '<a href="https://matrix.to/#/#room:example.org">#room</a>') % colour("@anna:example.org")


@needs_node
def test_mention_pills_each_their_own_and_html_otherwise_untouched():
    """Planted-bugs: a greedy match (two pills become one link, the text
    between them inside it); no colours (before the palette is made) or
    no pill changes the text."""
    html = ('<a href="https://matrix.to/#/@a:x">A</a> and <b>bold</b> '
            '<a href="https://matrix.to/#/@b:x"><i>B</i></a>')
    got = js('colourMentions(%s, %s)' % (json.dumps(html), json.dumps(COLOURS)))
    assert got == ('<a href="https://matrix.to/#/@a:x"><font color="%s">A</font></a> and <b>bold</b> '
                   '<a href="https://matrix.to/#/@b:x"><font color="%s"><i>B</i></font></a>') % (colour("@a:x"), colour("@b:x"))
    assert js('colourMentions(%s, [])' % json.dumps(html)) == html
    plain = 'no <a href="https://example.org">pill</a> here'
    assert js('colourMentions(%s, %s)' % (json.dumps(plain), json.dumps(COLOURS))) == plain


@needs_node
def test_colour_lead_colours_the_thread_line_sender_only():
    """Planted-bugs: the name compared unescaped ("A&B" never matches the
    model's "A&amp;B"); the whole line coloured; a line not starting with
    the name changed."""
    html = "A&amp;B: hello"
    got = js('colourLead(%s, "A&B", "@ab:x", %s)' % (json.dumps(html), json.dumps(COLOURS)))
    assert got == '<font color="%s">A&amp;B</font>: hello' % colour("@ab:x")
    assert js('colourLead("Other: hi", "A&B", "@ab:x", %s)' % json.dumps(COLOURS)) == "Other: hi"
    assert js('colourLead(%s, "A&B", "", %s)' % (json.dumps(html), json.dumps(COLOURS))) == html


# ---- 0.9.3 I3: monochrome ----

@needs_node
@pytest.mark.parametrize("rgb, light", [((0.2, 0.6, 1.0), False), ((0.9, 0.3, 0.1), True), ((0.5, 0.5, 0.5), False)])
def test_monochrome_shades_are_the_highlights(rgb, light):
    """Every shade keeps the highlight's hue and saturation (planted-bug:
    palette() used, the rainbow stayed), the lightness in distinct steps in
    the readable band of the ambience (planted-bug: one shade for all)."""
    out = js("shades(%f, %f, %f, %s)" % (rgb + (json.dumps(light),)))
    assert len(out) == 4 and len(set(out)) == 4
    h0, l0, s0 = colorsys.rgb_to_hls(*rgb)
    band = (0.22, 0.46) if light else (0.55, 0.85)
    for c in out:
        h, l, s = hls(c)
        if s0 > 0.05:
            assert hue_distance(h, h0) < 0.02
        assert band[0] - 0.01 <= l <= band[1] + 0.01


def test_monochrome_reaches_every_colour_source():
    """The switch works at the sources, so no place keeps its own colour
    (planted-bug: a component reading Tunables.securityComplete or the
    star's yellow directly stayed green or yellow)."""
    app = (ROOT / "qml/harbour-rustrx.qml").read_text(encoding="utf-8")
    assert "readonly property var senderColours: monochrome ? monoShades" in app
    assert "var c = monochrome ? monoShades : Tunables.accountColours" in app
    for p in (ROOT / "qml").rglob("*.qml"):
        if p.name == "harbour-rustrx.qml":
            continue
        s = p.read_text(encoding="utf-8")
        for name in ("Tunables.securityComplete", "Tunables.favStarColor", "Tunables.favSparkleColor", "Tunables.accountColours"):
            assert name not in s, (p.name, name)
    main = (ROOT / "qml/pages/MainPage.qml").read_text(encoding="utf-8")
    assert 'property color tint: app.monochrome ? Theme.highlightColor : "transparent"' in main
