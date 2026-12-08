// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RUSTRX_NATIVECALL_H
#define RUSTRX_NATIVECALL_H

#include <QDebug>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include "CallKeepAlive.h"

// A native call (MatrixRTC without the WebView, docs/CALLS.md "Native
// calls"): the call itself runs in the core (rtc.rs, its sound too); this is
// its face for the UI. It has Voip's properties and names, so VoipPage,
// CallRoute (the earpiece), CallState (dark at the ear) and the CPU
// keepalive take it as they take a classic call: Rustrx wires it as Voip.
//
// The core's "rtc" states become Voip's: calling is "outgoing" (it rings
// the other member of a direct chat), then "connecting", "connected", and
// "idle" with an end reason in Voip's words where VoipPage has a text for
// it. A ring to us is not a state here: it is an Element Call ring
// (call_ring), answered by start(roomId, true).
class NativeCall : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString roomId READ roomId NOTIFY changed)
    Q_PROPERTY(QString peerName READ peerName NOTIFY changed)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY changed)
    Q_PROPERTY(bool speaker READ speaker WRITE setSpeaker NOTIFY changed)
    Q_PROPERTY(qint64 connectedAt READ connectedAt NOTIFY changed)
    Q_PROPERTY(QString endReason READ endReason NOTIFY changed)
    // the media connection is being re-established (a dropout); the page
    // says "Reconnecting…" instead of the time
    Q_PROPERTY(bool reconnecting READ reconnecting NOTIFY changed)
    // what VoipPage asks a classic call; a native call is voice only so far
    Q_PROPERTY(bool quiet READ no CONSTANT)
    Q_PROPERTY(bool video READ no CONSTANT)
    Q_PROPERTY(bool camera READ no WRITE setCamera NOTIFY changed)
    Q_PROPERTY(bool frontCamera READ no CONSTANT)
    Q_PROPERTY(bool canSwitchCamera READ no CONSTANT)
    Q_PROPERTY(bool remoteVideoMuted READ yes CONSTANT)
    Q_PROPERTY(bool videoActive READ no CONSTANT)
    Q_PROPERTY(bool negotiating READ no CONSTANT)
    Q_PROPERTY(QObject *remoteVideo READ noVideo CONSTANT)
    Q_PROPERTY(QObject *localVideo READ noVideo CONSTANT)
    Q_PROPERTY(bool native READ yes CONSTANT)
    // on hold here: our microphone and the others' voices muted (the
    // core's rtc_hold; MatrixRTC has no hold the others see, only our
    // muted microphone); never held by them
    Q_PROPERTY(bool held READ held WRITE setHeld NOTIFY changed)
    Q_PROPERTY(bool heldByPeer READ no CONSTANT)
public:
    explicit NativeCall(QObject *parent = nullptr) : QObject(parent) {}

    QString state() const { return m_state; }
    QString roomId() const { return m_roomId; }
    QString peerName() const { return m_peerName; }
    bool muted() const { return m_muted; }
    bool held() const { return m_held; }
    void setHeld(bool on)
    {
        if (on == m_held || m_state != QLatin1String("connected"))
            return;
        m_held = on;
        emit command({ { "cmd", "rtc_hold" }, { "on", on } });
        emit changed();
    }
    bool speaker() const { return m_speaker; }
    qint64 connectedAt() const { return m_connectedAt; }
    QString endReason() const { return m_endReason; }
    bool reconnecting() const { return m_reconnecting; }
    bool no() const { return false; }
    bool yes() const { return true; }
    QObject *noVideo() const { return nullptr; }

    void setKeepAlive(CallKeepAlive *k) { m_keepAlive = k; }

    void setMuted(bool on)
    {
        if (on == m_muted || m_state == QLatin1String("idle"))
            return;
        m_muted = on;
        emit command({ { "cmd", "rtc_mute" }, { "on", on } });
        emit changed();
    }
    void setSpeaker(bool on)
    {
        if (on == m_speaker)
            return;
        m_speaker = on;
        emit speakerChanged(on);
        emit changed();
    }
    void setCamera(bool) {}

    // A call in this room: rings the other member of a direct chat, or
    // `answer`s their ring. The page shows "Calling…" until the core says.
    Q_INVOKABLE void start(const QString &roomId, const QString &peerName, bool answer)
    {
        m_roomId = roomId;
        m_peerName = peerName;
        m_endReason.clear();
        m_connectedAt = 0;
        m_muted = false;
        m_held = false;
        m_reconnecting = false;
        emit command({ { "cmd", "rtc_call" }, { "room_id", roomId }, { "answer", answer } });
        setState(answer ? QStringLiteral("connecting") : QStringLiteral("outgoing"));
    }
    // Voip's names for the page's buttons
    Q_INVOKABLE void place(const QString &roomId, const QString &, const QString &peerName, bool = false) { start(roomId, peerName, false); }
    Q_INVOKABLE void reject() { hangup(); }
    Q_INVOKABLE void hangup()
    {
        if (m_state == QLatin1String("idle"))
            return;
        emit command({ { "cmd", "rtc_hangup" } });
    }
    Q_INVOKABLE void switchCamera() {}
    Q_INVOKABLE bool declinedElsewhere() const { return false; }

    // The core's "rtc" event.
    void handleEvent(const QVariantMap &ev)
    {
        const QString room = ev.value("room_id").toString();
        if (!m_roomId.isEmpty() && room != m_roomId)
            return;
        m_roomId = room;
        const QString name = ev.value("peer_name").toString();
        if (!name.isEmpty())
            m_peerName = name;
        m_muted = ev.value("muted").toBool();
        m_held = ev.value("held").toBool();
        m_reconnecting = ev.value("reconnecting").toBool();
        const QString s = ev.value("state").toString();
        if (s == QLatin1String("connected") && !m_connectedAt)
            m_connectedAt = ev.value("since_ms").toLongLong();
        if (s == QLatin1String("ended"))
            m_endReason = endReason(ev.value("reason").toString());
        setState(stateFor(s));
        emit changed();
    }

    // The core's state as Voip names it.
    static QString stateFor(const QString &s)
    {
        if (s == QLatin1String("calling"))
            return QStringLiteral("outgoing");
        if (s == QLatin1String("connecting") || s == QLatin1String("connected"))
            return s;
        return QStringLiteral("idle");
    }
    // The core's end reason in Voip's words, where VoipPage has a text for
    // it ("Declined", "No answer", "The connection failed"); else as is,
    // which reads "Call ended".
    static QString endReason(const QString &r)
    {
        if (r == QLatin1String("declined"))
            return QStringLiteral("rejected");
        if (r == QLatin1String("unanswered"))
            return QStringLiteral("invite_timeout");
        if (r == QLatin1String("failed") || r == QLatin1String("connection_closed"))
            return QStringLiteral("ice_failed");
        return r;
    }

signals:
    void changed();
    void command(const QVariantMap &cmd);
    void audioNeeded(bool on);
    void speakerChanged(bool on);
    void farAudioStarted();

private:
    void setState(const QString &state)
    {
        if (state == m_state)
            return;
        qInfo().noquote() << "rtc: state" << m_state << "->" << state;
        m_state = state;
        const bool needed = state != QLatin1String("idle");
        if (needed != m_cpuHeld) {
            m_cpuHeld = needed;
            if (m_keepAlive)
                m_keepAlive->holdCpu(needed);
        }
        if (!needed && m_speaker) {
            m_speaker = false;
            emit speakerChanged(false);
        }
        emit audioNeeded(needed);
        // the core opens its PulseAudio streams as the call connects: the
        // route follows them (CallRoute::follow)
        if (needed)
            emit farAudioStarted();
        emit changed();
    }

    QString m_state = QStringLiteral("idle");
    QString m_roomId;
    QString m_peerName;
    QString m_endReason;
    qint64 m_connectedAt = 0;
    bool m_muted = false;
    bool m_held = false;
    bool m_reconnecting = false;
    bool m_speaker = false;
    bool m_cpuHeld = false;
    CallKeepAlive *m_keepAlive = nullptr;
};

#endif
