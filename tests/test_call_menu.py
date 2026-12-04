# SPDX-License-Identifier: GPL-3.0-or-later
"""The call entries of a room page's pulley (RoomInfoPage.qml, 0.8.9, the
author's names): "Direct call" the last entry, nearest the finger, only in
a direct chat with its person known, placing what the other person speaks
(native or classic, the author's ask 2026-12-04: no button per protocol);
"Group call (Element Call)" above it, in every room that is not a space.

Planted bugs, each caught below: the two entries swapped (Group call
nearest the finger), Direct call without its direct-chat condition (it
would show in group rooms), and a name changed in the QML but not in the
.ts (or the other way round)."""

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def menu_items():
    qml = (ROOT / "qml/pages/RoomInfoPage.qml").read_text(encoding="utf-8")
    start = qml.index("PullDownMenu {")
    body = qml[start:qml.index("RemorsePopup { id: leaveRemorse }", start)]
    return re.split(r"\n            MenuItem \{", body)[1:]


def ts_source(msg_id):
    ts = (ROOT / "translations/harbour-rustrx.ts").read_text(encoding="utf-8")
    m = re.search(r'<message id="%s">\s*<source>([^<]*)</source>' % re.escape(msg_id), ts)
    assert m, msg_id
    return m.group(1)


def test_direct_call_is_nearest_the_finger():
    items = menu_items()
    assert 'qsTrId("rustrx-me-voip-call")' in items[-1], "the last entry is nearest the finger"
    assert 'qsTrId("rustrx-me-call-element")' in items[-2]


def test_direct_call_only_in_a_direct_chat():
    direct, group = menu_items()[-1], menu_items()[-2]
    vis = re.search(r"visible: (.*)", direct).group(1)
    assert "info.is_dm === true" in vis and "!!info.dm_user" in vis and "!page.isSpace" in vis, vis
    vis = re.search(r"visible: (.*)", group).group(1)
    assert "is_dm" not in vis and "!page.isSpace" in vis, vis


def test_names_agree_with_the_ts():
    items = menu_items()
    for item, msg_id, name in ((items[-1], "rustrx-me-voip-call", "Direct call"),
                               (items[-2], "rustrx-me-call-element", "Group call (Element Call)")):
        assert '//% "' + name + '"' in item, name
        assert ts_source(msg_id) == name, msg_id


def test_direct_call_lets_the_core_pick():
    # Planted-bug: the entry places a classic call itself again (Element X
    # shows it as "Unsupported call")
    direct = menu_items()[-1]
    assert "rustrx.directCall(" in direct and "placeCall" not in direct, direct


def test_at_most_four_entries_in_a_group_room():
    # Silica's pulley holds four at most; in a group room Direct call hides
    shown = [i for i in menu_items() if "rustrx-me-voip-call" not in i]
    assert len(shown) <= 4, len(shown)
