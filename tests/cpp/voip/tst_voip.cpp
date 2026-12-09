// SPDX-License-Identifier: GPL-3.0-or-later
// src/Voip.cpp: two engines call each other through a stand-in for the
// core (each one's "voip_send" arrives at the other as a "voip" event,
// and back at itself as its own echo), with GStreamer's webrtcbin, ICE on
// this machine, DTLS, SRTP and Opus for real. A test tone goes in on both
// sides; the far end's level and packet counts show it came through.
//
// Also the echo canceller's frame pairing (src/AecFrames.h) and what a
// call leaves behind for the next one.
//
// Each test names the bug it exists to catch ("Planted-bug:"); it was
// trusted only after failing against that bug planted on purpose.

#include "Voip.h"
#include "AecFrames.h"
#include "VideoFrames.h"
#include "CallKeepAlive.h"

#include <QtTest>

#include <gst/gst.h>

// MCE's keepalive as the test sees it: each hold and release
class Held : public CallKeepAlive
{
public:
    QList<bool> calls;
    bool on = false;
    void holdCpu(bool hold) override
    {
        calls << hold;
        on = hold;
    }
};

// What the call sends, packet by packet: each RTP packet's timestamp
// (bytes 4-7 of its header), from the payloader on; and the microphone
// thread held up now and then, as a busy or sleepy phone does
struct Uplink
{
    QMutex lock;
    QList<quint32> rtp;
    int stalls = 0;
    int buffers = 0;

    static GstPadProbeReturn onRtp(GstPad *, GstPadProbeInfo *info, gpointer self)
    {
        GstBuffer *buf = GST_PAD_PROBE_INFO_BUFFER(info);
        guint8 head[8];
        if (buf && gst_buffer_extract(buf, 0, head, 8) == 8) {
            Uplink *u = static_cast<Uplink *>(self);
            QMutexLocker l(&u->lock);
            u->rtp << (quint32(head[4]) << 24 | quint32(head[5]) << 16 | quint32(head[6]) << 8 | quint32(head[7]));
        }
        return GST_PAD_PROBE_OK;
    }
    // every third captured buffer waits 15 to 75 ms before the echo
    // canceller gets it (well under the 200 ms queue)
    static GstPadProbeReturn onCapture(GstPad *, GstPadProbeInfo *, gpointer self)
    {
        Uplink *u = static_cast<Uplink *>(self);
        if (++u->buffers % 3 == 0) {
            g_usleep(gulong(15000 + (u->buffers * 7919) % 60000));
            ++u->stalls;
        }
        return GST_PAD_PROBE_OK;
    }
    void attach(GstElement *pipe)
    {
        GstElement *capture = gst_bin_get_by_name(GST_BIN(pipe), "capture");
        GstPad *in = gst_element_get_static_pad(capture, "sink");
        gst_pad_add_probe(in, GST_PAD_PROBE_TYPE_BUFFER, &Uplink::onCapture, this, nullptr);
        gst_object_unref(in);
        gst_object_unref(capture);
        GstIterator *it = gst_bin_iterate_recurse(GST_BIN(pipe));
        GValue item = G_VALUE_INIT;
        while (gst_iterator_next(it, &item) == GST_ITERATOR_OK) {
            GstElement *e = GST_ELEMENT(g_value_get_object(&item));
            GstElementFactory *f = gst_element_get_factory(e);
            if (f && QByteArray(GST_OBJECT_NAME(f)) == "rtpopuspay") {
                GstPad *out = gst_element_get_static_pad(e, "src");
                gst_pad_add_probe(out, GST_PAD_PROBE_TYPE_BUFFER, &Uplink::onRtp, this, nullptr);
                gst_object_unref(out);
            }
            g_value_reset(&item);
        }
        g_value_unset(&item);
        gst_iterator_free(it);
    }
};

class Wire : public QObject
{
    Q_OBJECT
public:
    Voip a, b;
    QStringList sent;   // "a:m.call.invite", ...
    QList<QVariantMap> contents;   // each sent event's content, in order with `sent`'s events
    bool deliver = true;
    int answerDelayMs = 0;   // the answer's way to the caller (federation lag)

    Wire()
    {
        a.setOwnUserId(QStringLiteral("@a:example.org"));
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        // two different tones: with the same one on both sides, each echo
        // canceller learns the far end as its own echo and takes it out
        // after a few seconds (the audit measured -54 dB at 10 s)
        a.setTestTone(true, 440);
        b.setTestTone(true, 660);
        connect(&a, &Voip::command, this, [this](const QVariantMap &c) { route(&a, &b, "@a:example.org", "a", c); });
        connect(&b, &Voip::command, this, [this](const QVariantMap &c) { route(&b, &a, "@b:example.org", "b", c); });
    }

    // what the core would do with the command, a moment later
    void route(Voip *from, Voip *to, const char *sender, const char *name, const QVariantMap &c)
    {
        if (c.value("cmd") == QLatin1String("turn_server")) {
            QTimer::singleShot(10, from, [from]() { from->handleTurn({ { "uris", QVariantList() } }); });
            return;
        }
        if (c.value("cmd") != QLatin1String("voip_send"))
            return;
        const QString type = c.value("type").toString();
        sent << QString::fromLatin1(name) + QLatin1Char(':') + type;
        QVariantMap logged = c.value("content").toMap();
        logged.insert("_type", QString::fromLatin1(name) + QLatin1Char(':') + type);
        contents << logged;
        // the core's "voip_sent", slow for an invite or answer (a busy
        // server), so candidates would overtake them if they did not wait
        const bool slow = type == QLatin1String("m.call.invite") || type == QLatin1String("m.call.answer");
        const QVariantMap ack{ { "type", type }, { "call_id", c.value("content").toMap().value("call_id") } };
        QTimer::singleShot(slow ? 600 : 5, from, [this, from, name, ack]() {
            sent << QString::fromLatin1(name) + QLatin1String(":sent:") + ack.value("type").toString();
            from->handleSent(ack);
        });
        QVariantMap ev{ { "ev", "voip" }, { "room_id", c.value("room_id") }, { "type", c.value("type") },
                        { "sender", QString::fromLatin1(sender) }, { "sender_name", QString::fromLatin1(name) },
                        { "content", c.value("content") }, { "age_ms", 0 }, { "room_name", "DM" }, { "is_dm", true } };
        if (!deliver)
            return;
        QVariantMap echo = ev;
        echo.insert("own", true);
        ev.insert("own", false);
        const int delay = type == QLatin1String("m.call.answer") ? qMax(5, answerDelayMs) : 5;
        QTimer::singleShot(delay, to, [to, ev]() { to->handleEvent(ev); });
        QTimer::singleShot(5, from, [from, echo]() { from->handleEvent(echo); });
    }
};

class TestVoip : public QObject
{
    Q_OBJECT

private slots:
    // Planted-bug: candidates that arrive before the remote description
    // are dropped instead of kept (remote_candidates stays 0).
    // Planted-bug: no select_answer from the caller (sent list check).
    // Planted-bug: candidates go out before the core sent the invite or
    // answer (the order check). Planted-bug: the same tone on both sides
    // (the late level check fails: the echo canceller takes it out).
    void aCallCarriesAudioBothWays()
    {
        Wire w;
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QCOMPARE(w.a.state(), QStringLiteral("outgoing"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        QCOMPARE(w.b.peerName(), QStringLiteral("a"));
        // the caller's candidates arrive before the answer, as they do
        // when a person takes a moment to pick up
        QTRY_VERIFY_WITH_TIMEOUT(w.sent.contains(QStringLiteral("a:m.call.candidates")), 5000);
        QTest::qWait(200);
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("connected"), 15000);
        // the tone arrives on both sides, and packets flow both ways
        QTRY_VERIFY_WITH_TIMEOUT(w.a.status().value("remote_level_db").toDouble() > -40, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() > -40, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(w.a.status().value("packets_in").toInt() > 20, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(w.b.status().value("packets_in").toInt() > 20, 10000);
        // and it lasts: still there after the echo cancellers had time to
        // adapt (a canceller eating the far end fails here)
        QTest::qWait(8000);
        QVERIFY2(w.a.status().value("remote_level_db").toDouble() > -40, qPrintable(w.a.status().value("remote_level_db").toString()));
        QVERIFY2(w.b.status().value("remote_level_db").toDouble() > -40, qPrintable(w.b.status().value("remote_level_db").toString()));
        QVERIFY(w.sent.indexOf(QStringLiteral("a:m.call.candidates")) > w.sent.indexOf(QStringLiteral("a:sent:m.call.invite")));
        QVERIFY(w.sent.indexOf(QStringLiteral("b:m.call.candidates")) > w.sent.indexOf(QStringLiteral("b:sent:m.call.answer")));
        QVERIFY(w.a.status().value("remote_candidates").toInt() > 0);
        QVERIFY(w.b.status().value("remote_candidates").toInt() > 0);
        QVERIFY(w.sent.contains(QStringLiteral("a:m.call.select_answer")));
        QVERIFY(w.sent.contains(QStringLiteral("a:m.call.candidates")));
        QVERIFY(w.sent.contains(QStringLiteral("b:m.call.candidates")));
        w.a.hangup();
        QCOMPARE(w.a.state(), QStringLiteral("idle"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
        QCOMPARE(w.b.endReason(), QStringLiteral("hangup"));
    }

    // A microphone slow to start (the answerer's tone 1.5 s late): with key
    // presses offered (Rustrx's default), rtpdtmfsrc's caps reach our audio
    // pad first, and webrtcbin answers with that pad's codecs, so the
    // answer must wait for Opus. Each call test answered within that window
    // now and then (0.9.3: one or two of them failed per suite run here, no
    // sound either way). Planted-bug: answerWhenReady not waiting (the
    // answer has telephone-event only).
    void anAnswerWaitsForTheMicrophone()
    {
        Wire w;
        w.b.setTestMicDelay(1500);
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.answer();
        QTRY_VERIFY_WITH_TIMEOUT(w.sent.contains(QStringLiteral("b:m.call.answer")), 10000);
        const QString answer = lastSent(w, QStringLiteral("b:m.call.answer")).value("answer").toMap().value("sdp").toString();
        QVERIFY2(Voip::payloadType(answer, QStringLiteral("audio"), QStringLiteral("opus")) > 0, qPrintable(answer));
        QVERIFY2(Voip::telephoneEventPt(answer) > 0, qPrintable(answer));
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(w.a.status().value("remote_level_db").toDouble() > -40, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() > -40, 10000);
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
    }

    // An answer that takes a while to reach the caller (23 s from tchncs.de
    // to matrix.org, the author's first test of 0.6): the answerer's ICE
    // gives up after some 8 s without the caller's replies, and the call
    // must still connect once the answer is there.
    // Planted-bug: ICE "failed" ends the call at once.
    void aLateAnswerStillConnects()
    {
        Wire w;
        w.answerDelayMs = 12000;
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 30000);
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("connected"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(w.a.status().value("remote_level_db").toDouble() > -40, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() > -40, 10000);
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
    }

    // The caller waits a little past its invite's lifetime: an answer sent
    // in time that comes late (7-10 s between matrix.org and tchncs.de, the
    // caller had ended the call 134 ms before it came) still connects; with
    // no answer at all the call ends after the grace, as invite_timeout.
    // Planted-bug: the invite timer is the bare lifetime (ends at 2 s).
    void anAnswerJustInTimeStillConnects()
    {
        Wire w;
        w.a.setInviteLifetime(2000);
        w.answerDelayMs = 5000;
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 20000);
        QVERIFY(w.a.endReason().isEmpty());
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);

        Wire n;
        n.a.setInviteLifetime(1000);
        QElapsedTimer t;
        t.start();
        n.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(n.a.state(), QStringLiteral("idle"), 1000 + Keys::kVoipAnswerGraceMs + 5000);
        QCOMPARE(n.a.endReason(), QStringLiteral("invite_timeout"));
        QVERIFY(t.elapsed() >= 1000 + Keys::kVoipAnswerGraceMs - 500);
    }

    // The microphone's frames keep their capture time through the echo
    // canceller: with its thread held up now and then, every Opus packet
    // still follows the one before by exactly 20 ms of RTP time (960 at
    // 48 kHz). With the frames stamped when they were pushed, the bursts
    // after each stall made the timestamps wobble: clicks at the far end.
    // Planted-bug: the appsrc stamps at push time (do-timestamp=true,
    // our timestamps dropped).
    void outgoingTimestampsAdvanceOneFrameAtATime()
    {
        Uplink up;   // outlives the pipeline's probes
        Wire w;
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_VERIFY_WITH_TIMEOUT(w.a.pipeline(), 5000);
        up.attach(w.a.pipeline());
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() > -40, 10000);
        QTest::qWait(3000);
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
        QMutexLocker l(&up.lock);
        QVERIFY2(up.stalls > 20, qPrintable(QString::number(up.stalls)));
        QVERIFY2(up.rtp.size() > 120, qPrintable(QString::number(up.rtp.size())));
        // in the first second the queue before the encoder drops what
        // comes while the link is set up: whole 10 ms frames missing,
        // honestly shown (480); from then on not one
        QStringList off;
        for (int i = 1; i < up.rtp.size(); ++i) {
            const quint32 step = up.rtp.at(i) - up.rtp.at(i - 1);
            if (i < 50 ? step == 0 || step % 480 : step != 960)
                off << QStringLiteral("%1:%2").arg(i).arg(qint32(step));
        }
        QVERIFY2(off.isEmpty(), qPrintable(QStringLiteral("%1 of %2 steps off: ").arg(off.size()).arg(up.rtp.size())
                                           + QStringList(off.mid(0, 12)).join(QLatin1Char(' '))));
    }

    // The CPU is held from calling or ringing to the end, whichever way
    // it ends, and let go once.
    // Planted-bug: never let go. Planted-bug: held only while the call
    // has audio (not while it rings).
    void theCpuIsHeldForTheCall()
    {
        {
            // calling, connected, hung up here; and ringing, hung up there
            Held a, b;   // outlive the engines
            Wire w;
            w.a.setKeepAlive(&a);
            w.b.setKeepAlive(&b);
            w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
            QCOMPARE(a.calls, QList<bool>{ true });
            QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
            QCOMPARE(b.calls, QList<bool>{ true });
            w.b.answer();
            QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
            QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("connected"), 15000);
            QCOMPARE(a.calls, QList<bool>{ true });
            QCOMPARE(b.calls, QList<bool>{ true });
            w.a.hangup();
            QCOMPARE(a.calls, (QList<bool>{ true, false }));
            QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
            QCOMPARE(b.calls, (QList<bool>{ true, false }));
        }
        {
            // rejected while ringing; an answer that cannot be sent
            Held k;
            Voip b;
            b.setKeepAlive(&k);
            b.setOwnUserId(QStringLiteral("@b:example.org"));
            b.handleEvent(invite("c1", 60000, true));
            QVERIFY(k.on);
            b.reject();
            QCOMPARE(k.calls, (QList<bool>{ true, false }));
            b.handleEvent(invite("c2", 60000, true));
            b.answer();
            b.sendFailed();
            QCOMPARE(b.state(), QStringLiteral("idle"));
            QCOMPARE(k.calls, (QList<bool>{ true, false, true, false }));
        }
        {
            // gone mid-call (quitting while it rings never reaches idle)
            Held k;
            {
                Voip b;
                b.setKeepAlive(&k);
                b.setOwnUserId(QStringLiteral("@b:example.org"));
                b.handleEvent(invite("c1", 60000, true));
                QVERIFY(k.on);
            }
            QCOMPARE(k.calls, (QList<bool>{ true, false }));
        }
    }

    // Planted-bug: the caller ignores m.call.reject (it rings on).
    void aRejectEndsTheCaller()
    {
        Wire w;
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.reject();
        QCOMPARE(w.b.state(), QStringLiteral("idle"));
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("idle"), 3000);
        QCOMPARE(w.a.endReason(), QStringLiteral("rejected"));
        QVERIFY(w.sent.contains(QStringLiteral("b:m.call.reject")));
    }

    // Planted-bug: our own answer from another device is taken as the
    // peer's (the phone rings on after we answered elsewhere).
    void answeredOnAnotherDevice()
    {
        Voip b;
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        b.handleEvent({ { "type", "m.call.invite" }, { "room_id", "!dm" }, { "sender", "@a:example.org" }, { "own", false },
                        { "age_ms", 0 }, { "is_dm", true }, { "content", QVariantMap{ { "call_id", "c1" }, { "party_id", "pa" }, { "version", "1" },
                                                                   { "lifetime", 60000 },
                                                                   { "offer", QVariantMap{ { "type", "offer" }, { "sdp", "v=0" } } } } } });
        QCOMPARE(b.state(), QStringLiteral("incoming"));
        b.handleEvent({ { "type", "m.call.answer" }, { "room_id", "!dm" }, { "sender", "@b:example.org" }, { "own", true },
                        { "content", QVariantMap{ { "call_id", "c1" }, { "party_id", "other-device" }, { "version", "1" } } } });
        QCOMPARE(b.state(), QStringLiteral("idle"));
        QCOMPARE(b.endReason(), QStringLiteral("answered_elsewhere"));
        QVERIFY(!b.declinedElsewhere());

        // declined on another device: the same end on the call page, but a
        // missed call for the notifications (Service.qml)
        // Planted-bug: an own reject is not told from an own answer
        const QVariantMap again{ { "type", "m.call.invite" }, { "room_id", "!dm" }, { "sender", "@a:example.org" }, { "own", false },
                                 { "age_ms", 0 }, { "is_dm", true },
                                 { "content", QVariantMap{ { "call_id", "c2" }, { "party_id", "pa" }, { "version", "1" }, { "lifetime", 60000 },
                                                           { "offer", QVariantMap{ { "type", "offer" }, { "sdp", "v=0" } } } } } };
        b.handleEvent(again);
        QCOMPARE(b.state(), QStringLiteral("incoming"));
        QVERIFY(!b.declinedElsewhere());
        b.handleEvent({ { "type", "m.call.reject" }, { "room_id", "!dm" }, { "sender", "@b:example.org" }, { "own", true },
                        { "content", QVariantMap{ { "call_id", "c2" }, { "party_id", "other-device" }, { "version", "1" } } } });
        QCOMPARE(b.endReason(), QStringLiteral("answered_elsewhere"));
        QVERIFY(b.declinedElsewhere());
        // and a new call starts without it
        QVariantMap third = again;
        QVariantMap c3 = third.value("content").toMap();
        c3.insert("call_id", "c3");
        third.insert("content", c3);
        b.handleEvent(third);
        QVERIFY(!b.declinedElsewhere());
    }

    // Planted-bug: no age check (the initial sync's old invites ring).
    // Planted-bug: no invitee check (a call for someone else rings).
    void staleOrForeignInvitesStayQuiet()
    {
        Voip b;
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        QVariantMap content{ { "call_id", "c1" }, { "party_id", "pa" }, { "version", "1" }, { "lifetime", 60000 },
                             { "offer", QVariantMap{ { "type", "offer" }, { "sdp", "v=0" } } } };
        b.handleEvent({ { "type", "m.call.invite" }, { "sender", "@a:example.org" }, { "age_ms", 60000 }, { "content", content } });
        QCOMPARE(b.state(), QStringLiteral("idle"));
        content.insert("invitee", "@c:example.org");
        b.handleEvent({ { "type", "m.call.invite" }, { "sender", "@a:example.org" }, { "age_ms", 0 }, { "content", content } });
        QCOMPARE(b.state(), QStringLiteral("idle"));
    }

    // A ring in the stand-in goes to the app with the handover file, with
    // the caller's candidates that came while it rang (the app's sync
    // starts after them).
    // Planted-bug: the app takes an expired ring (it rings for nothing).
    // Planted-bug: ringing() leaves the queued candidates out.
    void aRingingCallIsHandedOver()
    {
        Voip standIn;
        standIn.setOwnUserId(QStringLiteral("@b:example.org"));
        standIn.handleEvent({ { "type", "m.call.invite" }, { "room_id", "!dm" }, { "sender", "@a:example.org" }, { "own", false },
                              { "age_ms", 1000 }, { "sender_name", "A" }, { "is_dm", true },
                              { "content", QVariantMap{ { "call_id", "c1" }, { "party_id", "pa" }, { "version", "1" },
                                                        { "lifetime", 60000 },
                                                        { "offer", QVariantMap{ { "type", "offer" }, { "sdp", "v=0" } } } } } });
        standIn.handleEvent({ { "type", "m.call.candidates" }, { "room_id", "!dm" }, { "sender", "@a:example.org" }, { "own", false },
                              { "content", QVariantMap{ { "call_id", "c1" }, { "party_id", "pa" },
                                                        { "candidates", QVariantList{
                                                              QVariantMap{ { "candidate", "candidate:1 1 UDP 2015 198.51.100.9 40000 typ host" },
                                                                           { "sdpMid", "0" }, { "sdpMLineIndex", 0 }, { "usernameFragment", "u" } } } } } } });
        const QVariantMap invite = standIn.ringing();
        QCOMPARE(invite.value("call_id").toString(), QStringLiteral("c1"));
        const QVariantList handed = invite.value("candidates").toList();
        QCOMPARE(handed.size(), 1);
        // only what the handover file may hold
        QCOMPARE(handed.first().toMap().keys(), (QStringList{ "candidate", "sdpMLineIndex", "sdpMid" }));
        QVERIFY(invite.value("expires_at").toLongLong() > QDateTime::currentMSecsSinceEpoch() + 50000);

        Voip app;
        app.takeRinging(invite);
        QCOMPARE(app.state(), QStringLiteral("incoming"));
        QCOMPARE(app.peerName(), QStringLiteral("A"));
        QCOMPARE(app.roomId(), QStringLiteral("!dm"));
        QCOMPARE(app.status().value("remote_queued").toInt(), 1);
        // still bound to the caller after the handover
        // Planted-bug: takeRinging leaves the peer unbound
        app.handleEvent({ { "type", "m.call.hangup" }, { "room_id", "!dm" }, { "sender", "@c:example.org" }, { "own", false },
                          { "content", QVariantMap{ { "call_id", "c1" }, { "version", "1" } } } });
        QCOMPARE(app.state(), QStringLiteral("incoming"));

        // declined on the notification while the app was starting: the
        // caller gets the reject, nothing rings here
        // Planted-bug: takeRinging ignores "decline" (it rings after the No)
        Voip declined;
        QSignalSpy sent(&declined, &Voip::command);
        QVariantMap no = invite;
        no.insert("decline", true);
        declined.takeRinging(no);
        QCOMPARE(declined.state(), QStringLiteral("idle"));
        QCOMPARE(sent.count(), 1);
        QCOMPARE(sent.first().first().toMap().value("type").toString(), QStringLiteral("m.call.reject"));
        QCOMPARE(sent.first().first().toMap().value("content").toMap().value("call_id").toString(), QStringLiteral("c1"));

        Voip late;
        QVariantMap old = invite;
        old.insert("expires_at", QDateTime::currentMSecsSinceEpoch() - 1);
        late.takeRinging(old);
        QCOMPARE(late.state(), QStringLiteral("idle"));
        QVERIFY(Voip().ringing().isEmpty());
    }

    static QVariantMap invite(const char *callId, qint64 lifetime, bool dm, const char *invitee = nullptr,
                              const char *sender = "@a:example.org")
    {
        QVariantMap content{ { "call_id", callId }, { "party_id", "pa" }, { "version", "1" }, { "lifetime", lifetime },
                             { "offer", QVariantMap{ { "type", "offer" }, { "sdp", "v=0" } } } };
        if (invitee)
            content.insert("invitee", invitee);
        return { { "type", "m.call.invite" }, { "room_id", "!r" }, { "sender", sender }, { "own", false },
                 { "age_ms", 0 }, { "is_dm", dm }, { "ring", true }, { "content", content } };
    }

    // Planted-bug: no direct-chat check (anyone in a big room rings
    // everyone). Planted-bug: no cap on the sender's lifetime.
    void whoMayRingAndForHowLong()
    {
        Voip b;
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        b.handleEvent(invite("c1", 60000, false));
        QCOMPARE(b.state(), QStringLiteral("idle"));
        b.handleEvent(invite("c2", 60000, false, "@b:example.org"));
        QCOMPARE(b.state(), QStringLiteral("incoming"));
        Voip d;
        d.setOwnUserId(QStringLiteral("@b:example.org"));
        d.handleEvent(invite("c3", 9000000000000LL, true));
        QCOMPARE(d.state(), QStringLiteral("incoming"));
        // the ring is what is left of the invite's lifetime (the C2 rang a
        // flat minute for an invite that came 28 s old, and its answer at
        // 46 s came after the caller had given up)
        // Planted-bug: incoming carries the whole lifetime, not lifetime - age
        Voip e;
        e.setOwnUserId(QStringLiteral("@b:example.org"));
        QSignalSpy rings(&e, &Voip::incoming);
        QVariantMap old = invite("c4", 60000, true);
        old.insert("age_ms", 28000);
        e.handleEvent(old);
        QCOMPARE(rings.count(), 1);
        QCOMPARE(rings.at(0).at(3).toInt(), 32000);
        // the cap is 2 min; Qt's coarse timers may report up to 5 % more
        // (an exact <= 120000 failed now and then); uncapped it is years
        QVERIFY(d.ringing().value("expires_at").toLongLong() < QDateTime::currentMSecsSinceEpoch() + 130000);
    }

    // A call rings only where the room's "Ring me in this room" is on (the
    // core's `ring`; 0.8.5, before it rooms of two, audit 0.8.4 NET-4):
    // addressed to us in a room where it is off it is still answerable, but
    // quiet (its notification only), and stays quiet across the handover.
    // An event without `ring` is quiet.
    // Planted-bug: the ring check dropped (a group rings the phone).
    // Planted-bug: ringing() or takeRinging() leaves "quiet" out.
    void ringsOnlyWhereTheRoomRings()
    {
        Voip two;
        two.setOwnUserId(QStringLiteral("@b:example.org"));
        QVariantMap on = invite("c1", 60000, false, "@b:example.org");
        two.handleEvent(on);
        QCOMPARE(two.state(), QStringLiteral("incoming"));
        QVERIFY(!two.quiet());
        QVERIFY(!two.ringing().value("quiet").toBool());

        Voip group;
        group.setOwnUserId(QStringLiteral("@b:example.org"));
        QSignalSpy rings(&group, &Voip::incoming);
        QVariantMap off = invite("c2", 60000, false, "@b:example.org");
        off.insert("ring", false);
        group.handleEvent(off);
        QCOMPARE(group.state(), QStringLiteral("incoming"));
        QCOMPARE(rings.count(), 1);
        QVERIFY(group.quiet());
        // a direct chat whose switch is off is quiet too
        Voip dm;
        dm.setOwnUserId(QStringLiteral("@b:example.org"));
        QVariantMap dmOff = invite("c3", 60000, true);
        dmOff.insert("ring", false);
        dm.handleEvent(dmOff);
        QCOMPARE(dm.state(), QStringLiteral("incoming"));
        QVERIFY(dm.quiet());
        // no answer from the core: quiet
        Voip unknown;
        unknown.setOwnUserId(QStringLiteral("@b:example.org"));
        QVariantMap none = invite("c4", 60000, true);
        none.remove("ring");
        unknown.handleEvent(none);
        QCOMPARE(unknown.state(), QStringLiteral("incoming"));
        QVERIFY(unknown.quiet());

        // a call that rings takes the line from a quiet one, which hears busy
        // Planted-bug: a quiet ring keeps the line (a real caller gets user_busy)
        Voip line;
        line.setOwnUserId(QStringLiteral("@b:example.org"));
        QSignalSpy sent(&line, &Voip::command);
        QVariantMap quietOne = invite("q1", 60000, false, "@b:example.org");
        quietOne.insert("ring", false);
        line.handleEvent(quietOne);
        QVERIFY(line.quiet());
        QVariantMap loud = invite("l1", 60000, true);
        loud.insert("room_id", "!dm");
        line.handleEvent(loud);
        QCOMPARE(line.state(), QStringLiteral("incoming"));
        QCOMPARE(line.roomId(), QStringLiteral("!dm"));
        QVERIFY(!line.quiet());
        QCOMPARE(sent.count(), 1);
        const QVariantMap busy = sent.first().first().toMap();
        QCOMPARE(busy.value("room_id").toString(), QStringLiteral("!r"));
        QCOMPARE(busy.value("content").toMap().value("call_id").toString(), QStringLiteral("q1"));
        QCOMPARE(busy.value("content").toMap().value("reason").toString(), QStringLiteral("user_busy"));
        // a quiet one while one rings: busy, as before
        QVariantMap quietTwo = invite("q2", 60000, false, "@b:example.org");
        quietTwo.insert("ring", false);
        line.handleEvent(quietTwo);
        QCOMPARE(line.roomId(), QStringLiteral("!dm"));

        const QVariantMap handed = group.ringing();
        QVERIFY(handed.value("quiet").toBool());
        Voip app;
        app.takeRinging(handed);
        QCOMPARE(app.state(), QStringLiteral("incoming"));
        QVERIFY(app.quiet());
        // the call ends: the next one starts loud again
        app.reject();
        QVERIFY(!app.quiet());
    }

    // Planted-bug: an invite while busy is dropped silently (the caller
    // rings on).
    void busyAnswersBusy()
    {
        Voip b;
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        QSignalSpy sent(&b, &Voip::command);
        b.handleEvent(invite("c1", 60000, true));
        b.handleEvent(invite("c2", 60000, true, nullptr, "@c:example.org"));
        QCOMPARE(b.state(), QStringLiteral("incoming"));
        QCOMPARE(sent.count(), 1);
        const QVariantMap cmd = sent.at(0).at(0).toMap();
        QCOMPARE(cmd.value("type").toString(), QStringLiteral("m.call.hangup"));
        QCOMPARE(cmd.value("content").toMap().value("call_id").toString(), QStringLiteral("c2"));
        QCOMPARE(cmd.value("content").toMap().value("reason").toString(), QStringLiteral("user_busy"));
    }

    // A classic invite while a native call runs (review 5): busy, and the
    // classic side stays idle. Planted-bug: setOtherCall ignored (it rang
    // over the native call).
    void busyDuringANativeCall()
    {
        Voip b;
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        QSignalSpy sent(&b, &Voip::command);
        b.setOtherCall(true);
        b.handleEvent(invite("c1", 60000, true));
        QCOMPARE(b.state(), QStringLiteral("idle"));
        QCOMPARE(sent.count(), 1);
        const QVariantMap cmd = sent.at(0).at(0).toMap();
        QCOMPARE(cmd.value("type").toString(), QStringLiteral("m.call.hangup"));
        QCOMPARE(cmd.value("content").toMap().value("call_id").toString(), QStringLiteral("c1"));
        QCOMPARE(cmd.value("content").toMap().value("reason").toString(), QStringLiteral("user_busy"));
        // the native call over: it rings again
        b.setOtherCall(false);
        b.handleEvent(invite("c2", 60000, true));
        QCOMPARE(b.state(), QStringLiteral("incoming"));
    }

    // Planted-bug: no sender check (a third person in the room who saw
    // the call's id hangs it up).
    void othersInTheRoomCannotEndIt()
    {
        Voip b;
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        b.handleEvent(invite("c1", 60000, true));
        b.handleEvent({ { "type", "m.call.hangup" }, { "room_id", "!r" }, { "sender", "@c:example.org" }, { "own", false },
                        { "content", QVariantMap{ { "call_id", "c1" }, { "version", "1" } } } });
        QCOMPARE(b.state(), QStringLiteral("incoming"));
        b.handleEvent({ { "type", "m.call.hangup" }, { "room_id", "!r" }, { "sender", "@a:example.org" }, { "own", false },
                        { "content", QVariantMap{ { "call_id", "c1" }, { "party_id", "pa" }, { "version", "1" } } } });
        QCOMPARE(b.state(), QStringLiteral("idle"));
    }

    // Planted-bug: sendFailed() does nothing (an answer that could not be
    // sent stayed on "Connecting…" for good).
    void aCallThatCannotBeSentEnds()
    {
        Voip b;
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        b.handleEvent(invite("c1", 60000, true));
        b.answer();
        QCOMPARE(b.state(), QStringLiteral("connecting"));
        b.sendFailed();
        QCOMPARE(b.state(), QStringLiteral("idle"));
        QCOMPARE(b.endReason(), QStringLiteral("send_failed"));
    }

    // Planted-bug: setMuted does not reach the microphone's volume (the
    // far end hears on). Planted-bug: unmuting leaves it muted.
    void muteSilencesTheFarEnd()
    {
        Wire w;
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() > -40, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(w.a.status().value("remote_level_db").toDouble() > -40, 10000);
        w.a.setMuted(true);
        QVERIFY(w.a.muted());
        // a's tone is gone at b (silence through Opus reads far below)
        QTRY_VERIFY2_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() < -70,
                                  qPrintable(w.b.status().value("remote_level_db").toString()), 5000);
        // and only a's microphone: b is still heard at a
        QVERIFY2(w.a.status().value("remote_level_db").toDouble() > -40, qPrintable(w.a.status().value("remote_level_db").toString()));
        w.a.setMuted(false);
        QTRY_VERIFY2_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() > -40,
                                  qPrintable(w.b.status().value("remote_level_db").toString()), 5000);
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
    }

    // Hold as matrix-js-sdk has it (MSC2746): the holder offers sendonly,
    // the far end answers recvonly and knows it is held; neither hears the
    // other meanwhile, and both again after. Planted-bug: the far end does
    // not see the hold (holdsUs not read in applyNegotiate). Planted-bug:
    // the directions not set back (the second offer still sendonly, the
    // far end stays held). (The holder's own player is muted too; here the
    // held side's muted microphone already silences it, so that part is
    // the phone's check.)
    void holdAndTakeBack()
    {
        Wire w;
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        // not before the call runs
        w.b.setHeld(true);
        QVERIFY(!w.b.held());
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("connected"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(w.a.status().value("remote_level_db").toDouble() > -40, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() > -40, 10000);
        w.a.setHeld(true);
        QVERIFY(w.a.held());
        QTRY_VERIFY_WITH_TIMEOUT(w.sent.contains(QStringLiteral("a:m.call.negotiate")), 5000);
        const QString offer = lastSent(w, QStringLiteral("a:m.call.negotiate")).value("description").toMap().value("sdp").toString();
        QCOMPARE(Voip::audioDirection(offer), QStringLiteral("sendonly"));
        QTRY_VERIFY_WITH_TIMEOUT(w.b.heldByPeer(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(w.sent.contains(QStringLiteral("b:m.call.negotiate")), 5000);
        const QString answer = lastSent(w, QStringLiteral("b:m.call.negotiate")).value("description").toMap().value("sdp").toString();
        QCOMPARE(Voip::audioDirection(answer), QStringLiteral("recvonly"));
        // silence both ways while held
        QTRY_VERIFY2_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() < -70,
                                  qPrintable(w.b.status().value("remote_level_db").toString()), 5000);
        QTRY_VERIFY2_WITH_TIMEOUT(w.a.status().value("remote_level_db").toDouble() < -70,
                                  qPrintable(w.a.status().value("remote_level_db").toString()), 5000);
        QCOMPARE(w.a.state(), QStringLiteral("connected"));
        QCOMPARE(w.b.state(), QStringLiteral("connected"));
        // taken back: both heard again, b no longer held, a's mute untouched
        QTRY_VERIFY_WITH_TIMEOUT(!w.a.negotiating(), 5000);
        const int offers = w.sent.count(QStringLiteral("a:m.call.negotiate"));
        w.a.setHeld(false);
        QVERIFY(!w.a.held());
        QVERIFY(!w.a.muted());
        QTRY_VERIFY_WITH_TIMEOUT(w.sent.count(QStringLiteral("a:m.call.negotiate")) > offers, 5000);
        QCOMPARE(Voip::audioDirection(lastSent(w, QStringLiteral("a:m.call.negotiate")).value("description").toMap().value("sdp").toString()),
                 QStringLiteral("sendrecv"));
        QTRY_VERIFY_WITH_TIMEOUT(!w.b.heldByPeer(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(Voip::audioDirection(lastSent(w, QStringLiteral("b:m.call.negotiate")).value("description").toMap().value("sdp").toString()),
                                  QStringLiteral("sendrecv"), 5000);
        QTRY_VERIFY2_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() > -40,
                                  qPrintable(w.b.status().value("remote_level_db").toString()), 8000);
        QTRY_VERIFY2_WITH_TIMEOUT(w.a.status().value("remote_level_db").toDouble() > -40,
                                  qPrintable(w.a.status().value("remote_level_db").toString()), 15000);
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
        QVERIFY(!w.b.heldByPeer());
        QVERIFY(!w.a.held());
    }

    // The callee holds (the impolite side's offer): the caller sees it; and
    // a camera asked for while holding stays off (the hold's camera part
    // is not built, and the page's hold button must stay reachable).
    // Planted-bug: setCamera without the m_held guard.
    void theCalleeHolds()
    {
        Wire w;
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("connected"), 15000);
        w.b.setHeld(true);
        QTRY_VERIFY_WITH_TIMEOUT(w.a.heldByPeer(), 5000);
        QTRY_VERIFY2_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() < -70,
                                  qPrintable(w.b.status().value("remote_level_db").toString()), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!w.b.negotiating(), 5000);
        w.b.setCamera(true);
        QVERIFY(!w.b.camera());
        w.b.setHeld(false);
        QTRY_VERIFY_WITH_TIMEOUT(!w.a.heldByPeer(), 5000);
        QTRY_VERIFY2_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() > -40,
                                  qPrintable(w.b.status().value("remote_level_db").toString()), 8000);
        w.b.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("idle"), 3000);
    }

    // The dial pad (RFC 4733): an offer with telephone-event, answered
    // with it, and a key arrives at the far end as its packets.
    // Planted-bug: the answerer leaves telephone-event out (no dial pad).
    // Planted-bug: no packets (the key's event not sent to rtpdtmfsrc).
    void keysReachTheFarEnd()
    {
        Wire w;
        w.a.setOfferDtmf(true);
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        const QString offer = lastSent(w, QStringLiteral("a:m.call.invite")).value("offer").toMap().value("sdp").toString();
        QVERIFY2(Voip::telephoneEventPt(offer) > 0, qPrintable(offer));
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("connected"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(w.a.status().value("remote_level_db").toDouble() > -40, 10000);
        const QString answer = lastSent(w, QStringLiteral("b:m.call.answer")).value("answer").toMap().value("sdp").toString();
        QVERIFY2(Voip::telephoneEventPt(answer) > 0, qPrintable(answer));
        QVERIFY(w.a.canDial());
        QVERIFY(w.b.canDial());
        w.a.dial(QStringLiteral("5"));
        QTest::qWait(400);
        w.a.dial(QStringLiteral("#"));
        QTRY_VERIFY_WITH_TIMEOUT(w.b.status().value("dtmf_in").toInt() > 0, 5000);
        // the call's sound goes on after the keys
        QTRY_VERIFY_WITH_TIMEOUT(w.b.status().value("remote_level_db").toDouble() > -40, 5000);
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
        QCOMPARE(Voip::dtmfEvent(QLatin1Char('#')), 11);
        QCOMPARE(Voip::dtmfEvent(QLatin1Char('x')), -1);
    }

    // Rustrx offers telephone-event on every call it places, unasked (as
    // Element does), so two Rustrx phones get the dial pad; the answer
    // takes it. Planted-bug: m_offerDtmf false by default (the 0.9.2 state).
    void offersKeysByDefault()
    {
        Wire w;
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        const QString offer = lastSent(w, QStringLiteral("a:m.call.invite")).value("offer").toMap().value("sdp").toString();
        QVERIFY2(Voip::telephoneEventPt(offer) == 101, qPrintable(offer));
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("connected"), 15000);
        QVERIFY(w.a.canDial());
        QVERIFY(w.b.canDial());
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
    }

    // A far end without telephone-event: no dial pad, and our answers add
    // none, a renegotiation's either (we offered it, the far end's own
    // offer later has none). Planted-bug: the answer munged regardless
    // of the far end's offer (m_remoteDtmf not checked).
    void noKeysWhereTheFarEndHasNone()
    {
        Wire w;
        w.a.setOfferDtmf(false);
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("connected"), 15000);
        const QString answer = lastSent(w, QStringLiteral("b:m.call.answer")).value("answer").toMap().value("sdp").toString();
        QCOMPARE(Voip::telephoneEventPt(answer), -1);
        QVERIFY(!w.a.canDial());
        QVERIFY(!w.b.canDial());
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
        // the other way: a offers it, b (without) holds, a answers b's offer
        Wire v;
        v.a.setOfferDtmf(true);
        v.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(v.b.state(), QStringLiteral("incoming"), 5000);
        v.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(v.a.state(), QStringLiteral("connected"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(v.b.state(), QStringLiteral("connected"), 15000);
        QVERIFY(v.b.canDial());
        v.b.setOfferDtmf(false);
        v.b.setHeld(true);
        QTRY_VERIFY_WITH_TIMEOUT(v.sent.contains(QStringLiteral("a:m.call.negotiate")), 5000);
        const QString renegotiated = lastSent(v, QStringLiteral("a:m.call.negotiate")).value("description").toMap().value("sdp").toString();
        const QString bOffer = lastSent(v, QStringLiteral("b:m.call.negotiate")).value("description").toMap().value("sdp").toString();
        // b's own offer keeps what the call agreed (webrtcbin's own), so a
        // may answer with it; an answer never names one the offer lacks
        QVERIFY(Voip::telephoneEventPt(renegotiated) < 0 || Voip::telephoneEventPt(bOffer) > 0);
        v.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(v.b.state(), QStringLiteral("idle"), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
    }

    // A browser's offer has telephone-event at 8 and 48 kHz: the 48 kHz
    // one is ours. Planted-bug: the first telephone-event taken (8 kHz,
    // the keys' timing off by six).
    void theTelephoneEventAt48k()
    {
        const QString sdp = QStringLiteral("v=0\r\nm=audio 9 UDP/TLS/RTP/SAVPF 111 126 110\r\na=rtpmap:111 opus/48000/2\r\n"
                                           "a=rtpmap:126 telephone-event/8000\r\na=rtpmap:110 telephone-event/48000\r\n");
        QCOMPARE(Voip::telephoneEventPt(sdp), 110);
        QCOMPARE(Voip::telephoneEventPt(QStringLiteral("v=0\r\nm=audio 9 RTP 111\r\na=rtpmap:111 opus/48000/2\r\n")), -1);
        const QString added = Voip::withTelephoneEvent(QStringLiteral("v=0\r\nm=audio 9 RTP 111\r\na=rtpmap:111 opus/48000/2\r\na=fmtp:111 x\r\n"), 101);
        QCOMPARE(Voip::telephoneEventPt(added), 101);
        QVERIFY(added.contains(QStringLiteral("m=audio 9 RTP 111 101\r\n")));
        QCOMPARE(Voip::withTelephoneEvent(sdp, 101), sdp);
    }

    // Planted-bug: a direction line of another m-line read for audio;
    // an m-line without one read as on hold.
    void audioDirections()
    {
        const QString head = QStringLiteral("v=0\r\no=- 1 1 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n");
        QCOMPARE(Voip::audioDirection(head + "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=sendonly\r\n"), QStringLiteral("sendonly"));
        QCOMPARE(Voip::audioDirection(head + "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=rtpmap:111 OPUS/48000/2\r\n"), QStringLiteral("sendrecv"));
        QCOMPARE(Voip::audioDirection(head + "m=video 9 UDP/TLS/RTP/SAVPF 96\r\na=inactive\r\nm=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=sendrecv\r\n"),
                 QStringLiteral("sendrecv"));
        QVERIFY(Voip::holdsUs(head + "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=inactive\r\n"));
        QVERIFY(Voip::holdsUs(head + "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=sendonly\r\n"));
        QVERIFY(!Voip::holdsUs(head + "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=recvonly\r\n"));
        QVERIFY(!Voip::holdsUs(head + "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"));
    }

    // Planted-bug: the test tone outlives the call (a later real call
    // sent 440 Hz and played nothing). Planted-bug: echo cancelling stays
    // off after a test turned it off. Planted-bug: the loudspeaker stays
    // on after the call (the next call starts there, and CallRoute is not
    // told). Planted-bug: mute stays on after the call.
    void eachCallStartsAfresh()
    {
        Voip b;
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        QSignalSpy speaker(&b, &Voip::speakerChanged);
        b.setTestTone(true);
        b.setEchoCancelling(false);
        QCOMPARE(b.status().value("test_tone").toBool(), true);
        QCOMPARE(b.status().value("aec").toBool(), false);
        b.handleEvent(invite("c1", 60000, true));
        b.answer();
        b.setSpeaker(true);
        b.setMuted(true);
        QCOMPARE(b.state(), QStringLiteral("connecting"));
        b.hangup();
        QCOMPARE(b.state(), QStringLiteral("idle"));
        QCOMPARE(b.status().value("test_tone").toBool(), false);
        QCOMPARE(b.status().value("aec").toBool(), true);
        QCOMPARE(b.speaker(), false);
        QCOMPARE(b.muted(), false);
        QCOMPARE(speaker.count(), 2);
        QCOMPARE(speaker.last().at(0).toBool(), false);
        // the same when the other side ends it
        b.setSpeaker(true);   // between calls: only the setting
        b.setTestTone(true);
        b.handleEvent(invite("c2", 60000, true));
        b.answer();
        b.handleEvent({ { "type", "m.call.hangup" }, { "room_id", "!r" }, { "sender", "@a:example.org" }, { "own", false },
                        { "content", QVariantMap{ { "call_id", "c2" }, { "party_id", "pa" }, { "version", "1" } } } });
        QCOMPARE(b.state(), QStringLiteral("idle"));
        QCOMPARE(b.status().value("test_tone").toBool(), false);
        QCOMPARE(b.speaker(), false);
        QCOMPARE(speaker.last().at(0).toBool(), false);
    }

    // Planted-bug: the far end's queue not capped (after a burst from the
    // network the echo lies beyond what the canceller learns).
    // Planted-bug: the cap keeps the oldest part instead of the newest.
    void theFarEndWaitsAt120msAtMost()
    {
        QCOMPARE(AecFrames::frameBytes(), 320);       // 10 ms at 16 kHz, 16 bit
        QCOMPARE(AecFrames::farQueueBytes(), 3840);   // 120 ms
        QByteArray burst;
        for (int i = 0; i < 5000; ++i)
            burst.append(char(i % 251));
        QByteArray far;
        AecFrames::queueFar(far, burst.left(1000), AecFrames::farQueueBytes());
        QCOMPARE(far, burst.left(1000));
        AecFrames::queueFar(far, burst.mid(1000), AecFrames::farQueueBytes());
        QCOMPARE(far.size(), 3840);
        QCOMPARE(far, burst.right(3840));
        AecFrames::queueFar(far, QByteArray(100, 'x'), AecFrames::farQueueBytes());
        QCOMPARE(far.size(), 3840);
        QVERIFY(far.endsWith(QByteArray(100, 'x')));
    }

    // Planted-bug: a far frame used twice (not taken off the queue).
    // Planted-bug: the microphone waits for the far end (no silence when
    // none came: the call's own voice stalls). Planted-bug: a part frame
    // of the microphone dropped.
    void eachMicrophoneFrameTakesOneFarFrame()
    {
        const int n = AecFrames::frameBytes();
        QList<QPair<char, char>> seen;   // each frame: the microphone's first byte, the far end's
        bool farSilent = true;
        const auto process = [&](const char *mic, const char *far, char *out) {
            seen << qMakePair(mic[0], far[0]);
            if (far[0] == 0)
                farSilent = farSilent && QByteArray(far, n) == QByteArray(n, '\0');
            for (int i = 0; i < n; ++i)
                out[i] = mic[i];
        };
        QByteArray mic = QByteArray(n, 'a') + QByteArray(n, 'b') + QByteArray(n / 2, 'c');
        QByteArray far = QByteArray(n, '1') + QByteArray(100, '2');
        QByteArray out = AecFrames::pair(mic, far, n, process);
        QCOMPARE(seen, (QList<QPair<char, char>>{ qMakePair('a', '1'), qMakePair('b', '\0') }));
        QVERIFY(farSilent);
        QCOMPARE(out, QByteArray(n, 'a') + QByteArray(n, 'b'));
        QCOMPARE(mic, QByteArray(n / 2, 'c'));   // waits for the rest of its frame
        QCOMPARE(far, QByteArray(100, '2'));     // a part frame of the far end waits too
        mic += QByteArray(n / 2, 'c');
        far += QByteArray(n - 100, '2') + QByteArray(n, '3');
        seen.clear();
        out = AecFrames::pair(mic, far, n, process);
        QCOMPARE(seen, (QList<QPair<char, char>>{ qMakePair('c', '2') }));
        QCOMPARE(out, QByteArray(n, 'c'));
        QVERIFY(mic.isEmpty());
        QCOMPARE(far, QByteArray(n, '3'));
    }

    // The canceller's output keeps the capture's time: counted on in
    // samples whatever the thread's timing, a part frame carried over, and
    // only a real gap (a frame or more missing) starts the count again.
    // Planted-bug: the count follows every buffer's time (jitter goes
    // through). Planted-bug: the part frame left out of the count (each
    // frame 5 ms early). Planted-bug: a gap not marked.
    void cleanFramesKeepTheCaptureTime()
    {
        const qint64 ms = 1000000;
        const int n = AecFrames::frameBytes();   // 10 ms
        const auto none = [](const char *mic, const char *, char *out) { memcpy(out, mic, size_t(AecFrames::frameBytes())); };
        AecFrames::Clock c;
        QByteArray mic, far;
        // 15 ms at 1000 ms: one frame out, stamped 1000, 5 ms wait
        QVERIFY(!c.captured(1000 * ms, n * 3 / 2, mic));
        mic += QByteArray(n * 3 / 2, 'a');
        QByteArray out = AecFrames::pair(mic, far, n, none);
        QCOMPARE(out.size(), n);
        QCOMPARE(c.ptsOf(out, mic), 1000 * ms);
        QVERIFY(!c.discont);
        // the next 15 ms, handed over 6 ms late (the thread): 1010, 1020
        QVERIFY(!c.captured(1021 * ms, n * 3 / 2, mic));
        mic += QByteArray(n * 3 / 2, 'b');
        out = AecFrames::pair(mic, far, n, none);
        QCOMPARE(out.size(), 2 * n);
        QCOMPARE(c.ptsOf(out, mic), 1010 * ms);
        QVERIFY(mic.isEmpty());
        // and one stamped early by the same (never back in time)
        QVERIFY(!c.captured(1025 * ms, n, mic));
        mic += QByteArray(n, 'c');
        out = AecFrames::pair(mic, far, n, none);
        QCOMPARE(c.ptsOf(out, mic), 1030 * ms);
        // 5 ms, then 30 ms missing: the part frame goes, the count starts
        // at the new buffer, and it is marked
        QVERIFY(!c.captured(1040 * ms, n / 2, mic));
        mic += QByteArray(n / 2, 'd');
        out = AecFrames::pair(mic, far, n, none);
        QVERIFY(out.isEmpty());
        QVERIFY(c.captured(1075 * ms, n, mic));
        QVERIFY(mic.isEmpty());
        mic += QByteArray(n, 'e');
        out = AecFrames::pair(mic, far, n, none);
        QCOMPARE(out, QByteArray(n, 'e'));
        QCOMPARE(c.ptsOf(out, mic), 1075 * ms);
        QVERIFY(c.discont);
        // no time at all: counted on
        c.discont = false;
        QVERIFY(!c.captured(-1, n, mic));
        mic += QByteArray(n, 'f');
        out = AecFrames::pair(mic, far, n, none);
        QCOMPARE(c.ptsOf(out, mic), 1085 * ms);
        QVERIFY(!c.discont);
    }

    // NET-5: before the answer, only the person called counts.
    // Planted-bug: place() leaves the peer open (a third member's hangup,
    // reject or candidates for the ringing call are taken).
    void othersCannotEndACallBeforeTheAnswer()
    {
        Voip a;
        a.setOwnUserId(QStringLiteral("@a:example.org"));
        a.place(QStringLiteral("!r"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QCOMPARE(a.state(), QStringLiteral("outgoing"));
        const QString callId = a.status().value("call_id").toString();
        auto ev = [&callId](const char *type, const char *sender, QVariantMap extra = QVariantMap()) {
            extra.insert("call_id", callId);
            extra.insert("party_id", "pc");
            extra.insert("version", "1");
            return QVariantMap{ { "type", type }, { "room_id", "!r" }, { "sender", sender }, { "own", false },
                                { "content", extra } };
        };
        const QVariantList one{ QVariantMap{ { "candidate", "candidate:1 1 UDP 2015 198.51.100.9 40000 typ host" },
                                             { "sdpMLineIndex", 0 } } };
        a.handleEvent(ev("m.call.candidates", "@c:example.org", { { "candidates", one } }));
        QCOMPARE(a.status().value("remote_queued").toInt(), 0);
        a.handleEvent(ev("m.call.reject", "@c:example.org"));
        QCOMPARE(a.state(), QStringLiteral("outgoing"));
        a.handleEvent(ev("m.call.hangup", "@c:example.org"));
        QCOMPARE(a.state(), QStringLiteral("outgoing"));
        // the invitee's own still count
        a.handleEvent(ev("m.call.candidates", "@b:example.org", { { "candidates", one } }));
        QCOMPARE(a.status().value("remote_queued").toInt(), 1);
        a.handleEvent(ev("m.call.reject", "@b:example.org"));
        QCOMPARE(a.state(), QStringLiteral("idle"));
        QCOMPARE(a.endReason(), QStringLiteral("rejected"));
    }

    // NET-9. Planted-bug: no cap on the queued candidates.
    void remoteCandidatesAreCapped()
    {
        Voip b;
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        b.handleEvent(invite("c1", 60000, true));
        QVariantList many;
        for (int i = 0; i < Voip::kMaxRemoteCandidates + 100; ++i)
            many << QVariantMap{ { "candidate", QStringLiteral("candidate:%1 1 UDP 2015 198.51.100.9 %2 typ host").arg(i).arg(40000 + i) },
                                 { "sdpMLineIndex", 0 } };
        b.handleEvent({ { "type", "m.call.candidates" }, { "room_id", "!r" }, { "sender", "@a:example.org" }, { "own", false },
                        { "content", QVariantMap{ { "call_id", "c1" }, { "party_id", "pa" }, { "candidates", many } } } });
        QCOMPARE(b.status().value("remote_queued").toInt(), Voip::kMaxRemoteCandidates);
        b.hangup();
    }

    // NET-9. Planted-bug: no size check on the far end's SDP (a huge one
    // goes to the parser and on).
    void aHugeRemoteSdpEndsTheCall()
    {
        Voip b;
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        // the tone, not the microphone: the pipeline must play for the
        // SDP to be looked at, with or without a sound server (CI has none)
        b.setTestTone(true);
        QVariantMap inv = invite("c1", 60000, true);
        QVariantMap content = inv.value("content").toMap();
        QString sdp = QStringLiteral("v=0\r\no=- 1 1 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n");
        while (sdp.size() <= Voip::kMaxRemoteSdp)
            sdp += QStringLiteral("a=x-padding:0123456789012345678901234567890123456789\r\n");
        content.insert("offer", QVariantMap{ { "type", "offer" }, { "sdp", sdp } });
        inv.insert("content", content);
        b.handleEvent(inv);
        QCOMPARE(b.state(), QStringLiteral("incoming"));
        b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(b.state(), QStringLiteral("idle"), 5000);
        QCOMPARE(b.endReason(), QStringLiteral("ice_failed"));
    }

    // Planted-bug: with no word about TURN in time, an answered call whose
    // pipeline does not play stays "connecting" for good.
    void aPipelineThatDoesNotPlayEndsTheCall()
    {
        // pulsesrc cannot reach a sound server here, on any host
        qputenv("PULSE_SERVER", "unix:/nonexistent/rustrx-test");
        struct Unset { ~Unset() { qunsetenv("PULSE_SERVER"); } } unset;
        Voip b;
        b.setOwnUserId(QStringLiteral("@b:example.org"));
        b.handleEvent(invite("c1", 60000, true));
        b.answer();
        QCOMPARE(b.state(), QStringLiteral("connecting"));
        QTRY_COMPARE_WITH_TIMEOUT(b.state(), QStringLiteral("idle"), Keys::kVoipTurnWaitMs + 5000);
        QCOMPARE(b.endReason(), QStringLiteral("user_media_failed"));
    }

    // NET-9: only an RTP Opus audio pad gets the player.
    // Planted-bug: isFarAudio takes any caps.
    void onlyOpusAudioIsPlayed()
    {
        gst_init(nullptr, nullptr);
        auto takes = [](const char *text) {
            GstCaps *caps = gst_caps_from_string(text);
            const bool ok = Voip::isFarAudio(caps);
            gst_caps_unref(caps);
            return ok;
        };
        QVERIFY(takes("application/x-rtp, media=(string)audio, encoding-name=(string)OPUS, clock-rate=(int)48000"));
        QVERIFY(takes("application/x-rtp, media=(string)audio, encoding-name=(string)opus"));
        QVERIFY(!takes("application/x-rtp, media=(string)video, encoding-name=(string)VP8"));
        QVERIFY(!takes("application/x-rtp, media=(string)audio, encoding-name=(string)PCMU"));
        QVERIFY(!takes("audio/x-opus"));
        QVERIFY(!Voip::isFarAudio(nullptr));
    }

    // NET-9, in a real call: a candidate for an m-line the description
    // does not have is dropped. Planted-bug: the index is taken as given.
    void candidatesForMissingMlinesAreDropped()
    {
        Wire w;
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        const QString callId = w.b.status().value("call_id").toString();
        const int before = w.b.status().value("remote_candidates").toInt();
        auto send = [&](int index) {
            const QVariantList c{ QVariantMap{ { "candidate", "candidate:9 1 UDP 2015 198.51.100.9 40009 typ host" },
                                               { "sdpMLineIndex", index } } };
            w.b.handleEvent({ { "type", "m.call.candidates" }, { "room_id", "!dm:example.org" }, { "sender", "@a:example.org" },
                              { "own", false }, { "content", QVariantMap{ { "call_id", callId }, { "candidates", c } } } });
        };
        send(7);
        QCOMPARE(w.b.status().value("remote_candidates").toInt(), before);
        send(0);
        QCOMPARE(w.b.status().value("remote_candidates").toInt(), before + 1);
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
    }

    // Planted-bug: the credentials go in unescaped (an "@" in the password
    // breaks the address).
    // Relay only: what goes out names no address of the phone's own.
    // The STUN server: the TURN host's; the public fallback only where the
    // server has no relay and the user allowed it; none with relay only.
    // Planted-bugs: the fallback whenever allowed (it learns the address
    // although the server's own would do); the fallback under relay only.
    void stunServerFallsBackOnlyWhenAllowed()
    {
        const QStringList turn{ QStringLiteral("turns:t.example.org:443?transport=tcp"),
                                QStringLiteral("turn:t.example.org:3478?transport=udp") };
        const QString fallback = QString::fromLatin1(Keys::kVoipFallbackStunUrl);
        QCOMPARE(Voip::stunServer(turn, false, true), QStringLiteral("stun://t.example.org:3478"));
        QCOMPARE(Voip::stunServer(turn, false, false), QStringLiteral("stun://t.example.org:3478"));
        QCOMPARE(Voip::stunServer({}, false, true), fallback);
        QCOMPARE(Voip::stunServer({}, false, false), QString());
        QCOMPARE(Voip::stunServer({}, true, true), QString());
        QCOMPARE(Voip::stunServer(turn, true, true), QString());
        QVERIFY(!Keys::kVoipFallbackStunDefault);
    }

    // Planted-bug: relayOnlySdp keeps every candidate line.
    void relayOnlyKeepsOnlyRelays()
    {
        QVERIFY(Voip::isRelayCandidate(QStringLiteral("candidate:1 1 UDP 5 203.0.113.7 50000 typ relay raddr 0.0.0.0 rport 0")));
        QVERIFY(!Voip::isRelayCandidate(QStringLiteral("candidate:2 1 UDP 2015 192.168.1.20 40000 typ host")));
        QVERIFY(!Voip::isRelayCandidate(QStringLiteral("candidate:3 1 UDP 1677 198.51.100.4 40000 typ srflx raddr 192.168.1.20 rport 40000")));
        const QString sdp = QStringLiteral("v=0\r\nm=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
                                           "a=candidate:2 1 UDP 2015 192.168.1.20 40000 typ host\r\n"
                                           "a=candidate:1 1 UDP 5 203.0.113.7 50000 typ relay raddr 0.0.0.0 rport 0\r\n"
                                           "a=mid:audio0\r\n");
        const QString out = Voip::relayOnlySdp(sdp);
        QVERIFY(!out.contains(QStringLiteral("192.168.1.20")));
        QVERIFY(out.contains(QStringLiteral("typ relay")));
        QVERIFY(out.contains(QStringLiteral("a=mid:audio0\r\n")));
        QCOMPARE(Voip::mids(out), QStringList{ QStringLiteral("audio0") });
    }

    // The stats line: the first at once, then every 30 s, and at once when
    // something went wrong. Planted-bug: log every 2 s again (due always);
    // ignore a moved trouble count.
    void theStatsLineIsSparse()
    {
        const qint64 first = QDateTime::currentMSecsSinceEpoch();
        QVERIFY(Voip::statsLineDue(first, false, false));
        QVERIFY(!Voip::statsLineDue(Keys::kVoipStatsMs, false, false));
        QVERIFY(!Voip::statsLineDue(Keys::kVoipStatsLogMs - 1, false, false));
        QVERIFY(Voip::statsLineDue(Keys::kVoipStatsLogMs, false, false));
        QVERIFY(Voip::statsLineDue(Keys::kVoipStatsMs, true, false));
        QVERIFY(Voip::statsLineDue(Keys::kVoipStatsMs, false, true));
    }

    // Planted-bug: the short player synced to the clock on the low-latency
    // output (it kept blocking there and the leaky queue dropped some 25
    // buffers a second). Planted-bug: the short unsynced player on the
    // policy's media output (the Jolla Phone's deep_buffer ran dry 154
    // times in 40 s). Planted-bug: a test's buffer ignored.
    void thePlayerFitsTheOutput()
    {
        const Voip::Player fast = Voip::playerFor(true, 0);
        QCOMPARE(fast.bufferUs, qint64(Keys::kVoipPlayBufferMs) * 1000);
        QVERIFY(!fast.sync);
        const Voip::Player policy = Voip::playerFor(false, 0);
        QCOMPARE(policy.bufferUs, qint64(200000));   // pulsesink's own, as before
        QVERIFY(policy.sync);
        QVERIFY(Keys::kVoipPlayBufferMs < Keys::kVoipPlayBufferPolicyMs);
        QCOMPARE(Voip::playerFor(true, 60).bufferUs, qint64(60000));
        // Planted-bug: the unsynced player's queue as long as the synced
        // one's (a stall's backlog, up to 200 ms, heard for the whole call)
        QVERIFY(fast.queueMs < Keys::kVoipQueueMs);
        QCOMPARE(policy.queueMs, Keys::kVoipQueueMs);
        QCOMPARE(Voip::playerFor(true, 0, 30).queueMs, 30);
        QVERIFY(!Voip::playerFor(true, 60).sync);
        QVERIFY(Voip::playerFor(false, 60).sync);
    }

    // The log names candidate types, never addresses.
    // Planted-bug: candidateType takes the token after the address.
    void candidateTypes()
    {
        QCOMPARE(Voip::candidateType(QStringLiteral("candidate:1 1 UDP 5 203.0.113.7 50000 typ relay raddr 0.0.0.0 rport 0")),
                 QStringLiteral("relay"));
        QCOMPARE(Voip::candidateType(QStringLiteral("a=candidate:2 1 UDP 2015 192.168.1.20 40000 typ host")), QStringLiteral("host"));
        QCOMPARE(Voip::candidateType(QStringLiteral("candidate:3 1 UDP 1677 198.51.100.4 40000 typ srflx raddr 192.168.1.20 rport 40000")),
                 QStringLiteral("srflx"));
        QCOMPARE(Voip::candidateType(QStringLiteral("candidate:4 1 TCP 1 2001:db8::1 9 typ prflx tcptype active")), QStringLiteral("prflx"));
        QCOMPARE(Voip::candidateType(QStringLiteral("candidate:5 1 UDP 1 192.0.2.1 9")), QString());
        QCOMPARE(Voip::candidateType(QStringLiteral("candidate:6 1 UDP 1 192.0.2.1 9 typ")), QString());
        // the far end's own word is not logged
        QCOMPARE(Voip::candidateType(QStringLiteral("candidate:7 1 UDP 1 192.0.2.1 9 typ 198.51.100.9")), QString());
    }

    // the last content sent as `what` ("a:m.call.invite")
    static QVariantMap lastSent(const Wire &w, const QString &what)
    {
        for (int i = w.contents.size() - 1; i >= 0; --i)
            if (w.contents.at(i).value("_type").toString() == what)
                return w.contents.at(i);
        return QVariantMap();
    }
    static int frames(Voip &v) { return v.status().value("remote_frames").toInt(); }

    // 0.8.9: a video call, both cameras on (a moving test picture): the
    // invite offers video, both sides show the other's picture, and the
    // stream metadata names our stream as m.usermedia with the camera on.
    // Planted-bug: the far end's video pad goes to a fakesink (onPadAdded
    // as up to 0.8.8). Planted-bug: no metadata in the invite.
    // Planted-bug: answer() ignores its camera (no frames reach a).
    void aVideoCallCarriesPictureBothWays()
    {
        Wire w;
        w.a.setTestVideo(true);
        w.b.setTestVideo(true);
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"), true);
        QVERIFY(w.a.video());
        QVERIFY(w.a.camera());
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 30000);
        // the ring knows it is a video call
        QVERIFY(w.b.video());
        QVERIFY(!w.b.camera());
        const QVariantMap invite = lastSent(w, QStringLiteral("a:m.call.invite"));
        QVERIFY(invite.value("offer").toMap().value("sdp").toString().contains(QStringLiteral("m=video")));
        QVERIFY(invite.value("offer").toMap().value("sdp").toString().contains(QStringLiteral("VP8/90000")));
        QCOMPARE(Voip::metadataVideoMuted(invite), 0);
        const QVariantMap streams = invite.value("sdp_stream_metadata").toMap();
        QCOMPARE(streams.size(), 1);
        QCOMPARE(streams.first().toMap().value("purpose").toString(), QStringLiteral("m.usermedia"));
        QCOMPARE(invite.value("org.matrix.msc3077.sdp_stream_metadata").toMap(), streams);
        w.b.answer(true);
        QVERIFY(w.b.camera());
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 60000);
        QTRY_VERIFY_WITH_TIMEOUT(frames(w.a) > 10, 60000);
        QTRY_VERIFY_WITH_TIMEOUT(frames(w.b) > 10, 60000);
        QVERIFY(w.a.localFrames()->frames() > 0);
        // active until no frame came for kVoipVideoIdleMs: on a loaded
        // machine a gap that long happens, so waited for, not read once
        QTRY_VERIFY_WITH_TIMEOUT(w.a.remoteFrames()->active(), 30000);
        // the sound goes on beside it
        QTRY_VERIFY_WITH_TIMEOUT(w.a.status().value("remote_level_db").toDouble() > -40, 30000);
        QCOMPARE(Voip::metadataVideoMuted(lastSent(w, QStringLiteral("b:m.call.answer"))), 0);
        // every m-line of the invite and of the answer names its stream by
        // the metadata's key (the caps' SSRC; without it the answer, made
        // before the first buffer, had no a=ssrc lines and no metadata)
        for (const QString &what : { QStringLiteral("a:m.call.invite"), QStringLiteral("b:m.call.answer") }) {
            const QVariantMap c = lastSent(w, what);
            const QString key = c.value("sdp_stream_metadata").toMap().firstKey();
            QVERIFY2(!key.isEmpty(), qPrintable(what));
            const QString sdp = c.value(what.endsWith(QLatin1String("invite")) ? "offer" : "answer").toMap().value("sdp").toString();
            // a=msid and a=ssrc msid in both m-lines
            QCOMPARE(sdp.count(QStringLiteral("msid:") + key), 4);
            QCOMPARE(sdp.count(QStringLiteral("\r\na=msid:") + key), 2);
        }
        w.b.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("idle"), 30000);
        // nothing of the call is left for the next one
        QVERIFY(!w.a.video());
        QCOMPARE(frames(w.a), 0);
        QVERIFY(!w.a.remoteFrames()->active());
    }

    // An answer without our camera: the caller's picture still comes, ours
    // does not; the camera turned on afterwards is a renegotiation
    // (m.call.negotiate both ways) and then the caller sees us.
    // Planted-bug: no receiving transceiver for an answer without camera
    // (the answer refuses the video, b sees nothing).
    // Planted-bug: setCamera(true) without offerAgain() (no negotiate).
    // Planted-bug: the far end's negotiate offer ignored (no answer).
    // Planted-bug (shows on GStreamer 1.24, the CI runner's): the sender's
    // pad requested without its m-line (a third m-line that names no
    // stream, so the offer carries no metadata and the caller's "camera
    // off" never goes).
    void anAnswerWithoutCameraThenTheCameraOn()
    {
        Wire w;
        w.a.setTestVideo(true);
        w.b.setTestVideo(true);
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"), true);
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.answer(false);
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("connected"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(frames(w.b) > 10, 15000);
        QCOMPARE(Voip::metadataVideoMuted(lastSent(w, QStringLiteral("b:m.call.answer"))), 1);
        QTRY_VERIFY_WITH_TIMEOUT(w.a.remoteVideoMuted(), 3000);
        QTest::qWait(1500);
        QCOMPARE(frames(w.a), 0);
        QVERIFY(!w.sent.contains(QStringLiteral("b:m.call.negotiate")));
        w.b.setCamera(true);
        QVERIFY(w.b.camera());
        QVERIFY(w.b.negotiating());
        QTRY_VERIFY_WITH_TIMEOUT(w.sent.contains(QStringLiteral("b:m.call.negotiate")), 5000);
        QCOMPARE(lastSent(w, QStringLiteral("b:m.call.negotiate")).value("description").toMap().value("type").toString(),
                 QStringLiteral("offer"));
        {
            // the camera sends on the m-line that received: still one video
            // m-line, and the offer says the camera is on
            const QVariantMap neg = lastSent(w, QStringLiteral("b:m.call.negotiate"));
            const QString sdp = neg.value("description").toMap().value("sdp").toString();
            QCOMPARE(sdp.count(QStringLiteral("\r\nm=video")), 1);
            QCOMPARE(Voip::metadataVideoMuted(neg), 0);
        }
        QTRY_VERIFY_WITH_TIMEOUT(w.sent.contains(QStringLiteral("a:m.call.negotiate")), 5000);
        QCOMPARE(lastSent(w, QStringLiteral("a:m.call.negotiate")).value("description").toMap().value("type").toString(),
                 QStringLiteral("answer"));
        QTRY_VERIFY_WITH_TIMEOUT(!w.b.negotiating(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(frames(w.a) > 10, 15000);
        // the unmuted metadata can come after the first frames: wait for
        // it, as for the frames (the GitHub runner's failure was no
        // metadata at all, GStreamer 1.24's third m-line, not its speed)
        QTRY_VERIFY_WITH_TIMEOUT(!w.a.remoteVideoMuted(), 5000);
        // and the caller's picture goes on meanwhile
        const int before = frames(w.b);
        QTRY_VERIFY_WITH_TIMEOUT(frames(w.b) > before + 5, 5000);
        QCOMPARE(w.a.state(), QStringLiteral("connected"));
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
    }

    static void sendEosFromCamera(GstElement *pipe)
    {
        GstIterator *it = gst_bin_iterate_recurse(GST_BIN(pipe));
        GValue item = G_VALUE_INIT;
        while (gst_iterator_next(it, &item) == GST_ITERATOR_OK) {
            GstElement *e = GST_ELEMENT(g_value_get_object(&item));
            GstElementFactory *f = gst_element_get_factory(e);
            if (f && QByteArray(GST_OBJECT_NAME(f)) == "videotestsrc")
                gst_element_send_event(e, gst_event_new_eos());
            g_value_reset(&item);
        }
        g_value_unset(&item);
        gst_iterator_free(it);
    }

    // The camera off and on mid-call, as Element does it: the stream
    // metadata changes (m.call.sdp_stream_metadata_changed), no
    // renegotiation; the camera is closed while off, the far end's picture
    // stops and comes back.
    // Planted-bug: camera off keeps the camera's bin (frames go on).
    // Planted-bug: no metadata event on camera off (far end not told).
    // Planted-bug: the camera's end-of-stream reaches the encoder (on the
    // C2 the camera on again or switched stayed dark).
    void theCameraOffAndOnAgain()
    {
        Wire w;
        w.a.setTestVideo(true);
        w.b.setTestVideo(true);
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"), true);
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.answer(true);
        QTRY_VERIFY_WITH_TIMEOUT(frames(w.b) > 10, 15000);
        // the camera ends its stream as it closes, as droidcamsrc does
        sendEosFromCamera(w.a.pipeline());
        QTest::qWait(300);
        w.a.setCamera(false);
        QVERIFY(!w.a.camera());
        QVERIFY(w.sent.contains(QStringLiteral("a:m.call.sdp_stream_metadata_changed")));
        QCOMPARE(Voip::metadataVideoMuted(lastSent(w, QStringLiteral("a:m.call.sdp_stream_metadata_changed"))), 1);
        QTRY_VERIFY_WITH_TIMEOUT(w.b.remoteVideoMuted(), 3000);
        QTest::qWait(700);
        const int stopped = frames(w.b);
        QTest::qWait(1500);
        QVERIFY2(frames(w.b) <= stopped + 1, qPrintable(QStringLiteral("%1 -> %2").arg(stopped).arg(frames(w.b))));
        QVERIFY(!w.sent.contains(QStringLiteral("a:m.call.negotiate")));
        // the sound goes on without the camera
        const int heard = w.b.status().value("packets_in").toInt();
        QTRY_VERIFY_WITH_TIMEOUT(w.b.status().value("packets_in").toInt() > heard + 50, 6000);
        w.a.setCamera(true);
        QVERIFY(w.a.camera());
        QTRY_VERIFY_WITH_TIMEOUT(!w.b.remoteVideoMuted(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(frames(w.b) > stopped + 10, 10000);
        // switching on a phone without droidcamsrc changes nothing
        QCOMPARE(w.a.state(), QStringLiteral("connected"));
        w.a.hangup();
    }

    // The echo canceller learns afresh when the route changes (the
    // loudspeaker's echo is another than the earpiece's), mid-call and by
    // video's own switch alike; a call without it has no canceller to reset.
    // Planted-bug: no reset in applySpeaker.
    void theEchoCancellerFollowsTheRoute()
    {
        Wire w;
        w.a.setTestVideo(true);
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        // the Wire's engines play tones with their cancellers on
        QCOMPARE(w.a.status().value("aec").toBool(), true);
        QCOMPARE(w.a.status().value("aec_resets").toInt(), 0);
        w.a.setSpeaker(true);
        QCOMPARE(w.a.status().value("aec_resets").toInt(), 1);
        w.a.setSpeaker(false);
        QCOMPARE(w.a.status().value("aec_resets").toInt(), 2);
        // video's loudspeaker
        w.a.setCamera(true);
        QVERIFY(w.a.speaker());
        QCOMPARE(w.a.status().value("aec_resets").toInt(), 3);
        w.a.hangup();
    }

    // Every direct call starts as one call (the author, 12-03): video is
    // switched on during it. The answerer's camera adds a video m-line by
    // renegotiation; the caller then turns its own on over the transceiver
    // that came with it. The loudspeaker follows video: on while it shows,
    // the route before it when both cameras are off, unless the user
    // changed it meanwhile.
    // Planted-bug: setCamera refuses a call without video (no negotiate).
    // Planted-bug: the route not restored (b stays on the loudspeaker).
    // Planted-bug: the restore ignores the user's change (a back to the
    // earpiece though the user chose the loudspeaker during video).
    // Planted-bug: the far end's picture does not count as video (a stays
    // on the earpiece while it sees b).
    void anAudioCallGetsVideoAndTheLoudspeakerFollows()
    {
        Wire w;
        w.a.setTestVideo(true);
        w.b.setTestVideo(true);
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        QVERIFY(!w.b.video());
        w.b.answer();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("connected"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(w.a.state(), QStringLiteral("connected"), 15000);
        QVERIFY(!w.a.speaker());
        QVERIFY(!w.b.speaker());
        QVERIFY(!w.b.videoActive());
        w.b.setCamera(true);
        QVERIFY(w.b.video());
        QVERIFY(w.b.camera());
        QVERIFY(w.b.videoActive());
        QVERIFY(w.b.speaker());
        QTRY_VERIFY_WITH_TIMEOUT(w.sent.contains(QStringLiteral("b:m.call.negotiate")), 5000);
        const QVariantMap offer = lastSent(w, QStringLiteral("b:m.call.negotiate"));
        QVERIFY(offer.value("description").toMap().value("sdp").toString().contains(QStringLiteral("m=video")));
        QCOMPARE(Voip::metadataVideoMuted(offer), 0);
        QTRY_VERIFY_WITH_TIMEOUT(w.sent.contains(QStringLiteral("a:m.call.negotiate")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(frames(w.a) > 10, 15000);
        QVERIFY(w.a.video());
        QVERIFY(!w.a.camera());
        // a sees b: video for a too, on its loudspeaker
        QTRY_VERIFY_WITH_TIMEOUT(w.a.speaker(), 3000);
        QVERIFY(w.a.videoActive());
        // a's own camera over the transceiver the renegotiation brought
        w.a.setCamera(true);
        QVERIFY(w.a.camera());
        QTRY_VERIFY_WITH_TIMEOUT(frames(w.b) > 10, 15000);
        // the user moves a's sound during video: off the loudspeaker and on again
        w.a.setSpeaker(false);
        w.a.setSpeaker(true);
        // both cameras off: video stops
        w.a.setCamera(false);
        w.b.setCamera(false);
        QTRY_VERIFY_WITH_TIMEOUT(w.a.remoteVideoMuted(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(w.b.remoteVideoMuted(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!w.b.videoActive(), 3000);
        QVERIFY(!w.a.videoActive());
        // b back where it was, a where the user put it
        QVERIFY(!w.b.speaker());
        QVERIFY(w.a.speaker());
        // and on again for b: the loudspeaker again, no new renegotiation
        const int negotiations = w.sent.count(QStringLiteral("b:m.call.negotiate"));
        w.b.setCamera(true);
        QVERIFY(w.b.speaker());
        QTest::qWait(500);
        QCOMPARE(w.sent.count(QStringLiteral("b:m.call.negotiate")), negotiations);
        w.a.hangup();
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("idle"), 3000);
        QVERIFY(!w.b.speaker());
    }

    // An audio call stays an audio call: no video m-line, no metadata.
    // Planted-bug: place() defaults to video.
    void anAudioCallHasNoVideo()
    {
        Wire w;
        w.a.place(QStringLiteral("!dm:example.org"), QStringLiteral("@b:example.org"), QStringLiteral("B"));
        QTRY_COMPARE_WITH_TIMEOUT(w.b.state(), QStringLiteral("incoming"), 5000);
        const QVariantMap invite = lastSent(w, QStringLiteral("a:m.call.invite"));
        QVERIFY(!invite.value("offer").toMap().value("sdp").toString().contains(QStringLiteral("m=video")));
        QVERIFY(!invite.contains("sdp_stream_metadata"));
        QVERIFY(!w.b.video());
        // the camera does not turn on while it rings (only in a call that runs)
        w.b.setCamera(true);
        QVERIFY(!w.b.camera());
        w.a.hangup();
    }

    // The answerer must use the offer's payload types (Firefox: Opus 109,
    // VP8 120; Chrome: 111, 96).
    // Planted-bug: payloadType returns the first rtpmap of any m-line.
    // Planted-bug: a VP8 match on a prefix ("VP8" in "VP80").
    void payloadTypesFromTheOffer()
    {
        const QString firefox = QStringLiteral(
                "v=0\r\nm=audio 9 UDP/TLS/RTP/SAVPF 109 9 0\r\na=rtpmap:109 opus/48000/2\r\na=rtpmap:9 G722/8000/1\r\n"
                "m=video 9 UDP/TLS/RTP/SAVPF 120 124 126\r\na=rtpmap:124 VP80/90000\r\na=rtpmap:120 VP8/90000\r\n"
                "a=rtpmap:126 H264/90000\r\n");
        QCOMPARE(Voip::payloadType(firefox, QStringLiteral("audio"), QStringLiteral("opus")), 109);
        QCOMPARE(Voip::payloadType(firefox, QStringLiteral("video"), QStringLiteral("VP8")), 120);
        QCOMPARE(Voip::payloadType(firefox, QStringLiteral("video"), QStringLiteral("h264")), 126);
        QCOMPARE(Voip::payloadType(firefox, QStringLiteral("audio"), QStringLiteral("VP8")), -1);
        QCOMPARE(Voip::payloadType(QStringLiteral("v=0\r\nm=audio 9 x 111\r\na=rtpmap:111 opus/48000/2\r\n"),
                                   QStringLiteral("video"), QStringLiteral("VP8")), -1);
        QVERIFY(Voip::hasMedia(firefox, QStringLiteral("video")));
        // a refused m-line (port 0) is none
        QVERIFY(!Voip::hasMedia(QStringLiteral("v=0\r\nm=audio 9 x 111\r\nm=video 0 x 96\r\n"), QStringLiteral("video")));
        // but one on the bundle is there (webrtcbin's max-bundle offer)
        QVERIFY(Voip::hasMedia(QStringLiteral("v=0\r\nm=audio 9 x 111\r\nm=video 0 x 96\r\na=bundle-only\r\n"), QStringLiteral("video")));
        QVERIFY(!Voip::hasMedia(QStringLiteral("v=0\r\nm=audio 9 x 111\r\n"), QStringLiteral("video")));
    }

    // The metadata's key is our stream id; the far end's, read from
    // either key, says whether its camera is off.
    // Planted-bug: streamId takes a=msid-semantic's "WMS".
    // Planted-bug: metadataVideoMuted reads only the MSC3077 key.
    void streamMetadata()
    {
        QCOMPARE(Voip::streamId(QStringLiteral("v=0\r\na=msid-semantic: WMS\r\nm=audio 9 x 111\r\na=msid:s1 t1\r\n")),
                 QStringLiteral("s1"));
        QCOMPARE(Voip::streamId(QStringLiteral("v=0\r\na=msid-semantic: WMS *\r\nm=audio 9 x 111\r\na=ssrc:42 msid:s2 t2\r\n")),
                 QStringLiteral("s2"));
        QCOMPARE(Voip::streamId(QStringLiteral("v=0\r\na=msid-semantic: WMS\r\nm=audio 9 x 111\r\n")), QString());
        const QVariantMap muted{ { "x", QVariantMap{ { "purpose", "m.usermedia" }, { "video_muted", true } } } };
        const QVariantMap shown{ { "x", QVariantMap{ { "purpose", "m.usermedia" }, { "video_muted", false } } } };
        const QVariantMap screen{ { "y", QVariantMap{ { "purpose", "m.screenshare" }, { "video_muted", true } } } };
        QCOMPARE(Voip::metadataVideoMuted({ { "sdp_stream_metadata", muted } }), 1);
        QCOMPARE(Voip::metadataVideoMuted({ { "org.matrix.msc3077.sdp_stream_metadata", muted } }), 1);
        QCOMPARE(Voip::metadataVideoMuted({ { "sdp_stream_metadata", shown } }), 0);
        QCOMPARE(Voip::metadataVideoMuted({ { "sdp_stream_metadata", screen } }), -1);
        QCOMPARE(Voip::metadataVideoMuted({}), -1);
    }

    // Browsers read a=msid, webrtcbin writes only a=ssrc msid: each m-line
    // gets a=msid once, before its ssrc lines; one that has it keeps it.
    // Planted-bug: the line added after every a=ssrc (twice per m-line).
    // Planted-bug: the track id dropped.
    void mediaMsid()
    {
        const QString sdp = QStringLiteral("v=0\r\nm=audio 9 x 111\r\na=sendrecv\r\na=ssrc:1 msid:S t0\r\na=ssrc:1 cname:c\r\n"
                                           "m=video 9 x 96\r\na=msid:S own\r\na=ssrc:2 msid:S t1\r\n"
                                           "m=video 0 x 96\r\na=recvonly\r\n");
        const QString out = Voip::withMediaMsid(sdp);
        QCOMPARE(out.count(QStringLiteral("a=msid:")), 2);
        QVERIFY(out.contains(QStringLiteral("a=sendrecv\r\na=msid:S t0\r\na=ssrc:1 msid:S t0\r\n")));
        QVERIFY(out.contains(QStringLiteral("a=msid:S own\r\na=ssrc:2")));
        QVERIFY(out.endsWith(QStringLiteral("a=recvonly\r\n")));
        QCOMPARE(Voip::streamId(out), QStringLiteral("S"));
    }

    // The camera's picture turned upright by the sensor's mounting.
    // Planted-bug: 90 and 270 swapped.
    void uprightCamera()
    {
        QCOMPARE(QByteArray(Voip::uprightMethod(90)), QByteArray("clockwise"));
        QCOMPARE(QByteArray(Voip::uprightMethod(270)), QByteArray("counterclockwise"));
        QCOMPARE(QByteArray(Voip::uprightMethod(180)), QByteArray("rotate-180"));
        QCOMPARE(QByteArray(Voip::uprightMethod(0)), QByteArray("none"));
        QCOMPARE(QByteArray(Voip::uprightMethod(-90)), QByteArray("counterclockwise"));
    }

    // A frame packed as QVideoFrame's YUV420P wants it: luma rows at the
    // padded stride, then U, then V at half of it; odd sizes lose their
    // last row, keep every column.
    // Planted-bug: V before U. Planted-bug: chroma rows at the luma stride.
    // Planted-bug: the source's stride ignored (a padded row read as two).
    void framesArePackedForTheSurface()
    {
        const int w = 5, h = 5, ys = 12, cs = 7;   // the source's strides, padded
        QByteArray y(ys * h, '\xee'), u(cs * 3, '\xee'), v(cs * 3, '\xee');
        for (int r = 0; r < h; ++r)
            for (int c = 0; c < w; ++c)
                y[r * ys + c] = char(r * 10 + c);
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) {
                u[r * cs + c] = char(100 + r * 10 + c);
                v[r * cs + c] = char(200 + r * 10 + c);
            }
        const unsigned char *planes[3] = { reinterpret_cast<const unsigned char *>(y.constData()),
                                           reinterpret_cast<const unsigned char *>(u.constData()),
                                           reinterpret_cast<const unsigned char *>(v.constData()) };
        const int strides[3] = { ys, cs, cs };
        QCOMPARE(VideoFrames::packedStride(w), 8);
        QCOMPARE(VideoFrames::packedHeight(h), 4);
        QCOMPARE(VideoFrames::packedBytes(w, h), 8 * 4 + 2 * 4 * 2);
        QByteArray out(VideoFrames::packedBytes(w, h), '\x01');
        VideoFrames::packI420(planes, strides, w, h, reinterpret_cast<unsigned char *>(out.data()));
        auto at = [&](int i) { return int(uchar(out.at(i))); };
        QCOMPARE(at(0), 0);
        QCOMPARE(at(4), 4);
        QCOMPARE(at(5), 0);          // padding
        QCOMPARE(at(8), 10);         // row 1 at the packed stride
        QCOMPARE(at(3 * 8 + 4), 34);
        QCOMPARE(at(32), 100);       // U from 8 * 4
        QCOMPARE(at(32 + 2), 102);
        QCOMPARE(at(32 + 3), 128);   // chroma padding is grey
        QCOMPARE(at(32 + 4), 110);   // U row 1 at half the stride
        QCOMPARE(at(40), 200);       // V after U
        QCOMPARE(at(40 + 4 + 1), 211);
    }

    void turnAddresses()
    {
        QCOMPARE(Voip::turnUrl("turn:turn.example.org:3478?transport=udp", "1700:@u:ex.org", "p@ss/w"),
                 QStringLiteral("turn://1700%3A%40u%3Aex.org:p%40ss%2Fw@turn.example.org:3478?transport=udp"));
        QCOMPARE(Voip::turnUrl("turns:t.example.org:443?transport=tcp", "u", "p"),
                 QStringLiteral("turns://u:p@t.example.org:443?transport=tcp"));
        QCOMPARE(Voip::turnUrl("stun:s.example.org", "u", "p"), QString());
        QCOMPARE(Voip::mids("v=0\r\nm=audio 9 x\r\na=mid:0\r\nm=video 9 x\r\na=mid:v1\r\n"), QStringList({ "0", "v1" }));
    }
};

QTEST_GUILESS_MAIN(TestVoip)
#include "tst_voip.moc"
