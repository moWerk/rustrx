# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/completion.js, the composer's ":" emoji, "#" room and "/" command completers, run
under node (skipped without it), and the generated emoji-names.js against
the picker's emoji-data.js. Each test names the bug it catches."""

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
    src = (ROOT / "qml/completion.js").read_text(encoding="utf-8").replace(".pragma library", "")
    names = (ROOT / "qml/emoji-names.js").read_text(encoding="utf-8").replace(".pragma library", "")
    names = names.replace("var text =", "var namesText =")
    script = src + "\n" + names + "\nprocess.stdout.write(JSON.stringify(%s))" % expr
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


@needs_node
@pytest.mark.parametrize("before, query", [
    (":sm", "sm"),
    ("hi :thumbs", "thumbs"),
    ("line\n:cat", "cat"),
    (":s", None),            # one letter is not enough
    ("12:30", None),         # a time
    ("see https://x", None),  # an address
    ("a:b", None),           # inside a word
    (":smile: ", None),      # done, a space after it
    ("", None),
])
def test_emoji_query(before, query):
    """Planted-bug: drop the "(?:^|\\s)" (12:30 and https:// would offer
    emoji), or the two-letter minimum."""
    assert run("emojiQuery(%s)" % json.dumps(before)) == query


@needs_node
@pytest.mark.parametrize("before, query", [
    ("#", ""),
    ("see #sail", "sail"),
    ("a#b", None),
    ("#a b", None),
    ("# heading", None),
])
def test_room_query(before, query):
    """Planted-bug: allow "#" inside a word (an issue number "a#12")."""
    assert run("roomQuery(%s)" % json.dumps(before)) == query


@needs_node
def test_emoji_names_match_from_the_start_of_a_word():
    """A name starting with the letters comes first, then a word of it,
    then one with them inside; "_" stands for a space. Planted-bug: sort
    by table order only (rolling on the floor would not come first)."""
    got = run('emojiMatches("rolling_on", namesText, [], 5)')
    assert got[0] == {"emoji": "🤣", "name": "rolling on the floor laughing"}
    got = run('emojiMatches("joy", namesText, [], 5)')
    assert got[0]["name"] == "joystick", got  # starts with it
    assert "😂" in [g["emoji"] for g in got], got  # face with tears of joy, a word of it
    got = run('emojiMatches("smil", namesText, [], 5)')
    assert len(got) == 5
    assert all("smil" in g["name"] for g in got)
    assert run('emojiMatches("zzqq", namesText, [], 5)') == []


@needs_node
def test_custom_emoji_come_first_and_only_emoticons():
    """The packs' custom emoji by shortcode come before Unicode's, a
    sticker-only image is not offered, one shortcode only once. Planted-bug:
    skip the emoticon check (a sticker would be typed as :code:)."""
    packs = [{"images": [
        {"shortcode": "smilecat", "mxc": "mxc://a/1", "emoticon": True},
        {"shortcode": "smilesticker", "mxc": "mxc://a/2", "emoticon": False, "sticker": True},
    ]}, {"images": [{"shortcode": "smilecat", "mxc": "mxc://b/1", "emoticon": True}]}]
    got = run('emojiMatches("smil", namesText, %s, 3)' % json.dumps(packs))
    assert got[0] == {"shortcode": "smilecat", "mxc": "mxc://a/1", "name": ":smilecat:"}
    assert all(g.get("shortcode") != "smilesticker" for g in got)
    assert sum(1 for g in got if g.get("shortcode") == "smilecat") == 1
    assert len(got) == 3
    assert run('emojiText(%s)' % json.dumps(got[0])) == ":smilecat:"
    assert run('emojiText({emoji: "😀", name: "grinning face"})') == "😀"


@needs_node
def test_rooms_match_by_name_or_address():
    """A room matches by its name or its address (without the "#"); the
    text written is the address, else the name. Planted-bug: write the
    name for a room with an address (the link would show the name, and
    the plain body would not say which room)."""
    rooms = [{"room_id": "!1", "name": "Sailfish OS", "alias": "#sailfishos:matrix.org"},
             {"room_id": "!2", "name": "Lounge", "alias": ""},
             {"room_id": "!3", "name": "", "alias": "#fish:a.org"}]
    got = run('roomMatches("sail", %s, 5)' % json.dumps(rooms))
    assert got == [{"room_id": "!1", "name": "Sailfish OS", "text": "#sailfishos:matrix.org",
                    "info": "#sailfishos:matrix.org"}]
    got = run('roomMatches("lou", %s, 5)' % json.dumps(rooms))
    assert got == [{"room_id": "!2", "name": "Lounge", "text": "Lounge", "info": ""}]
    got = run('roomMatches("fish", %s, 5)' % json.dumps(rooms))
    assert [g["room_id"] for g in got] == ["!3", "!1"]  # an address starting with it first
    assert len(run('roomMatches("", %s, 2)' % json.dumps(rooms))) == 2


@needs_node
def test_only_picked_names_still_in_the_text_go_along():
    """Planted-bug: send every picked one (a deleted room link would come
    back)."""
    picked = [{"room_id": "!1", "name": "#a:b"}, {"room_id": "!2", "name": "Lounge"}]
    assert run('stillIn("see #a:b", %s)' % json.dumps(picked)) == [picked[0]]


def test_emoji_names_cover_exactly_the_pickers_emoji():
    """emoji-names.js is generated for the picker's emoji: every one has a
    name and no other emoji is offered (the Unicode file may be newer than
    what the phone's font and Twemoji draw). Planted-bug: generate from all
    of emoji-test.txt, skin tones included."""
    data = (ROOT / "qml/emoji-data.js").read_text(encoding="utf-8")
    picker = []
    for group in re.findall(r'emoji: "([^"]*)"\.split', data):
        picker += [e for e in group.split(" ") if e]
    text = (ROOT / "qml/emoji-names.js").read_text(encoding="utf-8")
    body = re.search(r'var text = "(.*)"\n', text).group(1)
    named = [line.split(" ", 1)[0] for line in body.split("\\n")]
    assert named == picker
    assert all(line.count(" ") >= 1 for line in body.split("\\n"))


@needs_node
@pytest.mark.parametrize("text, editor, cursor, before", [
    (":smil", ":", 1, ":smil"),            # "smil" still composed after ":"
    ("hi :party x", "hi : x", 4, "hi :party"),  # composed in the middle
    (":smile", ":smile", 6, ":smile"),     # nothing composed
    (":smile", ":smile", 3, ":sm"),        # the cursor moved back
    ("", "", 0, ""),
])
def test_typed_before_takes_the_composed_word(text, editor, cursor, before):
    """Silica's text has the word the keyboard is still composing, its
    cursor stands before it: ":smil" typed with word prediction was ":"
    alone, and ":" offered nothing (0.8.6, the author's find). Planted-bug:
    text.slice(0, cursor) again."""
    got = run("typedBefore(%s, %s, %d)" % (json.dumps(text), json.dumps(editor), cursor))
    assert got == before
    assert run("emojiQuery(typedBefore(\":smil\", \":\", 1))") == "smil"


def test_the_composer_reads_the_composed_word_everywhere():
    """All three completers (":", "#", "@") read what is typed through
    typedBefore, and a pick commits the composed word first, so it is
    replaced and not left behind. Planted-bug: no commit in
    pickSuggestion."""
    qml = (ROOT / "qml/components/Composer.qml").read_text(encoding="utf-8")
    assert "Completion.typedBefore(input.text, input._editor.text, input.cursorPosition)" in qml
    assert "input.text.slice(0, input.cursorPosition)" not in qml
    pick = qml[qml.index("function pickSuggestion(s) {"):]
    assert pick.index("Qt.inputMethod.commit()") < pick.index("replaceTyped(")


@needs_node
@pytest.mark.parametrize("before, query", [
    ("/", ""),
    ("/ki", "ki"),
    ("/KI", "ki"),
    ("/kick ", None),        # chosen: the argument is being typed
    ("//", None),            # "//" sends a "/"
    ("hi /me", None),        # only at the start of the message
    ("x\n/me", None),
])
def test_command_query(before, query):
    """Planted-bug: drop the "^" (a "/" in the middle of a sentence would
    list commands), or let a space through."""
    assert run("commandQuery(%s)" % json.dumps(before)) == query


@needs_node
def test_command_matches_by_name_start_in_table_order_and_power():
    """The commands whose name starts with what is typed, in the table's
    order, those the user may use only, at most limit of them.
    Planted-bug: match inside the name ("/ban" offering "unban"), or
    ignore offered()."""
    table = json.dumps([{"name": "ban", "may": "ban"}, {"name": "me"}, {"name": "msg"}, {"name": "unban", "may": "ban"}])
    got = run("commandMatches('ban', %s, null, 5).map(function (c) { return c.name })" % table)
    assert got == ["ban"]
    got = run("commandMatches('m', %s, null, 5).map(function (c) { return c.name })" % table)
    assert got == ["me", "msg"]
    got = run("commandMatches('', %s, function (c) { return !c.may }, 5).map(function (c) { return c.name })" % table)
    assert got == ["me", "msg"]
    assert len(run("commandMatches('', %s, null, 2)" % table)) == 2


@needs_node
@pytest.mark.parametrize("text, cursor, out, at", [
    ("", 0, "Anna ", 5),
    ("hi", 2, "hi Anna ", 8),
    ("hi ", 3, "hi Anna ", 8),
    ("ab", 1, "a Anna b", 7),
])
def test_mention_at_the_cursor(text, cursor, out, at):
    """A tap on a sender's name writes "name " at the cursor, as the @
    list does. Planted-bug: no space before it after a word ("hiAnna"
    makes no mention), or the cursor left before the name."""
    assert run("mentionAt(%s, %d, \"Anna\")" % (json.dumps(text), cursor)) == {"text": out, "cursor": at}


# ---- 0.9.3 B1: mention chips ----

PICKED = '[{user_id: "@a:x", name: "Anna"}, {user_id: "@b:x", name: "Bob"}, {user_id: "@a:x", name: "Anna"}]'


@needs_node
def test_chips_once_per_person_still_in_the_text():
    """One chip per person, in the order picked (planted-bug: Anna picked
    twice showed two chips), none for a name taken out."""
    assert run("chips('hi Anna and Bob', %s)" % PICKED) == [{"user_id": "@a:x", "name": "Anna"}, {"user_id": "@b:x", "name": "Bob"}]
    assert run("chips('hi Bob', %s)" % PICKED) == [{"user_id": "@b:x", "name": "Bob"}]
    assert run("chips('', %s)" % PICKED) == []


@needs_node
@pytest.mark.parametrize("old, new, want", [
    # Backspace at the name's end: the whole name and the space after it
    # (planted-bug: only the one letter went, "Ann" stayed as plain text)
    ("hi Anna how", "hi Ann how", {"text": "hi how", "cursor": 3, "user_id": "@a:x", "name": "Anna"}),
    # Delete at its start
    ("Anna, hi", "nna, hi", {"text": ", hi", "cursor": 0, "user_id": "@a:x", "name": "Anna"}),
    # outside the name: an ordinary delete
    ("hi Anna how", "hi Annahow", None),
    ("hi Anna how", "hi Anna ho", None),
    # a word that only starts with the name is not the mention
    # (planted-bug: "Annabel" lost whole)
    ("Annabel", "Annabe", None),
    # typing (longer) and a replaced word are no deletes
    ("hi Anna", "hi Anna!", None),
    ("hi Anna", "hi Emma", None),
])
def test_backspace_takes_a_mention_whole(old, new, want):
    assert run("deletedInto(%s, %s, %s)" % (json.dumps(old), json.dumps(new), PICKED)) == want


@needs_node
def test_chip_x_takes_every_place_of_the_name():
    """The chip's x: the name out wherever it stands as a mention, with its
    space, the cursor kept in place (planted-bug: the cursor left past the
    text's end)."""
    assert run("removeMention('hi Anna and Anna x', 'Anna', 18)") == {"text": "hi and x", "cursor": 8}
    assert run("removeMention('Annabel Anna', 'Anna', 0)") == {"text": "Annabel ", "cursor": 0}
    assert run("removeMention('no one', 'Anna', 3)") == {"text": "no one", "cursor": 3}


def test_composer_wires_the_chips():
    """The chips come from the text and the picked people, a tap takes the
    mention out, and every change of the text passes the Backspace check
    first (planted-bug: the check after the draft save, a half name saved)."""
    s = (ROOT / "qml/components/Composer.qml").read_text(encoding="utf-8")
    assert "readonly property var mentionChips: Completion.chips(input.text, picked)" in s
    assert "onClicked: composer.unmention(modelData.user_id, modelData.name)" in s
    changed = s[s.index("onTextChanged: {"):]
    assert changed.split("\n")[1].strip() == "composer.mentionEdited()"
    assert "if (!picked.length || input.inputMethodComposing || restoring) return" in s
