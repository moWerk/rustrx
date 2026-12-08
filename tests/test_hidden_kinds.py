# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/hidden-kinds.js under node (skipped without it): which kinds of
change a room's timeline leaves out, from Settings > App's switch and
kinds and the room's own choice (open_room's hide)."""

import json
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
pytestmark = pytest.mark.skipif(not NODE, reason="no node")
ALL = ["joins", "invites", "knocks", "profiles", "room"]


def run(expr):
    src = (ROOT / "qml/hidden-kinds.js").read_text(encoding="utf-8").replace(".pragma library", "")
    out = subprocess.run([NODE, "-e", src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr],
                         capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


# Planted-bugs, each caught: "hide" ignoring the chosen kinds (all hid);
# the switch off still hiding; "show" hiding with the switch on; an empty
# kind list under "hide" hiding nothing (the room asked to hide).
@pytest.mark.parametrize("on,kinds,choice,want", [
    (True, "joins invites knocks profiles room", "", ALL),
    (False, "joins invites knocks profiles room", "", []),
    (True, "room joins", "", ["joins", "room"]),
    (True, "joins", "show", []),
    (False, "joins", "hide", ["joins"]),
    (False, "", "hide", ALL),
    (True, "nonsense joins", "", ["joins"]),
])
def test_for_room(on, kinds, choice, want):
    assert run("forRoom(%s, %s, %s)" % (json.dumps(on), json.dumps(kinds), json.dumps(choice))) == want


def test_toggled_keeps_the_settings_order():
    """Planted-bug: append without reordering (the stored text then
    differs for the same choice)."""
    assert run('toggled("room", "joins")') == "joins room"
    assert run('toggled("joins room", "joins")') == "room"
    assert run('toggled("", "bogus")') == ""


def test_room_choice_map():
    """A room's choice is kept by its id; Default takes it out; a broken
    map reads as none. Planted-bug: store "default" (the map grew with
    every room ever touched)."""
    m = run('withRoomChoice("{}", "!a:x", "hide")')
    assert run('roomChoice(%s, "!a:x")' % json.dumps(m)) == "hide"
    assert run('roomChoice(%s, "!b:x")' % json.dumps(m)) == ""
    assert json.loads(run('withRoomChoice(%s, "!a:x", "default")' % json.dumps(m))) == {}
    assert run('roomChoice("not json", "!a:x")') == ""
