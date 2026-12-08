# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/media-previews.js and its wiring: the media autoload setting and
the invitations' pictures kept in step with the account data (MSC4278,
0.9.3 A3). Run under node (skipped without it). Each test names the bug
it catches."""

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
    src = (ROOT / "qml/media-previews.js").read_text(encoding="utf-8").replace(".pragma library", "")
    script = src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def code(rel):
    text = (ROOT / rel).read_text(encoding="utf-8")
    return re.sub(r"(?m)^\s*//.*$", "", text)


@needs_node
@pytest.mark.parametrize("dm, rule, private", [
    (True, "public", True),
    (False, "invite", True),
    # the MSC's private rooms beyond invite-only (planted-bug: the old
    # invite-only rule, knock rooms loaded nothing under "private")
    (False, "knock", True),
    (False, "restricted", True),
    (False, "knock_restricted", True),
    (False, "public", False),
    # no join rule known: public (the MSC's rule)
    (False, "", False),
    (False, "custom", False),
])
def test_private_rooms_as_msc4278(dm, rule, private):
    assert run("privateRoom(%s, %s)" % (json.dumps(dm), json.dumps(rule))) is private


@needs_node
def test_values_both_ways():
    # planted-bug: "off" mapped to "always", or the default "" overwriting
    # the app's own value
    assert run("[autoloadOf('on'), autoloadOf('private'), autoloadOf('off'), autoloadOf(null), autoloadOf('')]") \
        == ["always", "private", "never", "", ""]
    # an unknown value counts as off
    assert run("autoloadOf('sometimes')") == "never"
    assert run("[previewsOf('always'), previewsOf('private'), previewsOf('never')]") == ["on", "private", "off"]
    assert run("[avatarsOf('on'), avatarsOf('off'), avatarsOf('odd'), avatarsOf(null)]") == [True, False, False, None]


def test_the_core_and_the_ui_share_the_private_rule():
    """auto_save.rs held() and media-previews.js name the same join rules
    (planted-bug: one side widened, saving and showing disagree)."""
    rs = (ROOT / "core/src/core/auto_save.rs").read_text(encoding="utf-8")
    held = rs[rs.index("fn held("):]
    held = held[:held.index("\n}\n")]
    core_rules = set(re.findall(r'"(\w+)"', held.split('"private" =>')[1].split("\n")[0]))
    js = (ROOT / "qml/media-previews.js").read_text(encoding="utf-8")
    ui_rules = set(re.findall(r'"(\w+)"', re.search(r"var privateRules = \[(.*?)\]", js).group(1)))
    assert core_rules == ui_rules


def test_only_a_choice_writes_the_account_data():
    """A value taken from the account data is not written back (planted-bug:
    the change handler wrote, two devices bounced the value for ever), and
    a choice in Settings writes it."""
    s = code("qml/harbour-rustrx.qml")
    handler = s[s.index("onMediaPreviewConfig:"):]
    handler = handler[:handler.index("\n        }\n")]
    assert "set_media_preview_config" not in handler and "writePreviewConfig" not in handler
    assert "cfg.mediaAutoload = autoload" in handler
    assert "onChosen: app.setMediaAutoload(value)" in code("qml/pages/settings/AppTab.qml")
    assert "onClicked: app.setInviteAvatars(!app.inviteAvatars)" in code("qml/pages/settings/PrivacyTab.qml")
    assert "MediaPreviews.privateRoom(info.is_dm, info.join_rule)" in s


def test_invitation_pictures_are_not_fetched_while_off():
    """The core leaves an invitation's picture out of its downloads while
    invite_avatars is off (planted-bug: only the QML hid it, the phone
    still fetched it from the inviter's server), and the list and the join
    page do not ask for it either."""
    rs = (ROOT / "core/src/core/sync.rs").read_text(encoding="utf-8")
    task = rs[rs.index("async fn avatars_task("):]
    task = task[:task.index("let file = avatar_file(&avatar_dir, &room);")]
    assert "room.state() == RoomState::Invited && !invite_avatars" in task
    assert "!app.inviteAvatars" in code("qml/components/RoomDelegate.qml")
    assert '!(page.state_ === "invited" && !app.inviteAvatars)' in code("qml/pages/JoinPage.qml")
