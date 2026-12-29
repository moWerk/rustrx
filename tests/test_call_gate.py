# SPDX-License-Identifier: GPL-3.0-or-later
"""Element Call's way in and its chat (0.8.9): qml/call-gate.js decides
where a start goes, qml/call-bridge.js hooks Element Call's minimise
button. The JS runs under node (skipped without it). Each case names the
bug it catches."""

import json
import re
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
NODE = shutil.which("node")
needs_node = pytest.mark.skipif(not NODE, reason="node not installed")


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def step(info, next153, open_room, room, restricted=None):
    src = read("qml/call-gate.js").replace(".pragma library", "")
    script = src + "\nprocess.stdout.write(JSON.stringify(elementCallStep(%s, %s, %s, %s, %s)))" % (
        json.dumps(info), json.dumps(next153), json.dumps(open_room), json.dumps(room),
        "undefined" if restricted is None else json.dumps(restricted))
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


@needs_node
@pytest.mark.parametrize("info, next153, open_room, room, want", [
    # encrypted on Gecko 115: the add-on's page, never Element Call's error
    # (planted-bug: drop the encryption check)
    ({"encrypted": True}, False, "", "!a", "addon"),
    # encrypted with the add-on: the call
    # (planted-bug: gate on encryption alone)
    ({"encrypted": True}, True, "", "!a", "start"),
    # unencrypted rooms keep the system WebView as before
    # (planted-bug: gate every room without the add-on)
    ({"encrypted": False}, False, "", "!a", "start"),
    ({}, False, "", "!a", "start"),
    (None, False, "", "!a", "start"),
    # this room's call is open under the chat: back to it, never a second
    # call_start, which ends the running call first (planted-bug: no
    # return step, the join row restarts the call)
    ({"encrypted": True}, True, "!a", "!a", "return"),
    ({"encrypted": False}, False, "!a", "!a", "return"),
    # another room's call open: this room's start goes its own way
    # (planted-bug: return whenever any call page is open)
    ({"encrypted": False}, False, "!b", "!a", "start"),
    ({"encrypted": True}, False, "!b", "!a", "addon"),
    # no room id: never matches an empty open room
    ({"encrypted": False}, False, "", "", "start"),
])
def test_where_an_element_call_start_goes(info, next153, open_room, room, want):
    assert step(info, next153, open_room, room) == want


@needs_node
@pytest.mark.parametrize("info, open_room, restricted, want", [
    # restricted mode: no Element Call where the room is encrypted, or its
    # state is not known (planted-bug: `info.encrypted === true` lets the
    # unknown through; planted-bug: the check after "return")
    ({"encrypted": True}, "", True, "restricted"),
    ({}, "", True, "restricted"),
    (None, "", True, "restricted"),
    ({"encrypted": True}, "!a", True, "restricted"),
    # unencrypted rooms carry no keys: as before
    ({"encrypted": False}, "", True, "start"),
    # relaxed (planted-bug: the step without `restricted === true`)
    ({"encrypted": True}, "", False, "start"),
])
def test_restricted_mode_offers_no_element_call_in_encrypted_rooms(info, open_room, restricted, want):
    assert step(info, True, open_room, "!a", restricted) == want


def test_the_addon_link_is_the_openrepos_page():
    """The page links the add-on's OpenRepos page and nothing else
    (planted-bug: a typo or another host in the link)."""
    url = re.search(r'var addonUrl = "([^"]+)"', read("qml/call-gate.js")).group(1)
    assert url == "https://openrepos.net/content/aviarus/sailfish-browser-next153"


def test_every_element_call_start_goes_through_the_gate():
    """Only app.startElementCall sends call_start; a page that sends it
    itself skips the add-on's page and restarts a running call
    (planted-bug: RoomPage's join row back on rustrx.command call_start)."""
    hits = []
    for p in sorted((ROOT / "qml").rglob("*.qml")):
        for i, line in enumerate(p.read_text(encoding="utf-8").splitlines()):
            if '"call_start"' in line:
                hits.append(f"{p.name}:{i + 1}")
    assert len(hits) == 1 and hits[0].startswith("harbour-rustrx.qml:"), hits
    main = read("qml/harbour-rustrx.qml")
    fn = main[main.index("function startElementCall("):]
    fn = fn[:fn.index("\n    }\n")]
    assert '"call_start"' in fn


def test_minimise_message_names_agree():
    """The frame script's message and the page's listener use one name
    (planted-bug: rename one side, the button does nothing again)."""
    sent = set(re.findall(r'sendAsyncMessage\("(rustrx:[a-z]+)"', read("qml/call-bridge.js")))
    page = read("qml/pages/CallPage.qml")
    listened = set(re.findall(r'addMessageListener\("(rustrx:[a-z]+)"', page))
    assert "rustrx:minimise" in sent
    assert sent <= listened, sent - listened
    assert 'message === "rustrx:minimise"' in page


HOOK = r"""
const fs = require("fs"), vm = require("vm");
const src = fs.readFileSync(process.argv[1], "utf8");
const frame = { addEventListener() {}, addMessageListener() {}, sendAsyncMessage() {}, content: null,
  Components: { utils: {} }, Services: { obs: { addObserver() {} }, console: { registerListener() {} } } };
vm.createContext(frame); vm.runInContext(src, frame);
const events = [];
const win = { CustomEvent: function (n) { this.type = n; }, dispatchEvent(e) { events.push(e.type); },
  addEventListener() {}, console: { error() {}, warn() {} }, Intl: { Segmenter: function () {} },
  document: { readyState: "complete", addEventListener() {}, createElement() { return {}; },
              head: { appendChild(s) { win.styled = s.textContent; } } },
  Event: function (n) { this.type = n; } };
const onMessage = [];
win.addEventListener = function (n, f) { if (n === "message") onMessage.push(f); };
const probe = { asked: [], stopped: 0, fired: [] };
win.document.dispatchEvent = function (e) { probe.fired.push("document:" + e.type); };
win.navigator = { mediaDevices: {
  getUserMedia(c) { probe.asked.push(c); return { then(ok) { ok({ getTracks() { return [{ stop() { probe.stopped++; } }]; } }); } }; },
  dispatchEvent(e) { probe.fired.push(e.type); } } };
win.window = win; vm.createContext(win);
vm.runInContext(vm.runInContext("POLYFILL", frame), win);
// Element Call sets window.controls as it starts, without the host's hook
vm.runInContext("window.controls = { enablePip: function () {} }", win);
const hooked = typeof win.controls.onBackButtonPressed === "function";
if (hooked) win.controls.onBackButtonPressed();
const kept = typeof win.controls.enablePip === "function";
// a host hook already there stays
vm.runInContext("window.controls = { onBackButtonPressed: function () { window.own = 1 } }", win);
win.controls.onBackButtonPressed();
const before = probe.asked.length;
// another message, then Element Call's join (posted to its own window), twice
onMessage.forEach(f => f({ data: { api: "fromWidget", action: "content_loaded" } }));
const beforeJoin = probe.asked.length;
for (let i = 0; i < 2; i++)
  onMessage.forEach(f => f({ data: { api: "fromWidget", action: "io.element.join", requestId: "r" + i } }));
process.stdout.write(JSON.stringify({ hooked, kept, minimised: events.filter(e => e === "rustrx-minimise").length, own: win.own === 1,
  styled: win.styled || "", probe: { before: before + beforeJoin, asked: probe.asked, stopped: probe.stopped, fired: probe.fired,
  probed: events.filter(e => e === "rustrx-probed").length } }));
"""


@needs_node
def test_minimise_button_reaches_the_app():
    """Element Call's minimise button calls window.controls
    .onBackButtonPressed, which the page script sets on the object Element
    Call assigns (planted-bug: set it before Element Call replaces
    window.controls, and the button does nothing)."""
    out = subprocess.run([NODE, "-e", HOOK, str(ROOT / "qml/call-bridge.js")],
                         capture_output=True, text=True, check=True)
    got = json.loads(out.stdout)
    styled = got.pop("styled")
    probe = got.pop("probe")
    # the devices named for Element Call: one microphone capture when it
    # joins, once, stopped at once, then word to the frame script, after
    # which the call page takes the view out of view and back (planted-bugs:
    # no probe, the buttons stay off; a probe before Element Call listens; a
    # camera taken too; the track left running; no word, no reactivation)
    assert probe == {"before": 0, "asked": [{"audio": True}], "stopped": 1, "fired": [], "probed": 1}, probe
    assert got == {"hooked": True, "kept": True, "minimised": 1, "own": True}, got
    # the opaque page (the author, 12-05): Element Call's own dark colour
    # under its transparent page (planted-bug: no style, or another colour)
    assert styled == "html, body, #root { background-color: #101317 !important; }", styled


def test_the_chat_beside_a_call_keeps_the_room_open():
    """The chat attached to a call page is a second page of the room; it
    goes after the room's own page below the call is back in front, and
    closing the room then left that page empty ("No messages yet", both
    phones 12-03). Planted-bug: close the room on destruction
    unconditionally, or whenever another page of the room exists (a pop to
    the main page would then leave the room open with no page)."""
    room = read("qml/pages/RoomPage.qml")
    gone = room[room.index("Component.onDestruction:"):]
    gone = gone[:gone.index("\n    }\n")]
    assert re.search(r"if \(rustrx\.openRoomId === roomId && !otherPageOfRoomInFront\(\)\) rustrx\.closeRoom\(\)", gone)
    fn = room[room.index("function otherPageOfRoomInFront()"):]
    fn = fn[:fn.index("\n    }\n")]
    assert "p !== page" in fn and "p.roomId === page.roomId" in fn and "PageStatus.Active" in fn


def ring_for_open_call(ring, open_room, account):
    src = read("qml/call-gate.js").replace(".pragma library", "")
    script = src + "\nprocess.stdout.write(JSON.stringify(ringForOpenCall(%s, %s, %s)))" % (
        json.dumps(ring), json.dumps(open_room), json.dumps(account))
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


@needs_node
@pytest.mark.parametrize("ring, open_room, account, want", [
    # this room's call page is open on this account: no ring page over it
    # (planted-bug: no check, the ring page hid the joining call, 12-05)
    ({"account": 0, "roomId": "!a"}, "!a", 0, True),
    # another room rings: its page comes as before (planted-bug: any open
    # call page swallows every ring)
    ({"account": 0, "roomId": "!b"}, "!a", 0, False),
    # the same room id on another account is another call (planted-bug:
    # compare the room alone)
    ({"account": 1, "roomId": "!a"}, "!a", 0, False),
    # no call page: rings as before (planted-bug: an empty room id matches)
    ({"account": 0, "roomId": ""}, "", 0, False),
    ({"account": 0, "roomId": "!a"}, "", 0, False),
    (None, "!a", 0, False),
])
def test_a_ring_for_the_open_call_shows_no_ring_page(ring, open_room, account, want):
    assert ring_for_open_call(ring, open_room, account) == want


def test_the_ring_check_comes_before_the_ring_page():
    """The app asks call-gate.js before ringUp and ends the ring as answered
    here (planted-bug: the check after ringUp, or a ring left sounding)."""
    main = read("qml/harbour-rustrx.qml")
    block = main[main.index("onRingingChanged: {\n            var r = app.elementRing()"):]
    block = block[:block.index("\n        }\n")]
    # only a joined call that has not ended counts: a page behind the call
    # notice, or one that ended under its chat, lets a new ring through
    # (planted-bug: the open page alone, a call back after a hang-up was
    # swallowed without a missed note)
    assert re.search(r"var live = app\.elementCallPage && app\.elementCallPage\.started && !app\.elementCallPage\.ended", block)
    assert "CallGate.ringForOpenCall(r, live ? app.elementCallPage.roomId : \"\", rustrx.accountKey)" in block
    check = block.index("CallGate.ringForOpenCall(")
    assert check < block.index("app.ringUp(r)")
    assert 'serviceBridge.call("stopRinging", [r.roomId, false])' in block[check:block.index("app.ringUp(r)")]


def test_joining_answers_the_rooms_ring():
    """A join from the room while its ring is up ends that ring
    (planted-bug: the ring page stays and goes over the call)."""
    page = read("qml/pages/CallPage.qml")
    fn = page[page.index("function startCall()"):]
    fn = fn[:fn.index("\n    }\n")]
    assert 'serviceBridge.call("stopRinging", [roomId, false])' in fn
    assert fn.index("stopRinging") < fn.index("web.url = page.url")


def test_camera_and_microphone_are_granted_to_element_call_only():
    """The call page gives camera and microphone to Element Call's origin
    without the engine's prompt, once the view is up (planted-bugs: the add
    in Component.onCompleted, where the engine was not there yet and the
    grant was lost on the C2; another origin than the frame script's; a
    wildcard or a third type)."""
    page = read("qml/pages/CallPage.qml")
    origin = re.search(r'readonly property string callOrigin: "([^"]+)"', page).group(1)
    assert origin == re.search(r'const ORIGIN = "([^"]+)"', read("qml/call-bridge.js")).group(1)
    adds = re.findall(r'PermissionManager\.add\(([^)]*)\)', page)
    assert sorted(adds) == sorted([
        'page.callOrigin, "camera", PermissionManager.Allow, PermissionManager.Never',
        'page.callOrigin, "microphone", PermissionManager.Allow, PermissionManager.Never'])
    init = page[page.index("onViewInitialized: {"):]
    init = init[:init.index("\n        }\n")]
    assert init.count("PermissionManager.add(") == 2
    assert init.index("PermissionManager.add(") < init.index("loadFrameScript")


def test_the_addon_page_swaps_every_engine_import():
    """CallPageNext153.qml is CallPage.qml with the engine imports swapped
    by the spec's sed: an import of the system's WebView module left in it
    loads both engines into one page (planted-bug: a new
    Sailfish.WebView.Controls import without its sed line)."""
    page = read("qml/pages/CallPage.qml")
    spec = read("rpm/harbour-rustrx.spec")
    for imp in re.findall(r"^import (Sailfish\.(?:WebView|WebEngine)[\w.]*) [\d.]+$", page, re.M):
        assert "s/^import " + imp.replace(".", "\\.") + " " in spec, imp


def member_joined(msg, own="@me:hs", now=1_000_000):
    src = read("qml/call-gate.js").replace(".pragma library", "")
    script = src + "\nprocess.stdout.write(JSON.stringify(memberJoinedIn(%s, %s, %s)))" % (
        json.dumps(json.dumps(msg) if not isinstance(msg, str) else msg), json.dumps(own), json.dumps(now))
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def member(sender, content, typ="org.matrix.msc3401.call.member", key=None):
    return {"type": typ, "sender": sender, "state_key": key if key is not None else "_%s_DEV_m.call" % sender,
            "content": content}


def driver(action, data, response=None):
    m = {"api": "toWidget", "widgetId": "w", "requestId": "r", "action": action, "data": data}
    if response is not None:
        m["response"] = response
    return m


LIVE = {"application": "m.call", "call_id": "", "device_id": "DEV", "scope": "m.room",
        "focus_active": {"type": "livekit"}}


@needs_node
@pytest.mark.parametrize("msg, want", [
    # the other side's membership in the room state: the call shows
    # (planted-bug: no check, the cover never goes)
    (driver("update_state", {"state": [member("@peer:hs", LIVE)]}), True),
    (driver("send_event", member("@peer:hs", LIVE)), True),
    (driver("update_state", {"state": [member("@peer:hs", LIVE, typ="m.rtc.member")]}), True),
    # our own membership (this device's, or a stale one of ours) is not
    # someone else (planted-bug: any membership lifts the cover at once)
    (driver("update_state", {"state": [member("@me:hs", LIVE)]}), False),
    # a leave empties the content (planted-bug: a leave counts as a join)
    (driver("send_event", member("@peer:hs", {})), False),
    # a stale membership past its expiry (planted-bug: expiry ignored)
    (driver("update_state", {"state": [member("@peer:hs", dict(LIVE, created_ts=1000, expires=5000))]}), False),
    (driver("update_state", {"state": [member("@peer:hs", dict(LIVE, created_ts=999_000, expires=5000))]}), True),
    # the legacy form, devices in a list: an empty list is nobody
    (driver("update_state", {"state": [member("@peer:hs", {"memberships": []}, key="@peer:hs")]}), False),
    (driver("update_state", {"state": [member("@peer:hs", {"memberships": [{"device_id": "D"}]}, key="@peer:hs")]}), True),
    # other events and messages are not a join (planted-bug: any state
    # event, the page's own requests, or the answers)
    (driver("update_state", {"state": [{"type": "m.room.member", "sender": "@peer:hs", "state_key": "@peer:hs",
                                        "content": {"membership": "join"}}]}), False),
    (driver("send_event", {"type": "org.matrix.msc3401.call.member", "sender": "@peer:hs", "content": LIVE}), False),
    (dict(driver("update_state", {"state": [member("@peer:hs", LIVE)]}), api="fromWidget"), False),
    (driver("update_state", {"state": [member("@peer:hs", LIVE)]}, response={}), False),
    ("not json", False),
])
def test_when_someone_else_is_in_the_call(msg, want):
    assert member_joined(msg) == want


def own_joined(msg):
    src = read("qml/call-gate.js").replace(".pragma library", "")
    script = src + "\nprocess.stdout.write(JSON.stringify(ownJoinedIn(%s)))" % (
        json.dumps(json.dumps(msg) if not isinstance(msg, str) else msg))
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def page_send(data, response):
    m = {"api": "fromWidget", "widgetId": "w", "requestId": "r", "action": "send_event", "data": data}
    if response is not None:
        m["response"] = response
    return m


OWN = {"type": "org.matrix.msc3401.call.member", "state_key": "_@me:hs_DEV_m.call", "content": LIVE}


@needs_node
@pytest.mark.parametrize("msg, want", [
    # the driver's answer to our membership: sent (planted-bug: no check,
    # the call room's cover never goes)
    (page_send(OWN, {"room_id": "!r:hs", "event_id": "$e"}), True),
    (page_send(dict(OWN, type="m.rtc.member"), {"event_id": "$e"}), True),
    # the request alone, not answered yet (planted-bug: the request lifts
    # the cover before the membership is out)
    (page_send(OWN, None), False),
    # refused (planted-bug: an error answer counts as sent)
    (page_send(OWN, {"error": {"message": "Not allowed to send event"}}), False),
    # the delayed leave Element Call schedules first: no event id, empty
    # (planted-bug: any answered membership send)
    (page_send(dict(OWN, content={}), {"delay_id": "d"}), False),
    (page_send(dict(OWN, content={}), {"event_id": "$l"}), False),
    # a delayed membership (no event id yet) is not sent (planted-bug: the
    # event id not checked)
    (page_send(OWN, {"delay_id": "d"}), False),
    # another event sent, or the driver's own messages
    (page_send({"type": "m.room.message", "content": {"body": "x"}}, {"event_id": "$m"}), False),
    (dict(page_send(OWN, {"event_id": "$e"}), api="toWidget"), False),
    ("not json", False),
])
def test_our_own_join_is_through(msg, want):
    assert own_joined(msg) == want


def test_a_call_room_lifts_the_cover_on_our_own_join():
    """In a call room the cover goes once our membership is sent; in other
    calls only someone else's join lifts it (planted-bugs: ownJoined
    without callRoom in coverLifted, ordinary calls show Element Call's
    lobby again; the hook missing from onCallMessage)."""
    page = read("qml/pages/CallPage.qml")
    assert "readonly property bool callRoom: !!(rustrx.roomInfo(roomId) || {}).call_room" in page
    msg = page[page.index("onCallMessage: {"):]
    msg = msg[:msg.index("\n        }\n")]
    assert "page.callRoom && !page.ownJoined && CallGate.ownJoinedIn(data)" in msg
    assert "page.ownJoined = true" in msg


def test_the_cover_hides_the_view_until_someone_joins():
    """The web view stays hidden (opacity, so it goes on rendering) under
    the page's background and a busy indicator until the driver shows
    another member (planted-bugs: visible: false, which stops the view;
    no hook in onCallMessage, so the cover never goes; a cover that blocks
    the back gesture, the way to hang up)."""
    page = read("qml/pages/CallPage.qml")
    web = page[page.index("    WebView {\n        id: web"):]
    assert "opacity: page.coverLifted ? 1 : 0" in web[:web.index("onViewInitialized")]
    assert "visible: page.peerJoined" not in page
    busy = page[page.index("    BusyIndicator {"):]
    busy = busy[:busy.index("\n    }\n")]
    assert "BusyIndicatorSize.Large" in busy and "running: !page.coverLifted" in busy
    assert "readonly property bool coverLifted: peerJoined || fatalError || (callRoom && ownJoined)" in page
    assert page.index("    BusyIndicator {") < page.index("    WebView {")
    msg = page[page.index("onCallMessage: {"):]
    msg = msg[:msg.index("\n        }\n")]
    assert "CallGate.memberJoinedIn(data, rustrx.userId, Date.now())" in msg
    assert "page.peerJoined = true" in msg
    assert "backNavigation" not in page


def test_the_view_comes_back_after_the_probe():
    """After the capture that names the devices the call page takes the
    view out of view for a moment and gives it back its own binding
    (planted-bugs: no listener for rustrx:probed; the view left inactive;
    a fixed true that ignores the app going to the background)."""
    page = read("qml/pages/CallPage.qml")
    assert 'web.addMessageListener("rustrx:probed")' in page
    assert re.search(r'message === "rustrx:probed"\)\s*devicesShown\.start\(\)', page)
    back = page[page.index("id: devicesBack"):]
    back = back[:back.index("\n    }\n")]
    assert "web.active = Qt.binding(" in back
    assert "Qt.application.state === Qt.ApplicationActive" in back
    assert "PageStatus.Active" in back and "PageStatus.Deactivating" in back


def test_a_join_takes_the_ring_pages_place():
    """A call started while this room's ring page is in front replaces that
    page; pushed above it, the ring page stayed under the call and showed
    "is calling you" after the hang-up (C2, 12-05). Planted-bugs: always
    push; replace any ring page, another room's too."""
    main = read("qml/harbour-rustrx.qml")
    block = main[main.index("onCallUrl: {"):]
    block = block[:block.index("onDevUi:")]
    assert re.search(r'top\.objectName === "voipPage" && top\.ring && top\.ring\.roomId === roomId', block)
    assert "pageStack.replace(app.callPage(), { roomId: roomId, url: url })" in block
    assert block.index("pageStack.replace(") < block.index("pageStack.push(app.callPage()")


def fatal(level, text):
    src = read("qml/call-gate.js").replace(".pragma library", "")
    script = src + "\nprocess.stdout.write(JSON.stringify(fatalError(%s, %s)))" % (json.dumps(level), json.dumps(text))
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


@needs_node
@pytest.mark.parametrize("level, text, want", [
    # Element Call v0.29's error boundary, as call-bridge.js forwards it
    # (planted-bug: no check of the boundary's line)
    ("error", "Error boundary caught: Error: Incompatible browser @ l9@https://call.element.io/assets/index.js:259:74735", True),
    # the error object as the 11-18 page logged it, E2EE_NOT_SUPPORTED on
    # Gecko 115 (planted-bug: only the boundary's line counts)
    ("error", '{"error":{"localisedTitle":"Incompatible browser","localisedMessage":"Your web browser does not support '
              'encrypted calls.","category":"CLIENT_CONFIGURATION","code":"E2EE_NOT_SUPPORTED"},"componentStack":"x"}', True),
    ("error", '{"error":{"category":"NETWORK_CONNECTIVITY","code":"FAILED_TO_START_LIVEKIT"}}', True),
    # a LiveKit connect that failed (ServerUnreachable): Element Call's
    # LivekitConnectionError through the boundary
    ("error", '{"error":{"category":"NETWORK_CONNECTIVITY","code":"SFU_ERROR"}}', True),
    # lines Element Call only logs, no error screen: not fatal (planted-bug:
    # any error line lifts the cover)
    ("error", "ConnectionError: could not establish signal connection: ServerUnreachable", False),
    ("error", 'Cryptor error {"reason":"MissingKey","participantIdentity":"@peer:hs:DEV"}', False),
    ("error", "Failed to ask the host to close Element Call", False),
    # the boundary's text only as an error (planted-bug: any level)
    ("warn", "Error boundary caught: Error: x", False),
    ("rejection", '{"category":"UNKNOWN","code":"UNKNOWN_ERROR"}', False),
    ("error", "", False),
])
def test_a_fatal_error_is_told_from_the_rest(level, text, want):
    assert fatal(level, text) == want


def test_a_fatal_error_lifts_the_cover():
    """Element Call's error screen shows instead of the endless spinner:
    the console line that CallGate.fatalError takes for fatal sets
    fatalError, which lifts the cover like a join (planted-bugs: the check
    missing in the console branch; the cover bound to peerJoined alone)."""
    page = read("qml/pages/CallPage.qml")
    con = page[page.index('message === "rustrx:console"'):]
    con = con[:con.index('message === "rustrx:close"')]
    assert "CallGate.fatalError(data.level, data.text)" in con and "page.fatalError = true" in con
    assert "page.peerJoined ?" not in page and "!page.peerJoined\n" not in page


def test_the_call_rows_text_reads_its_own_item():
    """The room page's call row picks its text from its own properties
    (inIt, callRoom) by id: `parent.parent` from the label is Silica's
    BackgroundItem's content item, which has neither, so an empty call
    room read "Call in progress, tap to join" and an open call never read
    "In this room's call" (0.9.3, the author). Planted-bug: parent.parent
    back in the label."""
    page = read("qml/pages/RoomPage.qml")
    row = page[page.index("            BackgroundItem {\n                id: callRow"):]
    row = row[:row.index("\n            }\n")]
    assert "parent.parent" not in row
    assert "text: callRow.inIt" in row and ": callRow.callRoom && !(page.roomInfo && page.roomInfo.in_call)" in row
    assert 'qsTrId("rustrx-la-call-room-start")' in row
    assert '//% "Call room, tap to start the call"' in row
