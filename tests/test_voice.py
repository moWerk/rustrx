# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/voice.js, the voice messages' speed steps, run under node (skipped
without it). Each test names the bug it catches."""

import json
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
needs_node = pytest.mark.skipif(not NODE, reason="node not installed")


def run(expr):
    src = (ROOT / "qml/voice.js").read_text(encoding="utf-8").replace(".pragma library", "")
    out = subprocess.run([NODE, "-e", src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr],
                         capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


@needs_node
def test_the_toggle_goes_through_every_step_and_round():
    """Planted-bug: the old step of 0.5 (1.25 never comes), or 2 going on
    to 2.5 instead of back to 1."""
    seen, r = [], 1
    for _ in range(5):
        r = run("nextRate(%s)" % json.dumps(r))
        seen.append(r)
    assert seen == [1.25, 1.5, 2, 1, 1.25]


@needs_node
def test_a_stored_speed_off_the_steps_is_the_nearest():
    """Planted-bug: take dconf's value as it is (0 or a string plays at a
    speed the toggle never shows)."""
    assert run("nearestRate(1.3)") == 1.25
    assert run("nearestRate(1.9)") == 2
    assert run("nearestRate(0)") == 1
    assert run("nearestRate('x')") == 1
    assert run("nearestRate('1.5')") == 1.5
