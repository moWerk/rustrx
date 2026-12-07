import pytest
# SPDX-License-Identifier: GPL-3.0-or-later
"""An unread count that is only a floor shows as "20+" (0.8.9): the core
says so per room (`unread_floor`, serialize.rs from core/unread.rs), the
room model carries the role, and the row's badge and the cover add the
plus to the number they show: the unread count with `unread_floor`, the
notifications with `notifications_floor` (ours, higher than the
server's, also short of the receipt; a room set to all messages shows
those). The totals' floor is tested in
tests/cpp/roomsort (unreadFloor).

Planted bugs, each caught below: the role missing from RoomModel's list
(model.unread_floor undefined, never a plus), the plus on the
notifications branch taking `unread_floor` (an exact server count
would get one), the cover's total without the plus, the field not
documented in PROTOCOL.md."""

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def code(rel):
    out = []
    for line in read(rel).splitlines():
        cut = re.search(r"(?<!:)//", line)
        out.append(line[:cut.start()] if cut else line)
    return "\n".join(out)


def test_core_sends_the_flag():
    s = read("core/src/serialize.rs")
    assert '"unread_floor": unread.unread_floor(),' in s
    assert '"notifications_floor": unread.floor && ours.notifications > counts.notification_count,' in s
    assert "`notifications_floor`" in read("docs/PROTOCOL.md")
    assert "`unread_floor`" in read("docs/PROTOCOL.md")


def test_the_model_has_the_role():
    m = re.search(r"const char \*names\[\] = \{(.*?)\};", read("src/RoomModel.cpp"), re.S)
    assert '"unread_floor"' in m.group(1) and '"notifications_floor"' in m.group(1)


def test_the_badge_adds_the_plus_to_the_unread_count_only():
    d = code("qml/components/RoomDelegate.qml")
    m = re.search(r"id: countLabel.*?\n\s*text: (.*?)\n\s*font\.pixelSize", d, re.S)
    text = " ".join(m.group(1).split())
    assert text == ('model.notifications > 0 ? model.notifications + (model.notifications_floor === true ? "+" : "") '
                    ': model.unread > 0 ? model.unread + (model.unread_floor === true ? "+" : "") : ""'), text


def test_the_cover_adds_the_plus():
    c = code("qml/cover/CoverPage.qml")
    m = re.search(r"readonly property string chatPlus: (.*?\"\+\" : \"\")", c, re.S)
    assert " ".join(m.group(1).split()) == ('(chat.notifications > 0 ? chat.notifications_floor === true '
                                           ': chat.unread > 0 && chat.unread_floor === true) ? "+" : ""'), m.group(1)
    # the cover's own count (Sharks' wish, 0.9.2: low priority rooms by
    # their mentions only), with its own floor
    assert re.search(r'rustrx\.coverUnread\)\s*\+ \(rustrx\.coverFloor \? "\+" : ""\)', c)
    assert re.search(r"cover\.chatUnread\)\s*\+ cover\.chatPlus", c)
    assert "Q_PROPERTY(bool unreadFloor READ unreadFloor NOTIFY unreadChanged)" in read("src/Rustrx.h")
    assert "Q_PROPERTY(bool coverFloor READ coverFloor NOTIFY unreadChanged)" in read("src/Rustrx.h")
