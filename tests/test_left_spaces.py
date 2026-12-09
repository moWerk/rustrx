# SPDX-License-Identifier: GPL-3.0-or-later
"""Left spaces in Left rooms (0.9.3, the author): a left space is listed
with the left rooms (else it could never be forgotten in the app),
forgettable and in "Forget all" like them, its line starting "Space" as
"Rooms you share" and the join page's results mark spaces. Each test
names the bug it catches."""

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def left_rooms_fn():
    src = read("core/src/core/rooms.rs")
    start = src.index("pub(crate) async fn left_rooms(&self)")
    return src[start:src.index("\n    }\n", start)]


def test_left_spaces_are_listed():
    """Planted-bugs: the `|| room.is_space()` skip kept; no is_space in
    the row (the page cannot mark them)."""
    fn = left_rooms_fn()
    assert "is_space()" in fn
    assert not re.search(r"\|\|\s*room\.is_space\(\)", fn)
    assert 'row["is_space"] = json!(room.is_space());' in fn


def test_a_left_space_says_so():
    """The line starts with the shared "Space" text, the left date after
    it; "Forget all" takes every listed row (planted-bugs: a new text id
    for "Space"; Forget all filtered to rooms)."""
    page = read("qml/pages/LeftRoomsPage.qml")
    assert 'modelData.is_space ? qsTrId("rustrx-la-kind-space") : ""' in page
    assert "page.leftText(modelData)]" in page
    assert "page.rooms.map(function (r) { return r.room_id })" in page
    assert "is_space" not in page[page.index("PullDownMenu {"):page.index("delegate: ListItem {")]
