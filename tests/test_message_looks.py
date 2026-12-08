# SPDX-License-Identifier: GPL-3.0-or-later
"""0.9.1's message helpers under node (skipped without it):
qml/emoticons.js (emoticons to emoji while typing), qml/row-runs.js (the
"N hours later" line, runs of removed messages) and read-markers.js
readTimes (each reader's time in a message's details)."""

import json
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
pytestmark = pytest.mark.skipif(not NODE, reason="no node")


def run(path, expr):
    src = (ROOT / path).read_text(encoding="utf-8").replace(".pragma library", "")
    out = subprocess.run([NODE, "-e", src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr],
                         capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def replaced(text, cursor=None):
    if cursor is None:
        cursor = len(text)
    return run("qml/emoticons.js", "replaced(%s, %d)" % (json.dumps(text), cursor))


# Planted-bugs, each caught: replace without a word start (":/" in
# "http://", ":D" in "ID:D"); ignore the code check (inside `x :) ` and a
# ``` block); replace before the space is typed (":)" alone, while ":)-"
# could still follow); put the cursor at the old place (it then stood
# inside the emoji's surrogate pair).
@pytest.mark.parametrize("text,want", [
    (":) ", {"text": "🙂 ", "cursor": 3}),
    ("hi :D ", {"text": "hi 😄 ", "cursor": 6}),
    ("love <3\n", {"text": "love ❤️\n", "cursor": 8}),
    ("ok :'( ", {"text": "ok 😢 ", "cursor": 6}),
    (":)", None),
    ("see http:// ", None),
    ("ID:D ", None),
    ("a:) ", None),
    ("`x :) ", None),
    ("```\ncode :) ", None),
    ("```\ncode\n``` :) ", {"text": "```\ncode\n``` 🙂 ", "cursor": 16}),
    ("hello ", None),
])
def test_emoticons(text, want):
    assert replaced(text) == want


def test_emoticon_in_the_middle_keeps_the_rest():
    """The cursor may stand inside the text: what follows stays. (Cursor
    positions count UTF-16 units, as QML does: an emoji is two.)"""
    t = "a :) b"
    assert replaced(t, 5) == {"text": "a 🙂 b", "cursor": 5}


def rows(spec):
    """'e:0' an event at ts hours, 'd' a date divider, 'r' the read line,
    'x' a removed message; newest first as the model has them."""
    out = []
    for s in spec:
        if s == "d":
            out.append({"kind": "date", "ts": 0})
        elif s == "r":
            out.append({"kind": "readmarker"})
        elif s == "x":
            out.append({"kind": "event", "type": "redacted", "ts": 0})
        elif s == "xo":
            out.append({"kind": "event", "type": "redacted", "ts": 0, "open": True})
        else:
            out.append({"kind": "event", "type": "text", "ts": float(s) * 3600000})
    return out


def gap(spec, row=0):
    r = rows(spec)
    return run("qml/row-runs.js",
               "(function(){var r=%s; return gapHours(r[%d], function(i){return r[%d+i]||null})})()" % (json.dumps(r), row, row))


# Planted-bugs: ">=" for ">" (exactly an hour shows "1 hour later"); look
# past a day's divider (a gap over midnight showed both); stop at the
# unread line (no gap where it sits between them); round instead of floor.
@pytest.mark.parametrize("spec,want", [
    (["3", "1"], 2),
    (["2", "1"], 0),
    (["2.01", "1"], 1),
    (["4.9", "1"], 3),
    (["9", "d", "1"], 0),
    (["9", "r", "1"], 8),
    (["9"], 0),
])
def test_gap_hours(spec, want):
    assert gap(spec) == want


def run_of(spec, row):
    r = rows(spec)
    return run("qml/row-runs.js",
               "(function(){var r=%s; return removedRun(%d, function(i){return i>=0&&i<r.length?r[i]:null})})()" % (json.dumps(r), row))


# Planted-bugs: shown on the oldest instead of the newest; a date divider
# not ending a run; count one short; look for "open" on the row itself only
# (a run opened on its newest row collapsed again on the older ones).
@pytest.mark.parametrize("spec,row,want", [
    (["1", "x", "x", "x", "1"], 1, {"count": 3, "shown": True}),
    (["1", "x", "x", "x", "1"], 2, {"count": 3, "shown": False}),
    (["1", "x", "x", "x", "1"], 3, {"count": 3, "shown": False}),
    (["x", "d", "x"], 0, {"count": 1, "shown": True}),
    (["x", "d", "x"], 2, {"count": 1, "shown": True}),
    (["1", "x"], 1, {"count": 1, "shown": True}),
    (["1"], 0, {"count": 0, "shown": True}),
    # a run the reader opened: each one alone, also one removed next to it later
    (["1", "xo", "x", "x", "1"], 1, {"count": 1, "shown": True}),
    (["1", "x", "x", "xo", "1"], 2, {"count": 1, "shown": True}),
    (["1", "xo", "x", "x", "1"], 3, {"count": 1, "shown": True}),
])
def test_removed_runs(spec, row, want):
    assert run_of(spec, row) == want


def test_read_times_follow_the_names():
    """Planted-bug: take the times in read_markers' order (newest first),
    not the names' (read_by_ids)."""
    got = run("qml/read-markers.js",
              'readTimes(["@b:x", "@a:x", "@c:x"], [{user_id: "@a:x", ts: 5}, {user_id: "@b:x", ts: 9}, {user_id: "@s:x", ts: 7}])')
    assert got == [9, 5, 0]
    assert run("qml/read-markers.js", "readTimes(null, null)") == []


def day_at(rows_, top):
    return run("qml/row-runs.js",
               "(function(){var r=%s; return dayAt(%d, function(i){return i>=0&&i<r.length?r[i]:null})})()" % (json.dumps(rows_), top))


def test_date_badge_day():
    """The badge's day: the topmost row's time, past the unread line and
    the timeline's start to the next newer row; nothing above the list.
    Planted-bugs: walk to older rows (a higher index: the day before);
    take ts 0 as a time."""
    r = [{"kind": "event", "ts": 300}, {"kind": "readmarker"}, {"kind": "date", "ts": 100}, {"kind": "start"}]
    assert day_at(r, 2) == 100
    assert day_at(r, 1) == 300
    assert day_at(r, 3) == 100
    assert day_at(r, -1) == 0
    assert day_at([{"kind": "start"}], 0) == 0
