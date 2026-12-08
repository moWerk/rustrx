# SPDX-License-Identifier: GPL-3.0-or-later
"""qml/inbox.js, the inbox's row on the main page (0.9), run under node
(skipped without it): the row exists only while the inbox holds items,
and its line counts each kind.

The items themselves (collected, pruned when read, merged across
accounts) are tested in tests/cpp/roomsort and the core's inbox.rs."""

import json
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
pytestmark = pytest.mark.skipif(not NODE, reason="no node")


def run(expr):
    src = (ROOT / "qml/inbox.js").read_text(encoding="utf-8").replace(".pragma library", "")
    script = src + "\nprocess.stdout.write(JSON.stringify(%s))" % expr
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def items(*kinds):
    return json.dumps([{"kind": k} for k in kinds])


def test_the_row_shows_only_with_items():
    """Planted-bug: let shown() be true for an empty list (an empty row
    under the tabs pushing the rooms down), or rowHeight() ignore it."""
    assert run("shown(%s)" % items()) is False
    assert run("shown(null)") is False
    assert run("shown(undefined)") is False
    assert run("shown(%s)" % items("mention")) is True
    assert run("rowHeight(%s, 90)" % items()) == 0
    assert run("rowHeight(%s, 90)" % items("knock")) == 90


def test_counts_and_line():
    """Planted-bug: count every item as a mention, or name a kind with
    nothing in it ("0 invitations")."""
    c = run("counts(%s)" % items("mention", "invite", "mention", "knock", "other"))
    assert c == {"mention": 2, "invite": 1, "knock": 1}
    texts = '{mention: "2 mentions", invite: "1 invitation", knock: "1 request to join"}'
    assert run("summary(%s, %s, ', ')" % (json.dumps(c), texts)) == "2 mentions, 1 invitation, 1 request to join"
    only = run("counts(%s)" % items("invite"))
    assert run("summary(%s, %s, ', ')" % (json.dumps(only), texts)) == "1 invitation"


def _block(src, start):
    """The QML block whose first lines hold `start` (its `id:` line): it
    opens with the last "{" before that line."""
    i = src.index(start)
    j = src.rindex("{", 0, i)
    i = src.rindex("\n", 0, j) + 1
    depth = 0
    for k in range(j, len(src)):
        depth += {"{": 1, "}": -1}.get(src[k], 0)
        if depth == 0:
            return src[i:k + 1]
    raise AssertionError("unclosed block")


def test_the_row_always_carries_its_bell():
    """Whenever the inbox's row shows, its bell shows: an Image of the
    shipped SVG (no Canvas, which Qt 5.6 left blank when it got its size
    while hidden, the author's find on the jp26), with nothing that could
    hide it, sized from the account button's picture. The SVG is filled in
    the favourite stars' yellow, ships under qml/ (installed whole), and
    the RPM pulls in Qt's SVG image plugin.
    Planted-bug: give the bell a `visible:` binding, draw it on a Canvas,
    or change the SVG's fill."""
    main = (ROOT / "qml/pages/MainPage.qml").read_text(encoding="utf-8")
    row = _block(main, "id: inboxRow")
    bell = _block(row, "id: inboxBell")
    assert "Canvas" not in bell
    image = _block(bell, "id: bellImage")
    assert image.lstrip().startswith("Image {")
    assert 'source: "../components/inbox-bell.svg"' in image
    assert "visible" not in bell, "nothing may hide the bell while the row shows"
    assert "opacity" not in bell, "the bell does not dim (the author, 12-04)"
    assert "readonly property int side: Math.round(Theme.iconSizeSmall * 1.2 * filterButton.scale_ * 1.1)" in image
    assert "sourceSize.width: side" in image and "sourceSize.height: side" in image
    # the row itself shows exactly while the inbox holds items
    assert "height: Inbox.rowHeight(page.inboxItems" in row and "visible: height > 0" in row
    svg = (ROOT / "qml/components/inbox-bell.svg").read_text(encoding="utf-8")
    tunables = (ROOT / "qml/singletons/Tunables.qml").read_text(encoding="utf-8")
    import re
    star = re.search(r'favStarColor:\s*"(#[0-9a-fA-F]{6})"', tunables).group(1).lower()
    fills = set(f.lower() for f in re.findall(r'fill="(#[0-9a-fA-F]{6})"', svg))
    assert fills == {star}
    assert re.search(r"^Requires:\s+qt5-qtsvg-plugin-imageformat-svg\s*$",
                     (ROOT / "rpm/harbour-rustrx.spec").read_text(encoding="utf-8"), re.M)


def test_parts_lists_the_kinds_there_are():
    c = {"mention": 1, "invite": 0, "knock": 2}
    texts = '{mention: "1 mention", invite: "0 invitations", knock: "2 requests to join"}'
    assert run("parts(%s, %s)" % (json.dumps(c), texts)) == ["1 mention", "2 requests to join"]


def test_switched_off_only_mentions_leave():
    """Settings > App > Room / Channel list > "Mentions in the inbox" (on by default):
    off, the mentions leave the inbox; invitations and requests to join
    always stay. The bell stands at the right, under the filter icon.
    Planted-bug: drop the requests too, or ignore the switch."""
    items = json.dumps([{"kind": "mention"}, {"kind": "invite"}, {"kind": "knock"}, {"kind": "mention"}])
    assert [i["kind"] for i in run("shownItems(%s, false)" % items)] == ["invite", "knock"]
    assert len(run("shownItems(%s, true)" % items)) == 4
    assert run("shownItems(null, false)") == []
    main = (ROOT / "qml/pages/MainPage.qml").read_text(encoding="utf-8")
    assert "Inbox.shownItems(rustrx.mergedView ? rustrx.allInbox : rustrx.inbox, app.inboxMentions)" in main
    assert "property bool inboxMentions: true" in (ROOT / "qml/components/Settings.qml").read_text(encoding="utf-8")
    assert 'objectName: "inbox-mentions"' in (ROOT / "qml/pages/settings/AppTab.qml").read_text(encoding="utf-8")
    row = _block(main, "id: inboxRow")
    assert "anchors.right: parent.right" in _block(row, "id: inboxBell")


def test_only_the_approved_design_remains():
    """The author's choices of 12-04, with the variants used to pick them
    gone: the row as high as the smallest item, the menu's rows unmirrored,
    the pane's tint over the ambience's ground at 0.93.
    Planted-bug: leave a variant key in, or the row at the tab row's height."""
    main = (ROOT / "qml/pages/MainPage.qml").read_text(encoding="utf-8")
    for key in ("debugInboxHeight", "debugInboxMirror", "debugPaneBase", "inboxMirror", "inboxStacked"):
        assert key not in main, key
    assert "Inbox.rowHeight(page.inboxItems, Theme.itemSizeExtraSmall)" in main
    assert "Theme.colorScheme === Theme.DarkOnLight" in main and "Theme.highlightBackgroundOpacity" in main
    assert "readonly property real menuPaneOpacity: 0.93" in (ROOT / "qml/singletons/Tunables.qml").read_text(encoding="utf-8")


def test_a_live_share_puts_the_row_up_alone():
    """Our live location share (the author's spec of 12-05): it puts the row
    up even with nothing else in the inbox, first in the list, the running
    share on top of those an earlier run left on; one past its end is left
    out; it adds nothing to the counts' line.
    Planted-bug: let shown() look at the inbox's own items only (no row
    with only a share), put the live item last, or count it as a kind."""
    running = '{account: 0, room_id: "!a:x", until: 2000}'
    left = '[{account: 1, room_id: "!b:x", until: 3000}, {account: 1, room_id: "!c:x", until: 500}]'
    live = run("liveItems(%s, %s, 1000)" % (running, left))
    assert [(i["room_id"], i["leftover"]) for i in live] == [("!a:x", False), ("!b:x", True)]
    assert all(i["kind"] == "live" for i in live)
    only = "withLive([], liveItems(%s, [], 1000))" % running
    assert run("shown(%s)" % only) is True
    assert run("rowHeight(%s, 90)" % only) == 90
    assert run("hasLive(%s)" % only) is True
    assert run("hasLive(%s)" % items("mention")) is False
    assert run("counts(%s)" % only) == {"mention": 0, "invite": 0, "knock": 0}
    both = run("withLive(%s, liveItems(%s, [], 1000))" % (items("mention"), running))
    assert [i["kind"] for i in both] == ["live", "mention"]
    # its end passed: gone, and with it the row
    assert run("shown(withLive([], liveItems(%s, [], 2000)))" % running) is False
    assert run("liveItems(null, null, 0)") == []
    main = (ROOT / "qml/pages/MainPage.qml").read_text(encoding="utf-8")
    assert "Inbox.withLive(Inbox.shownItems(" in main
    # the row's height follows the items with the live ones in them
    assert "height: Inbox.rowHeight(page.inboxItems" in _block(main, "id: inboxRow")


def test_the_marker_stands_under_the_account_picture():
    """The marker's box is as wide as the account button and the bell's
    box (Theme.itemSizeSmall), at the left edge as the account button is,
    the icon centred in it: its centre under the picture's. It blinks
    exactly as the filter icon does while its menu is out, only while the
    page is in front and the app active (the author, 12-05).
    Planted-bug: give the marker a page margin (its centre off the
    picture's), a width of its own, or another blink."""
    main = (ROOT / "qml/pages/MainPage.qml").read_text(encoding="utf-8")
    account = _block(main, "id: accountButton")
    assert "anchors { left: parent.left; top: parent.top; bottom: parent.bottom }" in account
    assert "width: Theme.itemSizeSmall" in account
    assert "anchors { centerIn: parent;" in _block(account, "id: accountAvatar")
    row = _block(main, "id: inboxRow")
    marker = _block(row, "id: liveMarker")
    assert "anchors.left: parent.left" in marker
    assert "leftMargin" not in marker and "anchors.leftMargin" not in marker
    assert "width: Theme.itemSizeSmall" in marker
    assert "width: Theme.itemSizeSmall" in _block(row, "id: inboxBell")
    image = _block(marker, "id: liveMarkerImage")
    assert image.lstrip().startswith("LivePin {")
    assert "anchors.centerIn: parent" in image
    assert "color: Theme.highlightColor" in image
    assert "visible: Inbox.hasLive(page.inboxItems)" in marker
    # the same blink as the filter icon's
    import re
    def blink(block):
        anim = block[block.index("SequentialAnimation on opacity"):]
        anim = anim[:anim.index("onRunningChanged")]
        return re.sub(r"running: [^\n]*", "", anim)
    filt = _block(main, "id: filterBars")
    assert blink(filt) == blink(image)
    assert "page.status === PageStatus.Active && Qt.application.active" in image
    # with a share the counts' line starts after the marker
    assert "left: liveMarker.visible ? liveMarker.right : parent.left" in row


def test_live_entry_opens_its_room():
    """The live entry's icon is the filled pin in the kind column, in the
    highlight colour; a tap opens the share's room in its account.
    Planted-bug: route it as a mention (dismissInbox with no event) or open
    the room in the shown account."""
    main = (ROOT / "qml/pages/MainPage.qml").read_text(encoding="utf-8")
    row = _block(main, "id: inboxItemRow")
    pin = row[row.index("LivePin {"):]
    pin = pin[:pin.index("}") + 1]
    assert 'visible: modelData.kind === "live"' in pin and "color: Theme.highlightColor" in pin
    assert "x: parent.width - Theme.itemSizeSmall + Math.round((Theme.itemSizeSmall - width) / 2)" in pin
    fn = main[main.index("function openInboxItem"):]
    fn = fn[:fn.index("\n    }\n")]
    assert 'if (kind === "live") app.openIn(account, room)' in fn
    assert fn.index('kind === "live"') < fn.index("app.showEvent")


def test_a_mention_is_marked_read():
    """A mention opened or marked read from its long press sends our
    receipt on its own message (never the room's newest) in its account,
    then leaves the inbox; only mentions get the menu (0.9.2, A6).
    Planted-bugs: markRead without the event id (the whole room read),
    the menu on every kind, or opening without marking read."""
    main = (ROOT / "qml/pages/MainPage.qml").read_text(encoding="utf-8")
    fn = main[main.index("function markInboxRead"):]
    fn = fn[:fn.index("\n    }\n")]
    assert "app.markRead(item.room_id, true, item.event_id, account >= 0 ? account : undefined)" in fn
    assert "rustrx.dismissInbox(account, item.event_id)" in fn
    opener = main[main.index("function openInboxItem"):]
    opener = opener[:opener.index("\n    }\n")]
    assert 'if (kind === "mention") markInboxRead(item)' in opener
    row = _block(main, "id: inboxItemRow")
    assert 'menu: modelData.kind === "mention" ? inboxMentionMenu : null' in row
    assert "page.markInboxRead(item)" in row
