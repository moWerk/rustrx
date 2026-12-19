# SPDX-License-Identifier: GPL-3.0-or-later
"""A notification's Reply: the text the user typed is sent, or the user is
told it was not. Never dropped with only a log line (0.9: a reply for a
room without a listed line, or one that came while a window-less process
was leaving, went nowhere and nobody saw it).

Each test names the bug it catches ("Planted-bug:"); it was trusted only
after failing against that bug planted on purpose."""

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def function(src, head):
    """The body of the C++ function that starts with `head`."""
    body = src[src.index(head):]
    return body[:body.index("\n}\n")]


def test_reply_is_sent_or_said():
    """Every way out of replyFromAccountNotification after the same-user
    check either sends (replyRequested) or says it was not sent
    (replyFailed, kept false: a refused caller's text is no draft).
    Planted-bug: the old `if (leaving("reply")) return;` put back; the
    refusal's `emit replyFailed` taken out."""
    body = function(read("src/Rustrx.cpp"), "void Rustrx::replyFromAccountNotification(")
    assert 'leaving("reply")' not in body
    assert "NotifyGate::replyFor(calledFromDBus(), m_posted.hasRoom(key, roomId), m_leaving)" in body
    assert "emit replyRequested(roomId, text, key);" in body
    assert "emit replyFailed(roomId, QString(), false, key);" in body
    # the only silent return is another user's call
    after = body[body.index('fromNotifications("reply")'):]
    returns = [m.start() for m in re.finditer(r"\breturn;", after)]
    assert len(returns) == 2
    assert after.index("emit replyRequested") < returns[1]


def test_not_sent_reaches_the_user():
    """replyFailed posts the room's "Your reply was not sent" line, and a
    push-woken process stays for it.
    Planted-bug: Service.qml's onReplyFailed removed; main.cpp's idle kick
    on replyFailed removed (the process gone before the line is up)."""
    service = read("qml/Service.qml")
    assert "onReplyFailed: service.notifyReplyFailed(account, roomId, kept)" in service
    assert "QObject::connect(&rustrx, &Rustrx::replyFailed, &idle, kick);" in read("src/main.cpp")


# --- a reply waiting for its account's login (qml/reply-wait.js) ---

import json
import shutil
import subprocess

import pytest

NODE = shutil.which("node")
needs_node = pytest.mark.skipif(not NODE, reason="node not installed")


def js(fn, *args):
    src = read("qml/reply-wait.js").replace(".pragma library", "")
    script = src + "\nprocess.stdout.write(JSON.stringify(%s(%s)))" % (fn, ", ".join(json.dumps(a) for a in args))
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def reply(account, room, at):
    return {"account": account, "cmd": {"cmd": "notification_reply", "room_id": room, "body": "x"}, "at": at}


@needs_node
def test_a_waiting_reply_is_given_up_after_its_wait():
    """Planted-bug: split() keeps every entry (a reply for an account that
    never logs in waits for ever); the >= turned into > (one ms late is
    fine, but the bound must hold at exactly waitMs)."""
    mark = {"account": 0, "cmd": {"cmd": "mark_read", "room_id": "!m:x"}, "at": 0}
    pending = [reply(0, "!a:x", 1000), mark, reply(1, "!b:x", 20000)]
    r = js("split", pending, 31000, 30000)
    assert r["gaveUp"] == [{"account": 0, "roomId": "!a:x"}]
    # other commands are never given up, a younger reply waits on
    assert [p["cmd"]["room_id"] for p in r["keep"]] == ["!m:x", "!b:x"]
    assert js("split", pending, 30999, 30000)["gaveUp"] == []


@needs_node
def test_the_check_runs_while_a_reply_waits():
    """Planted-bug: waitsForReply() false for a reply (the timer stops)."""
    assert js("waitsForReply", [reply(0, "!a:x", 0)]) is True
    assert js("waitsForReply", [{"account": 0, "cmd": {"cmd": "react"}, "at": 0}]) is False
    assert js("waitsForReply", []) is False


def test_the_queue_keeps_its_first_time_and_gives_up():
    """A flush (every accountsChanged) must not restart a reply's wait, and
    the timer hands what it gives up to rustrx.replyGaveUp.
    Planted-bug: flushPending without the entry's `at`; the timer's
    replyGaveUp call removed; the queue push without `at`."""
    svc = read("qml/Service.qml")
    assert "whenLoggedIn(waiting[i].account, waiting[i].cmd, waiting[i].at)" in svc
    assert "at: at || Date.now()" in svc
    assert "rustrx.replyGaveUp(r.gaveUp[i].account, r.gaveUp[i].roomId)" in svc
    assert "ReplyWait.split(service.pendingCommands, Date.now(), Tunables.replyLoginWaitMs)" in svc
    assert "replyLoginWait.start()" in svc


def test_a_push_woken_process_stays_for_its_replies():
    """main.cpp's push-woken process ends only through Rustrx::leaveWithin
    with the reply's full hold.
    Planted-bug: idle's timeout straight to quit again; maxLife quitting
    without leave()."""
    main = read("src/main.cpp")
    block = main[main.index("if (pushWake) {\n        // gone 30 s"):]
    block = block[:block.index("const int rc = app->exec();")]
    assert "QCoreApplication::quit" not in block
    assert "QObject::connect(&idle, &QTimer::timeout, app.data(), leave);" in block
    assert "rustrx.leaveWithin(ReplyWait::kHoldMs);" in block
    assert "leave();" in block
    gave = function(read("src/Rustrx.cpp"), "void Rustrx::replyGaveUp(")
    assert "emit replyFailed(roomId, QString(), false, account);" in gave


def test_every_quit_waits_for_replies():
    """Every way a Rustrx process ends goes through leaveWithin, whose step
    gives up what is left and only then quits: Quit (the stand-in's button,
    an update), SIGTERM, the app's window closed, a stand-in leaving for the
    app. The dev hook's quit (tests only) is the one exception.
    Planted-bug: quit() back to its own singleShot quit; SIGTERM on
    rustrx.quit() (the full 60 s, past firejail's 10 s); the window's close
    quitting the app at once (quitOnLastWindowClosed); activateWith quitting
    at once; the replies' wiring removed; leaveStep quitting without giving
    up."""
    cpp = read("src/Rustrx.cpp")
    main = read("src/main.cpp")
    quits = [l.strip() for l in cpp.splitlines() if "QCoreApplication::quit" in l]
    # leaveStep's, and the dev hook's
    assert len(quits) == 2, quits
    assert "leaveWithin(ReplyWait::kHoldMs);" in function(cpp, "void Rustrx::quit()")
    assert "leaveWithin(ReplyWait::kSignalHoldMs);" in function(cpp, "void Rustrx::quitForSignal()")
    assert "leaveWithin(ReplyWait::kHoldMs);" in function(cpp, "void Rustrx::quitForWindowClosed()")
    assert "leaveWithin(ReplyWait::kSignalHoldMs); });" in function(cpp, "bool Rustrx::activateWith(")
    step = function(cpp, "void Rustrx::leaveStep()")
    assert "m_replies.step(" in step and "replyGaveUp(o.account, o.roomId);" in step
    assert step.index("replyGaveUp(") < step.index("QCoreApplication::quit")
    assert "m_replies.started(account, roomId," in cpp
    assert cpp.count("m_replies.ended(account, roomId);") == 2
    assert "rustrx.quitForSignal();" in main
    assert "app->setQuitOnLastWindowClosed(false);" in main
    assert "&QGuiApplication::lastWindowClosed, &rustrx, &Rustrx::quitForWindowClosed" in main
    # a launch while the closed app waits is not shown (no window made again)
    assert "if (rustrx.quitting()) {" in main


def test_the_signal_wait_fits_the_units_stop():
    """The SIGTERM wait plus the rest of the quit stays under firejail's
    10 s and the unit's TimeoutStopSec; the update path restarts the
    stand-in without blocking the RPM transaction.
    Planted-bug: kSignalHoldMs raised to the full hold; TimeoutStopSec
    lowered; %post's --no-block dropped."""
    import re as _re
    rw = read("src/ReplyWait.h")
    hold = int(_re.search(r"kSignalHoldMs = (\d+);", rw).group(1))
    keys = read("src/Keys.h")
    shutdown = int(_re.search(r"kShutdownMs = (\d+);", keys).group(1))
    hangup = int(_re.search(r"kVoipQuitHangupMs = (\d+);", keys).group(1))
    delay = int(_re.search(r"kQuitDelayMs = (\d+);", keys).group(1))
    assert hold + shutdown + hangup + delay < 10000
    unit = read("systemd/harbour-rustrx.service")
    stop = int(_re.search(r"TimeoutStopSec=(\d+)", unit).group(1))
    assert hold + shutdown + hangup + delay < stop * 1000
    assert "systemctl-user --no-block try-restart harbour-rustrx.service" in read("rpm/harbour-rustrx.spec")


# --- one's own latest event is not the news (2026-12-17) ---

def test_a_notification_does_not_show_ones_own_latest_event():
    """A message and one's own reaction from another device came in with
    one sync (the push pause catching up): the room's preview was the
    reaction, and in a direct chat, where the preview has no sender, the
    notification read as the other side's. notify() shows the count then.
    Planted-bug: the latest_own guard dropped from notify(); the row without
    latest_own."""
    svc = read("qml/Service.qml")
    assert "var shown = fresh !== false && !info.latest_own" in svc
    assert 'var last = shown ? lineText(info) : ""' in svc
    row = (ROOT / "core/src/serialize.rs").read_text(encoding="utf-8")
    assert '"latest_own": latest_own,' in row
    # the row's latest fields from one read of the latest event (2026-12-19)
    assert "latest_fields(&latest, room.own_user_id())" in row


def test_a_count_only_notification_offers_no_reaction_to_ones_own():
    """When notify() shows only the count, the room's latest event is one's
    own (or the older one the SDK kept): its id must not reach the
    notification's actions or offered emoji, else a reaction button reacts
    to one's own message (moWerk's review of #9).
    Planted-bug: pass `latest` unconditionally again."""
    svc = read("qml/Service.qml")
    notify = svc[svc.index("function notify("):]
    notify = notify[:notify.index("\n    }\n")]
    assert 'var latest = shown ? (info.latest_event_id || "") : ""' in notify
    assert "n.remoteActions = roomActions(account, roomId, latest)" in notify
    assert "publishRoom(n, account, roomId, latest)" in notify


def test_a_notification_without_its_message_gets_it_quietly():
    """A voice message still encrypted when the wait ran out: the room's
    newest was one's own earlier message, shown as the notification
    (2026-12-17). The count goes with the banner (fresh false from
    RoomLists), the message's text follows in place without a second
    banner or sound (latestCame).
    Planted-bugs: onNewMessages without fresh; notifyLatest without
    noPreview; no onLatestCame."""
    svc = read("qml/Service.qml")
    assert "service.notify(account, roomId, roomName, count, fresh)" in svc
    assert "onLatestCame: service.notifyLatest(account, roomId)" in svc
    latest = svc[svc.index("function notifyLatest("):]
    latest = latest[:latest.index("\n    }\n")]
    assert "noPreview(n)" in latest
    assert "publishRoom(n, account, roomId, latest)" in latest
    assert latest.index("noPreview(n)") < latest.index("publishRoom(")

# --- a counts push wakes a paused sync (2026-12-17) ---

def test_a_counts_push_wakes_a_paused_sync():
    """Read in another client: the homeserver pushes counts only. A paused
    sync ran on only at the next message, so the read room's notification
    stayed (2026-12-17); it runs again for it now, and pauses a minute later.
    Planted-bugs: no countsPushed connection; resuming without the
    syncPaused check."""
    rx = read("src/Rustrx.cpp")
    hook = rx[rx.index("&UnifiedPush::countsPushed"):]
    hook = hook[:hook.index("});")]
    assert "if (a->syncPaused)" in hook
    assert 'pushPauseResume(a, "counts push")' in hook
    assert hook.index("if (a->syncPaused)") < hook.index("pushPauseResume(")
