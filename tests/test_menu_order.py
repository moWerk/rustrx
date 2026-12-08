# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/menu-order.js, the order of a message's long-press entries (Settings
> App > Chat view > Longpress option order), run under node (skipped
without it): a stored order made whole, and one message's entries split
into the menu and its More… page.

Planted-bug: let split() count an entry the message has not (rows 0)
against the menu's room (a message without Edit would push Copy text
behind More… in a tight chat)."""

import json
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
pytestmark = pytest.mark.skipif(not NODE, reason="no node")


def run(expr):
    src = (ROOT / "qml/menu-order.js").read_text(encoding="utf-8").replace(".pragma library", "")
    script = src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


DEFAULTS = ["reply", "thread", "edit", "history", "endpoll", "copy", "save", "selectmany", "more",
            "quote", "select", "link", "forward", "emoji", "makeemoji", "copypicture", "uncaption", "source", "pin", "report", "remove"]


def test_default_is_todays_menu():
    assert run("parse('')") == DEFAULTS
    assert run("stored(parse(''))") == ""


def test_parse_drops_unknown_and_repeated_and_restores_missing():
    got = run("parse('remove,more,reply,bogus,reply,select')")
    assert got.count("more") == 1 and sorted(got) == sorted(DEFAULTS)
    # Quote, newer than this order, after "more" as by default
    assert got[:4] == ["remove", "more", "quote", "reply"]
    # an entry newer than the stored order comes in after the one before it by default
    assert got.index("thread") == got.index("reply") + 1
    assert got.index("link") == got.index("select") + 1
    assert run("stored(parse('more,reply'))") != ""


ROWS = "function (k) { return r[k] || 0 }"


def split(rows, room, order="parse('')"):
    return run("(function () { var r = %s; return split(%s, %s, %d) })()" % (json.dumps(rows), order, ROWS, room))


def test_split_by_the_line_and_skips_what_the_message_has_not():
    # someone else's text, not edited: no Edit, no Edit history, no Save, not a poll, no picture; nothing takes their place
    rows = {k: 1 for k in DEFAULTS if k not in ("edit", "history", "endpoll", "save", "remove", "makeemoji", "copypicture", "uncaption")}
    got = split(rows, 3)
    assert got["direct"] == ["reply", "thread", "copy"]
    assert got["more"] == ["selectmany", "quote", "select", "link", "forward", "emoji", "source", "pin", "report"]


def test_room_overflow_goes_first_on_the_more_page_in_order():
    # one's own edited text: everything but End poll
    rows = {k: 1 for k in DEFAULTS if k != "endpoll"}
    got = split(rows, 2)
    assert got["direct"] == ["reply", "thread"]
    assert got["more"][:4] == ["edit", "history", "copy", "save"]
    assert got["more"][4:7] == ["selectmany", "quote", "select"]


def test_edit_history_is_in_the_menu_after_edit():
    # someone else's edited text: Edit history where Edit would be
    rows = {k: 1 for k in DEFAULTS if k not in ("edit", "endpoll", "save", "remove")}
    got = split(rows, 4)
    assert got["direct"] == ["reply", "thread", "history", "copy"]
    # a stored order from before Edit history gets it after Edit, above the line
    old = run("parse('reply,thread,edit,endpoll,copy,save,more,select')")
    assert old.index("history") == old.index("edit") + 1 and old.index("history") < old.index("more")


def test_own_open_poll_has_end_poll_where_edit_would_be():
    # a poll is never editable here: End poll stands in the menu in Edit's place
    rows = {k: 1 for k in DEFAULTS if k not in ("edit", "history", "save", "copy")}
    got = split(rows, 3)
    assert got["direct"] == ["reply", "thread", "endpoll"]
    # a stored order from before End poll gets it after Edit (and Edit history)
    assert run("parse('reply,thread,edit,copy,more,save')")[:5] == ["reply", "thread", "edit", "history", "endpoll"]


def test_emoji_take_one_line_each():
    rows = {"reply": 1, "emoji": 3, "copy": 1}
    got = split(rows, 3, "parse('emoji,reply,copy,more')")
    # three emoji fill the room; later entries do not jump ahead of them
    assert got["direct"] == ["emoji"] and got["more"][:2] == ["reply", "copy"]
    assert run("lines(['reply','emoji'], [{shortcode:'a'},{shortcode:'b'}])") == [
        {"key": "reply", "emote": None}, {"key": "emoji", "emote": {"shortcode": "a"}},
        {"key": "emoji", "emote": {"shortcode": "b"}}]


def test_everything_below_the_line():
    rows = {k: 1 for k in DEFAULTS}
    got = split(rows, 9, json.dumps(["more"] + [k for k in DEFAULTS if k != "more"]))
    assert got["direct"] == [] and len(got["more"]) == len(DEFAULTS) - 1


def test_every_key_has_a_name_and_rows():
    """Each key is named in MessageActions.text() and counted in the
    delegate's moreInfo().rows; one without rows is never shown, one
    without a name shows the key. Planted-bug: drop "pin" from rows."""
    import re
    keys = set(run("defaults"))
    acts = (ROOT / "qml/components/MessageActions.qml").read_text(encoding="utf-8")
    named = set(re.findall(r'case "(\w+)":', acts[acts.index("function text("):acts.index("function open(")]))
    deleg = (ROOT / "qml/components/MessageDelegate.qml").read_text(encoding="utf-8")
    body = deleg[deleg.index("            rows: {") + len("            rows: {"):]
    body = body[:body.index("\n            }\n")]
    rows = set(re.findall(r"^\s+(\w+): ", body, re.M))
    assert keys == named, keys ^ named
    assert keys - {"more"} == rows, (keys - {"more"}) ^ rows


def test_select_several_is_in_the_menu_before_the_line():
    """"Select" (several messages, SelectPage) is the last entry above the
    line by default, and a stored order from before it gets it after Save.
    Planted-bug: put "selectmany" after "more" in the defaults."""
    rows = {k: 1 for k in DEFAULTS if k not in ("edit", "history", "endpoll", "save", "remove")}
    got = split(rows, 4)
    assert got["direct"] == ["reply", "thread", "copy", "selectmany"]
    old = run("parse('reply,thread,edit,endpoll,copy,save,more,select')")
    assert old.index("selectmany") == old.index("save") + 1 and old.index("selectmany") < old.index("more")
