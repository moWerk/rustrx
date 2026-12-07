# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/poll-history.js, the poll history's list (PollHistoryPage), run under
node (skipped without it). Each test names the bug it catches."""

import json
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
needs_node = pytest.mark.skipif(not NODE, reason="node not installed")


def run(expr):
    src = (ROOT / "qml/poll-history.js").read_text(encoding="utf-8").replace(".pragma library", "")
    out = subprocess.run([NODE, "-e", src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr],
                         capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


@needs_node
def test_open_polls_first_each_newest_first_with_one_header():
    """Planted-bugs: sort the ended ones first; set header on every row
    (a section line above each poll); drop the order within a section."""
    polls = [{"event_id": "$e1", "ended": True}, {"event_id": "$o1"}, {"event_id": "$e2", "ended": True},
             {"event_id": "$o2", "ended": False}]
    got = run("shelved(%s)" % json.dumps(polls))
    assert [p["event_id"] for p in got] == ["$o1", "$o2", "$e1", "$e2"]
    assert [p["section"] for p in got] == ["open", "open", "ended", "ended"]
    assert [bool(p.get("header")) for p in got] == [True, False, True, False]


@needs_node
def test_a_row_without_an_event_is_left_out_and_the_input_kept():
    """Planted-bugs: keep a local echo (no event id: a tap has nothing to
    jump to); mark the core's own objects instead of copies."""
    got = run("(function () { var p = [{event_id: ''}, {event_id: '$a'}]; var s = shelved(p);"
              " return [s.length, p[1].section === undefined, total([{count: 2}, {count: 3}, {}])] })()")
    assert got == [1, True, 5]
