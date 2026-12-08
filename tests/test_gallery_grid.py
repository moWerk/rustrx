# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/gallery-grid.js, a gallery message's grid (MSC4274), run under node
(skipped without it). Each test names the bug it catches."""

import json
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
needs_node = pytest.mark.skipif(not NODE, reason="node not installed")


def run(expr):
    src = (ROOT / "qml/gallery-grid.js").read_text(encoding="utf-8").replace(".pragma library", "")
    script = src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


@needs_node
def test_two_or_four_go_two_across_the_rest_three():
    """Planted-bug: three across for four (a row of one under three)."""
    assert [run("columns(%d)" % n) for n in range(1, 8)] == [1, 2, 3, 2, 3, 3, 3]


@needs_node
def test_a_tap_finds_its_cell_and_none_between_or_past_the_last():
    """Five cells of 100 with a gap of 4, three across. Planted-bugs: the
    step without the gap (the second row's taps land a cell off), a tap
    in the gap counted as a cell, a tap right of the last column wrapping
    into the next row, one past the last item."""
    at = lambda x, y: run("cellAt(%d, %d, 5, 3, 100, 4)" % (x, y))
    assert at(10, 10) == 0
    assert at(110, 10) == 1
    assert at(215, 99) == 2
    assert at(10, 110) == 3
    assert at(110, 203) == 4
    assert at(102, 10) == -1   # the gap
    assert at(10, 101) == -1
    assert at(215, 110) == -1  # where a sixth would be
    assert at(320, 10) == -1   # right of the last column
    assert at(-1, 10) == -1


@needs_node
def test_the_key_is_the_bridges():
    """TimelineModel::galleryKey keeps an item's paths under this key.
    Planted-bug: another separator (no item's picture ever shows)."""
    assert run('key("$ev", 3)') == "$ev|3"
    cpp = (ROOT / "src/TimelineModel.cpp").read_text(encoding="utf-8")
    assert "return eventId + QLatin1Char('|') + QString::number(index);" in cpp


def test_open_gallery_item_reaches_the_grid_through_tap_target():
    """The grid's Loader (galleryBox) sits inside the bubble's component,
    out of the delegate's own functions' scope: openGalleryItem must reach
    the grid through tapTarget (the C2, 12-08: "galleryBox is not defined",
    a tap on a gallery opened nothing). Planted-bug: galleryBox.item there."""
    s = (ROOT / "qml/components/MessageDelegate.qml").read_text(encoding="utf-8")
    fn = s[s.index("function openGalleryItem()"):]
    fn = fn[:fn.index("\n    }\n")]
    assert "galleryBox" not in fn.replace("(galleryBox is out of this scope)", "")
    assert "msg.tapTarget" in fn
