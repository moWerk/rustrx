# SPDX-License-Identifier: GPL-3.0-or-later
"""The sounds of rings and messages (0.9.3, D2): qml/tones.js picks the
room's own, else the app's, else the phone's (""), and takes only the
phone's tones. The JS runs under node (skipped without it). Each case names
the bug it catches."""

import json
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
needs_node = pytest.mark.skipif(not NODE, reason="node not installed")
TONE = "/usr/share/sounds/jolla-ringtones/stereo/aloe-ringtone.ogg"
OTHER = "/usr/share/sounds/jolla-ringtones/stereo/lime-tone-1.ogg"


def run(expr):
    src = (ROOT / "qml/tones.js").read_text(encoding="utf-8").replace(".pragma library", "")
    out = subprocess.run([NODE, "-e", src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr],
                         capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


@needs_node
@pytest.mark.parametrize("file, want", [
    (TONE, True),
    # planted-bug: any path taken (a value another app wrote plays anything)
    ("/home/defaultuser/secret.ogg", False),
    ("/usr/share/sounds/../../../home/defaultuser/x.ogg", False),
    # planted-bug: the ending not checked
    ("/usr/share/sounds/jolla-ringtones/stereo.index", False),
    ("", False),
    (None, False),
])
def test_only_the_phones_tones(file, want):
    assert run("usable(%s)" % json.dumps(file)) is want


@needs_node
def test_the_rooms_own_wins_then_the_apps_then_the_phones():
    room = {"@me:x|!a": {"ring": OTHER}}
    m = json.dumps(room)
    # planted-bug: the app's tone over the room's own
    assert run("toneFor(%s, '@me:x', '!a', 'ring', %s)" % (m, json.dumps(TONE))) == OTHER
    # planted-bug: the kinds mixed (the room's ringtone for its messages)
    assert run("toneFor(%s, '@me:x', '!a', 'message', %s)" % (m, json.dumps(TONE))) == TONE
    # another account in the same room has its own setting
    assert run("toneFor(%s, '@other:x', '!a', 'ring', '')" % m) == ""
    assert run("toneFor({}, '@me:x', '!a', 'ring', '')") == ""
    # a room's file that is no tone: the app's
    bad = json.dumps({"@me:x|!a": {"ring": "/tmp/x.ogg"}})
    assert run("toneFor(%s, '@me:x', '!a', 'ring', %s)" % (bad, json.dumps(TONE))) == TONE


@needs_node
def test_setting_and_clearing_a_rooms_tone():
    once = run("withRoomTone({}, '@me:x', '!a', 'ring', %s)" % json.dumps(TONE))
    assert json.loads(once) == {"@me:x|!a": {"ring": TONE}}
    both = run("withRoomTone(%s, '@me:x', '!a', 'message', %s)" % (once, json.dumps(OTHER)))
    assert json.loads(both) == {"@me:x|!a": {"ring": TONE, "message": OTHER}}
    # planted-bug: clearing one kind drops the other too
    back = run("withRoomTone(%s, '@me:x', '!a', 'ring', '')" % both)
    assert json.loads(back) == {"@me:x|!a": {"message": OTHER}}
    # a room with nothing left goes from the map
    empty = run("withRoomTone(%s, '@me:x', '!a', 'message', '')" % back)
    assert json.loads(empty) == {}


@needs_node
@pytest.mark.parametrize("text, want", [
    ('{"a": 1}', {"a": 1}),
    ("[1]", {}),
    ("not json", {}),
    ("", {}),
    ("null", {}),
])
def test_a_broken_setting_reads_as_none(text, want):
    assert run("parse(%s)" % json.dumps(text)) == want


@needs_node
def test_names_without_a_list_entry():
    assert run("fallbackName('/usr/share/sounds/x/my_tone.ogg')") == "my tone"
