# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/markup.js's helpers and app.accountColour, run under node (skipped
without it). Each test names the bug it catches."""

import json
import re
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
needs_node = pytest.mark.skipif(not NODE, reason="node not installed")


def run(src, expr):
    script = src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def markup(expr):
    src = (ROOT / "qml/markup.js").read_text(encoding="utf-8").replace(".pragma library", "")
    return run(src, expr)


@needs_node
@pytest.mark.parametrize("uri, text", [
    ("geo:51.198100,6.685040;u=25000", "51.198100, 6.685040"),
    ("geo:-33.8688,151.2093", "-33.8688, 151.2093"),
    ("GEO:1,2,30;crs=wgs84", "1, 2"),
    ("geo:51.1,6.6;u=35", "51.1, 6.6"),
    ("geo:abc,1", ""),
    ("geo:1", ""),
    ("geo:1,2x", ""),
    ("https://maps.example/1,2", ""),
    ("", ""),
])
def test_place_text(uri, text):
    """Planted-bug: the uncertainty kept ("6.685040;u=25000"), or anything
    after "geo:" taken (a URI that is no place shows junk, not the body)."""
    assert markup("placeText(%s)" % json.dumps(uri)) == text


def account_colour(key_js):
    app = (ROOT / "qml/harbour-rustrx.qml").read_text(encoding="utf-8")
    fn = re.search(r"\n    function accountColour\(key\) \{.*?\n    \}\n", app, re.S).group(0)
    tunables = (ROOT / "qml/singletons/Tunables.qml").read_text(encoding="utf-8")
    colours = re.search(r"accountColours: (\[[^\]]*\])", tunables).group(1)
    # monochrome off (0.9.3 I3; tests/test_sender_colours.py has it on)
    return run("var Tunables = { accountColours: %s };\nvar monochrome = false, monoShades = [];\n%s" % (colours, fn),
               "accountColour(%s)" % key_js), json.loads(colours)


@needs_node
def test_account_colour_without_an_account():
    """A row without an account (the space filter's rows outside the merged
    view) gets a colour, not undefined ("Unable to assign [undefined] to
    QColor", 0.8.7 C2). Planted-bug: drop the typeof guard."""
    assert account_colour("undefined")[0] == "transparent"
    got, colours = account_colour("1")
    assert got == colours[1]
    got, colours = account_colour("-1")
    assert got == colours[-1]
