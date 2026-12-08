# SPDX-License-Identifier: GPL-3.0-or-later
"""The debug log's way out (the author's spec of 12-03): every shared copy
anonymised, "Send to the Rustrx testing room" wired through its dialog to
the core's post_log, and the dev-only room override that keeps tests out
of the public room. The anonymiser itself is tested in
tests/cpp/loganonymiser.

Each test says which bug it exists to catch ("Planted-bug:")."""

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def code(rel):
    """A file's text without its // comments (a :// in a URL is kept)."""
    out = []
    for line in read(rel).splitlines():
        cut = re.search(r"(?<!:)//", line)
        out.append(line[:cut.start()] if cut else line)
    return "\n".join(out)


def function(src, head):
    """The body of the C++ function that starts with `head`."""
    start = src.index(head)
    body = src[start:]
    return body[:body.index("\n}\n")]


def test_every_shared_log_is_anonymised():
    """DebugLog::collect is the one way a log leaves the app: it anonymises
    what it writes, only shareableLog calls it, and every share in the QML
    hands on shareableLog's file.
    Planted-bug: collect() writes `body` as read; a page shares a file of
    the logs folder itself."""
    collect = function(read("src/DebugLog.cpp"), "QString DebugLog::collect")
    assert "LogAnonymiser::anonymise(QString::fromUtf8(body), ownUsers)" in collect
    assert "file.write(shared)" in collect and collect.count("file.write(") == 1
    callers = sorted(p.name for p in (ROOT / "src").glob("*.cpp") if "DebugLog::collect(" in p.read_text(encoding="utf-8"))
    assert callers == ["DebugLog.cpp", "Rustrx.cpp"]
    assert code("src/Rustrx.cpp").count("DebugLog::collect(") == 1
    for qml in sorted((ROOT / "qml").rglob("*.qml")):
        text = qml.read_text(encoding="utf-8")
        for m in re.finditer(r"logShare\.resources = \[(.*?)\]", text):
            assert m.group(1) == '"file://" + path', qml.name
            before = text[:m.start()]
            assert "var path = rustrx.shareableLog()" in [l.strip() for l in before.rstrip().splitlines()[-4:]], qml.name
        assert "/logs/" not in text and not re.search(r"\bapp\.log(?!\w)", text), qml.name


def test_header_says_anonymised_and_version():
    """The shared file's first line names the version and that it is
    anonymised; the own accounts go in, the shown one first.
    Planted-bug: the header without "anonymised", or collect() called
    without the own user ids (the own account would be user1)."""
    share = function(read("src/Rustrx.cpp"), "QString Rustrx::shareableLog()")
    first = re.search(r'header = QStringLiteral\("([^"\\]*)', share).group(1)
    assert first.startswith("Rustrx %1 debug log, anonymised")
    assert ".arg(QStringLiteral(APP_VERSION)" in share
    assert "own << (m_cur->loggedIn ? m_cur->userId : m_cur->keptUser);" in share
    assert "DebugLog::collect(dir, header, own)" in share


def test_testing_room_and_its_override():
    """The public room is the default target; the override is a DebugValue
    that acts (held only in dev mode), so a dconf key alone never moves a
    user's post, and an empty one gives the public room back.
    Planted-bug: `acts: false` on the override; the target from a plain
    ConfigurationValue; the public alias mistyped."""
    lp = code("qml/components/LogPost.qml")
    assert 'readonly property string publicRoom: "#rustrx-testing:matrix.org"' in lp
    m = re.search(r"property DebugValue override: DebugValue \{([^}]*)\}", lp)
    assert m and 'name: "debugLogRoom"' in m.group(1) and 'defaultValue: ""' in m.group(1)
    assert "acts" not in m.group(1)
    assert "ConfigurationValue" not in lp
    assert ('readonly property string target: String(override.value || "").length ? String(override.value) : publicRoom'
            in lp)
    assert "acts: true" in read("qml/components/DebugValue.qml")
    assert "!acts || rustrx.devMode ? conf.value : defaultValue" in read("qml/components/DebugValue.qml")


def test_target_is_read_once_and_logged():
    """The target is read when the dialog opens and logged then, and Accept
    posts to that same value, not to whatever the override says by then.
    Planted-bug: onAccepted posts to app.logPost.target; the log line gone."""
    tab = code("qml/pages/settings/AccountTab.qml")
    assert 'pageStack.push(Qt.resolvedUrl("../LogPostDialog.qml"), { target: app.logPost.target })' in tab
    dialog = code("qml/pages/LogPostDialog.qml")
    assert "onAccepted: app.logPost.post(target, note.text)" in dialog
    assert 'Component.onCompleted: console.log("debug log: the dialog posts to", target)' in dialog
    assert "app.logPost.target" not in dialog
    assert "canAccept: !app.logPost.busy" in dialog


def test_post_flow_wiring():
    """LogPost sends post_log with the dialog's room, the anonymised file
    and the note; "Log posted" comes from the core's log_posted only, a
    post_log error ends the wait; the window holds LogPost.
    Planted-bug: the notification shown right after the command; path from
    somewhere other than shareableLog; busy never reset on an error."""
    lp = code("qml/components/LogPost.qml")
    post = lp[lp.index("function post("):lp.index("property Connections")]
    assert "var path = rustrx.shareableLog()" in post
    assert 'var c = { cmd: "post_log", target: room, path: path }' in post
    assert "c.caption = String(note).trim()" in post
    assert "notifyLogPosted" not in post
    assert "if (!rustrx.loggedIn)" in post
    events = lp[lp.index("property Connections"):]
    assert "onLogPosted:" in events and 'serviceBridge.call("notifyLogPosted", [logPost.account, roomId])' in events
    assert 'onErrorOccurred: if (cmd === "post_log") logPost.busy = false' in events
    assert "property LogPost logPost: LogPost { }" in code("qml/harbour-rustrx.qml")
    assert 'type == QLatin1String("log_posted")' in read("src/Rustrx.cpp")
    assert "emit logPosted(" in read("src/Rustrx.cpp")
    service = code("qml/Service.qml")
    note = service[service.index("function notifyLogPosted"):]
    assert 'service.action("default", "openAccountRoom", [ String(account), roomId ])' in note
    assert "isTransient: true" in note


def test_post_log_errors_are_worded():
    """A post_log error is said as a join's or as the upload's.
    Planted-bug: the "joining: " prefix not taken off, so the join
    sentences never match; post_log silenced in the global handler; the
    upload without its timeout."""
    app = code("qml/harbour-rustrx.qml")
    fe = app[app.index("function friendlyError"):]
    block = fe[fe.index('if (cmd === "post_log")'):]
    block = block[:block.index("\n        }\n")]
    assert "joining = /^joining: /.test(m)" in block
    assert 'm = m.replace(/^(joining|upload): /, "")' in block
    handler = app[app.index("onErrorOccurred: {"):]
    handler = handler[:handler.index("errorNotice.show(friendlyError(cmd, message))")]
    assert '"post_log"' not in handler
    rooms = read("core/src/core/rooms.rs")
    body = rooms[rooms.index("pub(crate) async fn post_log"):]
    body = body[:body.index("\n    }\n")]
    for stage in ('anyhow!("joining: {e:#}")', 'anyhow!("upload: {e}")'):
        assert stage in body
    # the file read before any join (no join into a public room for a
    # file that cannot go), the upload bounded (the SDK retries without
    # end, and the dialog's Send would stay off)
    assert body.index("tokio::fs::read(path)") < body.index("self.join_quietly(")
    assert "tokio::time::timeout(POST_LOG_TIMEOUT, room.send_attachment(" in body
    assert 'anyhow!("upload: timed out")' in body
    assert "pub(crate) const POST_LOG_TIMEOUT: Duration" in read("core/src/consts.rs")
    # joined quietly (no "joined" a page would take as its own), sent
    # awaited rather than queued
    assert "self.join_quietly(" in body and '"ev": "joined"' not in body
    assert ".send_attachment(" in body and "use_send_queue" not in body


def test_main_button_and_secondary_share():
    """The testing room is the main button; the share sheet a smaller line
    under it; Delete stays.
    Planted-bug: the share sheet back as the main button."""
    tab = code("qml/pages/settings/AccountTab.qml")
    post = tab.index('objectName: "post-log"')
    share = tab.index('objectName: "share-log"')
    clear = tab.index('objectName: "clear-log"')
    assert post < share < clear
    assert tab[:post].rstrip().endswith("PageButton {")
    assert tab[:share].rstrip().endswith("LinkRow {")
    assert "secondary: true" in tab[share:share + 200]
