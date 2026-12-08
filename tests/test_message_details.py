# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/message-details.js, what a tap on a message shows in place of its
time line, run under node (skipped without it). Each test names the bug it
catches."""

import json
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
needs_node = pytest.mark.skipif(not NODE, reason="node not installed")


def run(expr):
    src = (ROOT / "qml/message-details.js").read_text(encoding="utf-8").replace(".pragma library", "")
    script = src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def mark(row, read_from, **m):
    return run("sendMark(%s, %d, %d)" % (json.dumps(m), row, read_from))


@needs_node
def test_the_four_checks_of_an_own_message():
    """Planted-bugs: show "room" for a local echo the server took (no
    single check ever); show "sent" for the remote item (no double check
    ever); test send_state before is_own (others' rows got checks)."""
    assert mark(0, -1, is_own=True, send_state="sending", local_echo=True) == "sending"
    assert mark(0, -1, is_own=True, send_state="sent", local_echo=True) == "sent"
    assert mark(0, -1, is_own=True, send_state="sent") == "room"
    assert mark(0, -1, is_own=False, send_state="sent") == ""


@needs_node
def test_read_from_its_row_on_only():
    """othersReadFrom is the first row (newest first) from which on own
    messages are read. Planted-bugs: compare with > (the row with the
    receipt stayed grey); with <= (newer messages went green); take -1 as
    a row (everything green in a room nobody read)."""
    assert mark(3, 3, is_own=True, send_state="sent") == "read"
    assert mark(4, 3, is_own=True, send_state="sent") == "read"
    assert mark(2, 3, is_own=True, send_state="sent") == "room"
    assert mark(0, -1, is_own=True, send_state="sent") == "room"


@needs_node
def test_a_failed_send_keeps_its_own_mark():
    """The failure mark and its resend tap stay; no check beside them.
    Planted-bug: treat every state but "sending" as sent."""
    assert mark(5, 0, is_own=True, send_state="failed", local_echo=True) == ""


@needs_node
@pytest.mark.parametrize("shield, encrypted, word", [
    ("red:UnsignedDevice", True, "unverified"),
    ("red:SentInClear", True, "clear"),
    ("grey:AuthenticityNotGuaranteed", True, "unverifiable"),
    (None, True, "encrypted"),
    (None, False, "clear"),
    (None, None, ""),
])
def test_trust_in_words(shield, encrypted, word):
    """Planted-bug: take every red shield as "unverified device" (a clear
    event in an encrypted room said so), or call an unknown room "not
    encrypted"."""
    assert run("trust(%s, %s)" % (json.dumps(shield), json.dumps(encrypted))) == word


@needs_node
@pytest.mark.parametrize("shield, shared_by, word", [
    ("grey:AuthenticityNotGuaranteed", "@bob:example.org", "shared"),
    (None, "@bob:example.org", "shared"),
    ("red:UnsignedDevice", "@bob:example.org", "unverified"),
    ("red:SentInClear", "@bob:example.org", "clear"),
    ("grey:AuthenticityNotGuaranteed", "", "unverifiable"),
    ("grey:AuthenticityNotGuaranteed", None, "unverifiable"),
])
def test_a_key_from_the_shared_history_says_who_shared_it(shield, shared_by, word):
    """A message decrypted with a key from an MSC4268 bundle says who
    shared it in place of "not verifiable" (the author, 12-05); a red
    warning still wins. Planted-bugs: the sharer checked after the grey
    shield (never shown), or before the red one (an unverified device
    hidden behind "shared by")."""
    assert run("trust(%s, true, %s)" % (json.dumps(shield), json.dumps(shared_by))) == word


def test_the_time_line_and_details_name_the_sharer():
    """Planted-bugs: the time line left on "not verifiable" (no shared_by
    passed), the details without it, the row's role missing from the
    model, the core taking the sender's profile for the sharer's."""
    d = (ROOT / "qml/components/MessageDelegate.qml").read_text(encoding="utf-8")
    line = d[d.index('t += " · " + qsTrId("rustrx-la-details-clear")'):d.index('qsTrId("rustrx-la-shield-grey")')]
    assert 'else if (Details.trust(model.shield, null, model.shared_by) === "shared")' in line
    assert 'qsTrId("rustrx-la-shared-by").arg(model.shared_by_name || model.shared_by)' in line
    assert "Details.trust(model.shield, rustrx.roomInfo(roomId).encrypted, model.shared_by)" in d
    assert 'detailsColumn.trust === "shared" ? qsTrId("rustrx-la-details-shared-by")' in d
    roles = (ROOT / "src/TimelineModel.cpp").read_text(encoding="utf-8")
    assert '"shared_by", "shared_by_name"' in roles
    core = (ROOT / "core/src/serialize.rs").read_text(encoding="utf-8")
    assert "shared_by(e.forwarder(), e.forwarder_profile())" in core
    assert "`shared_by`" in (ROOT / "docs/PROTOCOL.md").read_text(encoding="utf-8")


@needs_node
def test_year_shown_from_a_year_back():
    """Jolla Messages' rule. Planted-bug: compare the other way round."""
    day = 24 * 3600 * 1000
    assert run("withYear(0, %d)" % (364 * day)) is False
    assert run("withYear(0, %d)" % (366 * day)) is True


@needs_node
def test_only_pictures_videos_stickers_and_files_split_their_taps():
    """The author's list (12-03); sounds and places keep the whole row as
    their tap. Planted-bug: leave a kind out (its tap opens nothing or
    everything), or take in audio or a text (a text would lose its
    details tap's whole row)."""
    for t in ("image", "video", "sticker", "file", "gallery"):
        assert run('splitsTaps("%s")' % t) is True, t
    for t in ("audio", "location", "text", "notice", "emote", "", "poll"):
        assert run('splitsTaps("%s")' % t) is False, t


@needs_node
def test_a_tap_counts_on_the_content_inside_its_rectangle_only():
    """Planted-bug: <= at the far edges (a tap on the time line right
    below the picture opens it), x and y swapped, or no rectangle counted
    as a hit (a picture still loading opened at any tap)."""
    r = {"x": 10, "y": 20, "w": 100, "h": 50}
    assert run("inside(%s, 10, 20)" % json.dumps(r)) is True
    assert run("inside(%s, 109, 69)" % json.dumps(r)) is True
    assert run("inside(%s, 110, 40)" % json.dumps(r)) is False
    assert run("inside(%s, 50, 70)" % json.dumps(r)) is False
    assert run("inside(%s, 50, 19)" % json.dumps(r)) is False
    assert run("inside(%s, 15, 60)" % json.dumps({"x": 10, "y": 20, "w": 10, "h": 100})) is True
    assert run("inside(%s, 60, 15)" % json.dumps({"x": 10, "y": 20, "w": 10, "h": 100})) is False
    assert run("inside(null, 5, 5)") is False


@needs_node
def test_the_time_line_is_no_wider_than_the_picture():
    """The meme (12-03): its "read by" line was wider than the picture and
    pushed it off the right edge. Planted-bug: the bubble's width for every
    kind, the narrowest part instead of the widest (a caption cut the line
    shorter than the bubble), no cap at innerMax, or 0 before the picture
    is laid out (an empty time line)."""
    assert run('lineMax("image", 600, [300, 0, 0, 0])') == 300
    assert run('lineMax("video", 600, [300, 0, 450, 0])') == 450
    assert run('lineMax("sticker", 600, [120, 0, 0, 200])') == 200
    assert run('lineMax("file", 600, [0, 250, 0, 0])') == 250
    assert run('lineMax("image", 600, [900, 0, 0, 0])') == 600
    assert run('lineMax("image", 600, [0, 0, 0, 0])') == 600
    assert run('lineMax("text", 600, [0, 0, 0, 0])') == 600
    assert run('lineMax("audio", 600, [0, 100, 0, 0])') == 600
