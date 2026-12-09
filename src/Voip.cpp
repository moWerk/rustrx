/*
 * Copyright (C) 2026 - Timo Könnecke <github.com/moWerk>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */
#define GST_USE_UNSTABLE_API
#include "Voip.h"
#include "AecFrames.h"
#include "CallKeepAlive.h"
#include "GstGuard.h"
#include "Keys.h"
#include "Perf.h"
#include "VideoFrames.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHash>
#include <QDebug>
#include <QRegularExpression>
#include <QUrl>
#include <QUuid>

#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <speex/speex_echo.h>
#include <speex/speex_preprocess.h>
#include <gst/sdp/sdp.h>
#include <gst/video/video.h>
#include <gst/webrtc/webrtc.h>

namespace {

QString newId()
{
    return QUuid::createUuid().toString().remove(QLatin1Char('{')).remove(QLatin1Char('}'));
}

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

// an int property whatever its GType (gst-droid's are ints or enums), def
// when the element has none
int intProperty(gpointer object, const char *name, int def)
{
    GParamSpec *spec = g_object_class_find_property(G_OBJECT_GET_CLASS(object), name);
    if (!spec)
        return def;
    GValue value = G_VALUE_INIT, asInt = G_VALUE_INIT;
    g_value_init(&value, spec->value_type);
    g_object_get_property(G_OBJECT(object), name, &value);
    g_value_init(&asInt, G_TYPE_INT);
    int out = def;
    if (G_VALUE_HOLDS_ENUM(&value))
        out = g_value_get_enum(&value);
    else if (g_value_transform(&value, &asInt))
        out = g_value_get_int(&asInt);
    g_value_unset(&value);
    g_value_unset(&asInt);
    return out;
}

// a property set only where the element has it (versions differ)
void setIfThere(gpointer object, const char *name, gboolean on)
{
    if (object && g_object_class_find_property(G_OBJECT_GET_CLASS(object), name))
        g_object_set(object, name, on, nullptr);
}

bool haveElement(const char *name)
{
    GstElementFactory *f = gst_element_factory_find(name);
    if (f)
        gst_object_unref(f);
    return f != nullptr;
}

// the SDP's m-line sections, each from its "m=" on
QStringList sections(const QString &sdp)
{
    static const QRegularExpression mline(QStringLiteral("^m="), QRegularExpression::MultilineOption);
    QStringList out = sdp.split(mline);
    if (!out.isEmpty())
        out.removeFirst();
    return out;
}

}

// "turn:host:port?transport=udp" with the server's credentials, the way
// webrtcbin's add-turn-server takes it: "turn://user:pass@host:port?..."
QString Voip::turnUrl(const QString &uri, const QString &user, const QString &pass)
{
    const int colon = uri.indexOf(QLatin1Char(':'));
    if (colon < 0)
        return QString();
    const QString scheme = uri.left(colon);
    if (scheme != QLatin1String("turn") && scheme != QLatin1String("turns"))
        return QString();
    QString rest = uri.mid(colon + 1);
    if (rest.startsWith(QLatin1String("//")))
        rest = rest.mid(2);
    return scheme + QLatin1String("://")
           + QString::fromLatin1(QUrl::toPercentEncoding(user)) + QLatin1Char(':')
           + QString::fromLatin1(QUrl::toPercentEncoding(pass)) + QLatin1Char('@') + rest;
}

// the a=mid of each m-line, in order
QStringList Voip::mids(const QString &sdp)
{
    QStringList out;
    static const QRegularExpression mid(QStringLiteral("^a=mid:(\\S+)"), QRegularExpression::MultilineOption);
    for (const QString &section : sections(sdp)) {
        const QRegularExpressionMatch m = mid.match(section);
        out << (m.hasMatch() ? m.captured(1) : QString());
    }
    return out;
}

// webrtcbin names the payloads of the pad's caps (Opus) in its
// descriptions, whatever the transceiver's preferences add: the
// telephone-event our rtpdtmfsrc sends is written into the audio m-line
QString Voip::withTelephoneEvent(const QString &sdp, int pt)
{
    if (pt <= 0 || telephoneEventPt(sdp) > 0)
        return sdp;
    QStringList lines = sdp.split(QStringLiteral("\r\n"));
    bool inAudio = false;
    for (int i = 0; i < lines.size(); ++i) {
        const QString &l = lines.at(i);
        if (l.startsWith(QLatin1String("m="))) {
            inAudio = l.startsWith(QLatin1String("m=audio "));
            if (inAudio)
                lines[i] = l + QLatin1Char(' ') + QString::number(pt);
            continue;
        }
        if (inAudio && l.startsWith(QLatin1String("a=rtpmap:"))) {
            lines.insert(i + 1, QStringLiteral("a=rtpmap:%1 telephone-event/48000").arg(pt));
            lines.insert(i + 2, QStringLiteral("a=fmtp:%1 0-16").arg(pt));
            inAudio = false;   // once, after the first codec
            i += 2;
        }
    }
    return lines.join(QStringLiteral("\r\n"));
}

int Voip::telephoneEventPt(const QString &sdp)
{
    static const QRegularExpression rtpmap(QStringLiteral("^a=rtpmap:(\\d+) telephone-event/48000\\b"),
                                           QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    for (const QString &section : sections(sdp)) {
        if (section.section(QLatin1Char(' '), 0, 0) != QLatin1String("audio"))
            continue;
        const QRegularExpressionMatch m = rtpmap.match(section);
        return m.hasMatch() ? m.captured(1).toInt() : -1;
    }
    return -1;
}

int Voip::dtmfEvent(QChar key)
{
    static const QString keys = QStringLiteral("0123456789*#ABCD");
    return keys.indexOf(key.toUpper());
}

void Voip::dial(const QString &key)
{
    const int event = key.size() == 1 ? dtmfEvent(key.at(0)) : -1;
    if (event < 0 || !canDial() || !m_pipe || m_state != QLatin1String("connected"))
        return;
    GstElement *dtmf = gst_bin_get_by_name(GST_BIN(m_pipe), "dtmf");
    if (!dtmf)
        return;
    auto send = [dtmf, event](bool start) {
        GstStructure *s = start
                ? gst_structure_new("dtmf-event", "type", G_TYPE_INT, 1, "number", G_TYPE_INT, event,
                                    "volume", G_TYPE_INT, 25, "start", G_TYPE_BOOLEAN, TRUE, nullptr)
                : gst_structure_new("dtmf-event", "type", G_TYPE_INT, 1, "start", G_TYPE_BOOLEAN, FALSE, nullptr);
        // an upstream event into its own source pad: the element's
        // send_event would look for a sink pad, which a source has none of
        GstPad *pad = gst_element_get_static_pad(dtmf, "src");
        if (pad) {
            gst_pad_send_event(pad, gst_event_new_custom(GST_EVENT_CUSTOM_UPSTREAM, s));
            gst_object_unref(pad);
        } else {
            gst_structure_free(s);
        }
    };
    send(true);
    // the key's length: as a phone's tone, about 160 ms
    const int gen = m_pipeGen.load();
    QTimer::singleShot(Keys::kVoipDtmfMs, this, [this, dtmf, send, gen]() {
        if (gen == m_pipeGen.load())
            send(false);
        gst_object_unref(dtmf);
    });
    qInfo() << "voip: a key sent";
}

QString Voip::audioDirection(const QString &sdp)
{
    static const char *const kinds[] = { "sendrecv", "sendonly", "recvonly", "inactive" };
    for (const QString &section : sections(sdp)) {
        if (section.section(QLatin1Char(' '), 0, 0) != QLatin1String("audio"))
            continue;
        for (const QString &line : section.split(QLatin1Char('\n'))) {
            const QString l = line.trimmed();
            for (const char *k : kinds)
                if (l == QLatin1String("a=") + QLatin1String(k))
                    return QLatin1String(k);
        }
        return QStringLiteral("sendrecv");
    }
    return QStringLiteral("sendrecv");
}

bool Voip::hasMedia(const QString &sdp, const QString &media)
{
    for (const QString &section : sections(sdp)) {
        const QStringList head = section.section(QLatin1Char('\n'), 0, 0).trimmed().split(QLatin1Char(' '));
        // port 0 refuses it, unless it rides on the bundle (max-bundle)
        if (head.size() >= 2 && head.at(0) == media
            && (head.at(1) != QLatin1String("0") || section.contains(QLatin1String("a=bundle-only"))))
            return true;
    }
    return false;
}

int Voip::payloadType(const QString &sdp, const QString &media, const QString &codec)
{
    static const QRegularExpression rtpmap(QStringLiteral("^a=rtpmap:(\\d+) ([^/\\s]+)/"), QRegularExpression::MultilineOption);
    for (const QString &section : sections(sdp)) {
        if (section.section(QLatin1Char(' '), 0, 0) != media)
            continue;
        QRegularExpressionMatchIterator it = rtpmap.globalMatch(section);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.captured(2).compare(codec, Qt::CaseInsensitive) == 0)
                return m.captured(1).toInt();
        }
        return -1;   // the first such m-line decides
    }
    return -1;
}

QString Voip::streamId(const QString &sdp)
{
    static const QRegularExpression msid(QStringLiteral("^a=msid:(\\S+)"), QRegularExpression::MultilineOption);
    static const QRegularExpression ssrc(QStringLiteral("^a=ssrc:\\d+ msid:(\\S+)"), QRegularExpression::MultilineOption);
    QRegularExpressionMatch m = msid.match(sdp);
    if (!m.hasMatch())
        m = ssrc.match(sdp);
    return m.hasMatch() ? m.captured(1) : QString();
}

int Voip::metadataVideoMuted(const QVariantMap &content)
{
    for (const char *key : { "sdp_stream_metadata", "org.matrix.msc3077.sdp_stream_metadata" }) {
        const QVariantMap streams = content.value(QLatin1String(key)).toMap();
        for (const QVariant &v : streams) {
            const QVariantMap s = v.toMap();
            const QString purpose = s.value("purpose").toString();
            if ((purpose.isEmpty() || purpose == QLatin1String("m.usermedia")) && s.contains("video_muted"))
                return s.value("video_muted").toBool() ? 1 : 0;
        }
    }
    return -1;
}

// webrtcbin names the stream only in a=ssrc lines (msid-16's old form);
// browsers read a=msid (Firefox only that), and matrix-js-sdk looks the
// stream id up in our metadata: each m-line with an ssrc msid and no
// a=msid gets one, before its first a=ssrc line
QString Voip::withMediaMsid(const QString &sdp)
{
    static const QRegularExpression ssrcMsid(QStringLiteral("^a=ssrc:\\d+ msid:(\\S+) (\\S+)"), QRegularExpression::MultilineOption);
    QStringList lines = sdp.split(QStringLiteral("\r\n"));
    int section = -1;
    bool has = false;
    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines.at(i);
        if (line.startsWith(QLatin1String("m="))) {
            section = i;
            has = false;
        } else if (section >= 0 && line.startsWith(QLatin1String("a=msid:"))) {
            has = true;
        } else if (section >= 0 && !has) {
            const QRegularExpressionMatch m = ssrcMsid.match(line);
            if (m.hasMatch()) {
                lines.insert(i, QStringLiteral("a=msid:%1 %2").arg(m.captured(1), m.captured(2)));
                has = true;
                ++i;
            }
        }
    }
    return lines.join(QStringLiteral("\r\n"));
}

const char *Voip::uprightMethod(int sensorOrientation)
{
    switch (((sensorOrientation % 360) + 360) % 360) {
    case 90: return "clockwise";
    case 180: return "rotate-180";
    case 270: return "counterclockwise";
    default: return "none";
    }
}

Voip::Voip(QObject *parent) : QObject(parent)
{
    m_remoteFrames = new VideoFrames(this);
    m_localFrames = new VideoFrames(this);
    connect(m_remoteFrames, &VideoFrames::activeChanged, this, [this]() {
        if (m_remoteFrames->active() && !m_remoteSeen && m_state != QLatin1String("idle")) {
            m_remoteSeen = true;
            emit changed();
        }
    });
    connect(this, &Voip::changed, this, &Voip::rethinkVideoRoute);
    m_candidateTimer.setSingleShot(true);
    m_candidateTimer.setInterval(Keys::kVoipCandidateBatchMs);
    connect(&m_candidateTimer, &QTimer::timeout, this, &Voip::flushCandidates);
    m_inviteTimer.setSingleShot(true);
    connect(&m_inviteTimer, &QTimer::timeout, this, [this]() {
        // nobody answered in time
        if (m_state == QLatin1String("outgoing"))
            finish(QStringLiteral("invite_timeout"), true, QStringLiteral("invite_timeout"));
        else if (m_state == QLatin1String("incoming"))
            finish(QStringLiteral("invite_timeout"), false);
    });
    m_statsTimer.setInterval(Keys::kVoipStatsMs);
    connect(&m_statsTimer, &QTimer::timeout, this, [this]() {
        if (!m_webrtc)
            return;
        GstPromise *p = gst_promise_new_with_change_func(&Voip::onStatsReply, this, nullptr);
        g_signal_emit_by_name(m_webrtc, "get-stats", nullptr, p);
    });
    m_iceFailTimer.setSingleShot(true);
    m_iceFailTimer.setInterval(Keys::kVoipIceFailGraceMs);
    connect(&m_iceFailTimer, &QTimer::timeout, this, [this]() {
        qInfo() << "voip: ICE did not come back";
        finish(QStringLiteral("ice_failed"), true, m_connectedAt ? QStringLiteral("ice_timeout") : QStringLiteral("ice_failed"));
    });
    m_answerWait.setSingleShot(true);
    m_answerWait.setInterval(Keys::kVoipAnswerCapsWaitMs);
    connect(&m_answerWait, &QTimer::timeout, this, [this]() {
        if (!m_answerPending)
            return;
        qWarning() << "voip: no Opus on our audio pad yet, the answer goes without waiting";
        answerWhenReady(m_pipeGen.load());
    });
    m_turnTimer.setSingleShot(true);
    m_turnTimer.setInterval(Keys::kVoipTurnWaitMs);
    connect(&m_turnTimer, &QTimer::timeout, this, [this]() {
        // no answer about TURN: go on without (a LAN call still works)
        if (!m_waitingForTurn)
            return;
        qInfo() << "voip: no TURN credentials in time, going on without";
        m_waitingForTurn = false;
        if (relayMissing())
            return;
        if (m_offerer)
            negotiateAsOfferer();
        else if (m_state == QLatin1String("connecting")) {
            // as with an answer about TURN: no pipeline ends the call
            if (startPipeline())
                applyRemote(QStringLiteral("offer"), m_remoteOffer);
            else
                finish(QStringLiteral("user_media_failed"), true, QStringLiteral("user_media_failed"));
        }
    });
}

Voip::~Voip()
{
    stopPipeline();
    if (m_cpuHeld && m_keepAlive)
        m_keepAlive->holdCpu(false);
}

QObject *Voip::remoteVideo() const { return m_remoteFrames; }
QObject *Voip::localVideo() const { return m_localFrames; }

bool Voip::canSwitchCamera() const
{
    static int have = -1;
    if (have < 0) {
        GstGuard::start();
        have = haveElement("droidcamsrc") ? 1 : 0;
    }
    return have == 1;
}

QVariant Voip::version() const
{
    return m_version.isValid() ? m_version : QVariant(QStringLiteral("1"));
}

void Voip::setState(const QString &state)
{
    if (state == m_state)
        return;
    qInfo().noquote() << "voip: state" << m_state << "->" << state;
    const bool needed = state == QLatin1String("outgoing") || state == QLatin1String("connecting") || state == QLatin1String("connected");
    m_state = state;
    // a suspend mid-call stalls the microphone: not every port's
    // PulseAudio keeps the CPU up while its streams run (module-keepalive)
    const bool hold = state != QLatin1String("idle");
    if (hold != m_cpuHeld) {
        m_cpuHeld = hold;
        if (m_keepAlive)
            m_keepAlive->holdCpu(hold);
    }
    emit audioNeeded(needed);
    emit changed();
}

void Voip::setMuted(bool on)
{
    if (on == m_muted)
        return;
    m_muted = on;
    applyAudioGates();
    // a video call's far end shows it (Element: the muted microphone)
    sendMetadata();
    emit changed();
}

// The microphone sends while neither muted nor on hold (ours or the far
// end's); the far end's sound plays while we do not hold the call (held
// by them, they send nothing anyway).
void Voip::applyAudioGates()
{
    if (m_volume)
        g_object_set(m_volume, "mute", m_muted || m_held || m_heldByPeer ? TRUE : FALSE, nullptr);
    if (GstElement *far = m_pipe ? gst_bin_get_by_name(GST_BIN(m_pipe), "farvol") : nullptr) {
        g_object_set(far, "mute", m_held ? TRUE : FALSE, nullptr);
        gst_object_unref(far);
    }
}

// Hold as matrix-js-sdk does it (MSC2746): each of our transceivers sends
// only (one that only received, the far end's video without our camera,
// does nothing), in a renegotiation; the far end answers that it receives
// only, and takes it as being held. Taken back, each goes back.
void Voip::setHoldDirections(bool hold)
{
    if (!m_webrtc)
        return;
    GArray *all = nullptr;
    g_signal_emit_by_name(m_webrtc, "get-transceivers", &all);
    for (guint i = 0; all && i < all->len; ++i) {
        GstWebRTCRTPTransceiver *t = g_array_index(all, GstWebRTCRTPTransceiver *, i);
        const int dir = intProperty(t, "direction", GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDRECV);
        int want = dir;
        if (hold && dir == GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDRECV)
            want = GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDONLY;
        else if (hold && dir == GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_RECVONLY)
            want = GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_INACTIVE;
        else if (!hold && dir == GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDONLY)
            want = GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDRECV;
        else if (!hold && dir == GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_INACTIVE)
            want = GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_RECVONLY;
        if (want != dir)
            g_object_set(t, "direction", want, nullptr);
    }
    if (all)
        g_array_unref(all);
}

// Our hold, during a connected call, not while a renegotiation of ours
// waits for its answer (the page's button waits, as the camera's does)
void Voip::setHeld(bool on)
{
    if (on == m_held || m_state != QLatin1String("connected") || !m_webrtc || m_makingOffer)
        return;
    m_held = on;
    qInfo() << "voip: hold" << (on ? "on" : "off");
    applyAudioGates();
    setHoldDirections(on);
    offerAgain();
    emit changed();
}

// the user's choice (the speaker button, the dev hook): while video has
// the loudspeaker, its end then leaves the route as the user set it
void Voip::setSpeaker(bool on)
{
    if (m_videoRoute)
        m_routeTouched = true;
    applySpeaker(on);
}

void Voip::applySpeaker(bool on)
{
    if (on == m_speaker)
        return;
    m_speaker = on;
    // another route is another echo (the loudspeaker's is far louder and
    // longer than the earpiece's): the canceller learns it afresh instead
    // of starting from the old path while the far end hears itself
    {
        QMutexLocker lock(&m_aecLock);
        if (m_echo) {
            speex_echo_state_reset(m_echo);
            ++m_aecResets;
            qInfo() << "voip: echo canceller reset for the" << (on ? "loudspeaker" : "earpiece");
        }
    }
    emit speakerChanged(on);
    emit changed();
}

bool Voip::videoActive() const
{
    if (m_state != QLatin1String("connecting") && m_state != QLatin1String("connected"))
        return false;
    return m_camera || (m_remoteSeen && !m_remoteVideoMuted);
}

// Video showing puts the sound on the loudspeaker, as a phone held in front
// needs (the author, 12-03); when it stops (both cameras off) the route
// before it comes back, unless the user changed it meanwhile.
void Voip::rethinkVideoRoute()
{
    const bool active = videoActive();
    if (active == m_videoRoute)
        return;
    m_videoRoute = active;
    if (active) {
        m_speakerBefore = m_speaker;
        m_routeTouched = false;
        qInfo() << "voip: video shows, the loudspeaker";
        applySpeaker(true);
    } else if (!m_routeTouched) {
        qInfo() << "voip: video stopped, the route before it";
        applySpeaker(m_speakerBefore);
    }
}

QVariantMap Voip::status() const
{
    return { { "state", m_state }, { "room_id", m_roomId }, { "call_id", m_callId },
             { "remote_level_db", m_lastLevel }, { "packets_in", m_packetsIn },
             { "packets_out", m_packetsOut }, { "end_reason", m_endReason },
             { "remote_candidates", m_candidatesAdded },
             { "remote_queued", m_remoteCandidates.size() },
             { "turn", m_turnUris.size() },
             { "video", m_video }, { "camera", m_camera }, { "front_camera", m_frontCamera },
             { "sends_video", m_sendsVideo }, { "negotiating", m_makingOffer },
             { "remote_video_muted", m_remoteVideoMuted }, { "speaker", m_speaker },
             { "video_active", videoActive() }, { "aec_resets", m_aecResets },
             { "held", m_held }, { "held_by_peer", m_heldByPeer },
             { "can_dial", canDial() }, { "dtmf_in", m_dtmfIn.load() },
             { "remote_frames", m_remoteFrames->frames() }, { "local_frames", m_localFrames->frames() },
             // the next call's test settings (tests: they last one call)
             { "test_tone", m_testTone }, { "aec", m_aec } };
}

void Voip::send(const QString &type, QVariantMap content)
{
    content.insert("call_id", m_callId);
    content.insert("party_id", m_partyId);
    content.insert("version", version());
    emit command({ { "cmd", "voip_send" }, { "room_id", m_roomId }, { "type", type }, { "content", content } });
}

// ---- starting a call ------------------------------------------------------

void Voip::place(const QString &roomId, const QString &invitee, const QString &peerName, bool video)
{
    if (m_state != QLatin1String("idle")) {
        qInfo() << "voip: place refused, a call is going on";
        return;
    }
    reset();
    m_roomId = roomId;
    m_invitee = invitee;
    // before the answer too: others in the room cannot end it or send candidates
    m_peerUser = invitee;
    m_peerName = peerName;
    m_callId = newId();
    m_partyId = newId();
    m_offerer = true;
    m_endReason.clear();
    m_declinedElsewhere = false;
    // a video call starts with the camera on, the front one
    m_video = video;
    m_camera = video;
    setState(QStringLiteral("outgoing"));
    m_waitingForTurn = true;
    emit command({ { "cmd", "turn_server" } });
    m_turnTimer.start();
}

void Voip::negotiateAsOfferer()
{
    // the pipeline asks for an offer once it plays (on-negotiation-needed)
    if (!startPipeline())
        finish(QStringLiteral("user_media_failed"), true, QStringLiteral("user_media_failed"));
}

void Voip::answer(bool camera)
{
    if (m_state != QLatin1String("incoming"))
        return;
    m_inviteTimer.stop();
    // our camera only when asked here: the notification's Answer and the
    // stand-in's hand-over answer without it
    m_camera = camera && m_video;
    m_partyId = newId();
    setState(QStringLiteral("connecting"));
    m_waitingForTurn = true;
    emit command({ { "cmd", "turn_server" } });
    m_turnTimer.start();
}

void Voip::handleTurn(const QVariantMap &ev)
{
    m_turnUris.clear();
    for (const QVariant &u : ev.value("uris").toList())
        m_turnUris << u.toString();
    m_turnUser = ev.value("username").toString();
    m_turnPass = ev.value("password").toString();
    qInfo() << "voip: TURN uris" << m_turnUris.size();
    if (!m_waitingForTurn)
        return;
    m_waitingForTurn = false;
    m_turnTimer.stop();
    if (relayMissing())
        return;
    if (m_offerer && m_state == QLatin1String("outgoing")) {
        negotiateAsOfferer();
    } else if (!m_offerer && m_state == QLatin1String("connecting")) {
        if (startPipeline())
            applyRemote(QStringLiteral("offer"), m_remoteOffer);
        else
            finish(QStringLiteral("user_media_failed"), true, QStringLiteral("user_media_failed"));
    }
}

// relay only, and the server gave no relay this call could use: it ends
// here, with its own reason, instead of trying and failing after a while
bool Voip::relayMissing()
{
    if (!m_relayOnly || (m_state != QLatin1String("outgoing") && m_state != QLatin1String("connecting")))
        return false;
    for (const QString &uri : m_turnUris) {
        if (!turnUrl(uri, m_turnUser, m_turnPass).isEmpty())
            return false;
    }
    qInfo() << "voip: relay only, and the server offers no relay";
    // a caller's invite has not gone out yet; an answerer's caller waits
    finish(QStringLiteral("no_relay"), m_state == QLatin1String("connecting"), QStringLiteral("ice_failed"));
    return true;
}

bool Voip::isRelayCandidate(const QString &candidate)
{
    return candidate.contains(QLatin1String(" typ relay"));
}

QString Voip::candidateType(const QString &candidate)
{
    const QStringList parts = candidate.split(QLatin1Char(' '), QString::SkipEmptyParts);
    const int at = parts.indexOf(QStringLiteral("typ"));
    const QString type = at >= 0 && at + 1 < parts.size() ? parts.at(at + 1) : QString();
    // the far end's text goes into the log: only the known words
    static const QStringList known{ QStringLiteral("host"), QStringLiteral("srflx"), QStringLiteral("prflx"),
                                    QStringLiteral("relay") };
    return known.contains(type) ? type : QString();
}

// how many candidates of each type, no address: "host 2 srflx 1"
static QString typeCounts(const QMap<QString, int> &types)
{
    QStringList out;
    for (auto it = types.constBegin(); it != types.constEnd(); ++it)
        out << QStringLiteral("%1 %2").arg(it.key().isEmpty() ? QStringLiteral("other") : it.key()).arg(it.value());
    return out.isEmpty() ? QStringLiteral("none") : out.join(QLatin1Char(' '));
}

void Voip::logCandidates(const char *when) const
{
    qInfo().noquote() << "voip: ICE" << when << "- local" << typeCounts(m_localTypes) << "- remote" << typeCounts(m_remoteTypes);
}

QString Voip::stunServer(const QStringList &turnUris, bool relayOnly, bool fallback)
{
    if (relayOnly)
        return QString();
    for (const QString &uri : turnUris)
        if (uri.startsWith(QLatin1String("turn:")))
            return QStringLiteral("stun://") + uri.mid(5).section(QLatin1Char('?'), 0, 0);
    return fallback ? QString::fromLatin1(Keys::kVoipFallbackStunUrl) : QString();
}

QString Voip::relayOnlySdp(const QString &sdp)
{
    QStringList kept;
    for (const QString &line : sdp.split(QStringLiteral("\r\n"))) {
        if (line.startsWith(QLatin1String("a=candidate:")) && !isRelayCandidate(line))
            continue;
        kept << line;
    }
    return kept.join(QStringLiteral("\r\n"));
}

void Voip::reject()
{
    if (m_state != QLatin1String("incoming"))
        return;
    // version 1 has a reject of its own; a version 0 caller knows only hangup
    if (version().toString() == QLatin1String("1"))
        send(QStringLiteral("m.call.reject"), {});
    else
        send(QStringLiteral("m.call.hangup"), {});
    finish(QStringLiteral("rejected"), false);
}

void Voip::hangup()
{
    if (m_state == QLatin1String("idle"))
        return;
    if (m_state == QLatin1String("incoming")) {
        reject();
        return;
    }
    finish(QStringLiteral("hangup"), true);
}

void Voip::finish(const QString &reason, bool tellPeer, const QString &wireReason)
{
    if (m_state == QLatin1String("idle"))
        return;
    qInfo().noquote() << "voip: call ends," << reason << "packets in" << m_packetsIn << "out" << m_packetsOut
                      << "dropped up" << m_dropsUp.load() << "down" << m_dropsDown.load() << "mic gaps" << m_micGaps.load()
                      << "warnings" << m_warnings;
    if (tellPeer) {
        QVariantMap content;
        if (!wireReason.isEmpty())
            content.insert("reason", wireReason);
        flushCandidates();
        send(QStringLiteral("m.call.hangup"), content);
    }
    stopPipeline();
    m_endReason = reason;
    // a test's tone or echo setting lasts one call (a tone left on made a
    // later real call send 440 Hz and play nothing)
    m_testTone = false;
    m_toneWave.clear();
    m_testMicDelayMs = 0;
    m_testPlayMs = 0;
    m_testQueueMs = 0;
    m_testVideo = false;
    m_aec = true;
    setState(QStringLiteral("idle"));
    reset();
}

void Voip::reset()
{
    m_candidateTimer.stop();
    m_inviteTimer.stop();
    m_statsTimer.stop();
    m_turnTimer.stop();
    m_iceFailTimer.stop();
    m_answerWait.stop();
    m_answerPending = false;
    m_waitingForTurn = false;
    m_localCandidates.clear();
    m_remoteCandidates.clear();
    m_remoteSet = false;
    m_descSent = false;
    m_offerer = false;
    m_peerParty.clear();
    m_peerUser.clear();
    m_remoteOffer.clear();
    m_version = QVariant();
    m_quiet = false;
    m_connectedAt = 0;
    m_lastLevel = -100;
    m_packetsIn = m_packetsOut = 0;
    m_lastStatsLog = 0;
    m_statsTrouble.clear();
    m_statsStalled = false;
    m_candidatesAdded = 0;
    m_remoteMlines = 0;
    m_localTypes.clear();
    m_remoteTypes.clear();
    m_pairTypes.clear();
    m_pairLogged = false;
    m_video = m_camera = m_remoteVideoMuted = m_remoteSeen = false;
    m_videoRoute = m_routeTouched = m_speakerBefore = false;
    m_frontCamera = true;
    m_sendsVideo = m_makingOffer = m_answerSent = false;
    m_offerAsked.store(0);
    m_videoPt = m_opusPt = 0;
    m_dtmfPt = 0;
    m_dtmfAgreed = false;
    m_remoteDtmf = false;
    m_localSdp.clear();
    m_streamId.clear();
    if (m_held || m_heldByPeer) {
        m_held = m_heldByPeer = false;
        emit changed();
    }
    if (m_muted || m_speaker) {
        m_muted = false;
        if (m_speaker) {
            m_speaker = false;
            emit speakerChanged(false);
        }
        emit changed();
    }
}

// An event of the call could not be sent (no network, refused). Before
// our invite or answer is out the call cannot come about: it ends instead
// of showing "Calling…" or "Connecting…" until a timeout (an answer had
// none). Later failures (a candidates batch) leave it to ICE.
void Voip::sendFailed()
{
    if (m_descSent || (m_state != QLatin1String("outgoing") && m_state != QLatin1String("connecting")))
        return;
    finish(QStringLiteral("send_failed"), false);
}

// Rustrx is quitting: a running call is hung up, and the process waits
// (a little) until the hangup has left, so the other side stops ringing or
// talking to nobody
void Voip::endForQuit(int waitMs)
{
    if (m_state == QLatin1String("idle") || m_state == QLatin1String("incoming"))
        return;
    QEventLoop loop;
    QTimer::singleShot(waitMs, &loop, &QEventLoop::quit);
    connect(this, &Voip::hangupSent, &loop, &QEventLoop::quit);
    hangup();
    loop.exec();
    qInfo() << "voip: hung up on quitting";
}

QVariantMap Voip::ringing() const
{
    if (m_state != QLatin1String("incoming"))
        return QVariantMap();
    QVariantMap out{ { "room_id", m_roomId }, { "call_id", m_callId }, { "party_id", m_peerParty },
                     { "version", version() }, { "offer", m_remoteOffer }, { "peer_name", m_peerName },
                     { "peer_user", m_peerUser }, { "quiet", m_quiet },
                     { "expires_at", nowMs() + m_inviteTimer.remainingTime() } };
    // the caller's candidates that came while it rang: the app's sync
    // starts after them (or, after a push, may leave them in a gap)
    QVariantList candidates;
    for (const QVariant &v : m_remoteCandidates) {
        const QVariantMap c = v.toMap();
        QVariantMap kept{ { "candidate", c.value("candidate").toString() } };
        if (c.contains("sdpMid"))
            kept.insert("sdpMid", c.value("sdpMid").toString());
        if (c.contains("sdpMLineIndex"))
            kept.insert("sdpMLineIndex", c.value("sdpMLineIndex").toInt());
        candidates << kept;
    }
    if (!candidates.isEmpty())
        out.insert("candidates", candidates);
    return out;
}

void Voip::takeRinging(const QVariantMap &invite)
{
    const qint64 left = invite.value("expires_at").toLongLong() - nowMs();
    if (invite.isEmpty() || left <= 0 || m_state != QLatin1String("idle"))
        return;
    reset();
    m_roomId = invite.value("room_id").toString();
    m_callId = invite.value("call_id").toString();
    m_peerParty = invite.value("party_id").toString();
    m_version = invite.value("version");
    m_remoteOffer = invite.value("offer").toString();
    m_video = hasMedia(m_remoteOffer, QStringLiteral("video"));
    m_peerName = invite.value("peer_name").toString();
    // bound to the caller as in the stand-in: others in the room cannot end it
    m_peerUser = invite.value("peer_user").toString();
    // quiet in the stand-in, quiet here (a room that does not ring)
    m_quiet = invite.value("quiet").toBool();
    m_endReason.clear();
    m_declinedElsewhere = false;
    // declined on the notification while the app was starting: no ring
    // here, the caller told at once
    if (invite.value("decline").toBool()) {
        m_partyId = newId();
        send(version().toString() == QLatin1String("1") ? QStringLiteral("m.call.reject") : QStringLiteral("m.call.hangup"), {});
        qInfo() << "voip: ringing call taken over from the stand-in, declined there";
        m_endReason = QStringLiteral("rejected");
        reset();
        return;
    }
    m_inviteTimer.start(int(left));
    addRemoteCandidates(invite.value("candidates").toList());
    setState(QStringLiteral("incoming"));
    qInfo() << "voip: ringing call taken over from the stand-in, answer" << invite.value("answer").toBool()
            << "candidates" << m_remoteCandidates.size();
    if (invite.value("answer").toBool())
        answer();
}

// ---- the core's events ----------------------------------------------------

void Voip::handleEvent(const QVariantMap &ev)
{
    const QString type = ev.value("type").toString();
    const QVariantMap c = ev.value("content").toMap();
    const QString callId = c.value("call_id").toString();
    const QString party = c.value("party_id").toString();
    const bool own = ev.value("own").toBool();
    // our own events come back from the server
    if (!party.isEmpty() && party == m_partyId)
        return;

    if (type == QLatin1String("m.call.invite")) {
        if (own)
            return;   // our other device is calling someone
        const QString invitee = c.value("invitee").toString();
        if (!invitee.isEmpty() && invitee != m_ownUserId)
            return;
        // for nobody in particular: only in a direct chat (in a big room
        // anyone could ring every member's phone)
        if (invitee.isEmpty() && !ev.value("is_dm").toBool()) {
            qInfo() << "voip: invite for nobody in particular outside a direct chat, not ringing";
            return;
        }
        // the sender's lifetime, within reason (a huge one rang for weeks,
        // past INT_MAX never stopped)
        const qint64 lifetime = qBound(qint64(0), c.value("lifetime").toLongLong(), qint64(Keys::kVoipInviteLifetimeMaxMs));
        const qint64 age = ev.value("age_ms").toLongLong();
        if (age >= lifetime) {
            qInfo() << "voip: invite too old" << age << lifetime;
            return;
        }
        // rings only where the room's "Ring me in this room" is on (the
        // core's room_rings, for Element Call too): elsewhere it is its
        // notification only, still answerable
        const bool quiet = !ev.value("ring").toBool();
        // a quiet one gives way to one that rings: else anyone in a group
        // could keep the line busy for a real caller, unseen
        if (m_state == QLatin1String("incoming") && m_quiet && !quiet && callId != m_callId) {
            qInfo() << "voip: a call that rings replaces the quiet one, which is answered busy";
            m_partyId = newId();
            finish(QStringLiteral("replaced"), true, QStringLiteral("user_busy"));
        }
        if (m_state != QLatin1String("idle") || m_otherCall) {
            // busy: the caller hears so instead of ringing for a minute
            // (also while a native call runs, setOtherCall)
            if (callId != m_callId) {
                qInfo() << "voip: invite while busy, answered busy" << (m_otherCall ? "(a native call runs)" : "");
                emit command({ { "cmd", "voip_send" }, { "room_id", ev.value("room_id") }, { "type", "m.call.hangup" },
                               { "content", QVariantMap{ { "call_id", callId }, { "party_id", newId() },
                                                         { "version", c.value("version") }, { "reason", "user_busy" } } } });
            }
            return;
        }
        reset();
        m_roomId = ev.value("room_id").toString();
        m_callId = callId;
        m_peerParty = party;
        m_peerUser = ev.value("sender").toString();
        m_version = c.value("version");
        m_remoteOffer = c.value("offer").toMap().value("sdp").toString();
        // a video call: the offer has a video m-line (as nheko and Element
        // tell; the stream metadata says only whether its camera is on)
        m_video = hasMedia(m_remoteOffer, QStringLiteral("video"));
        m_remoteVideoMuted = metadataVideoMuted(c) == 1;
        m_peerName = ev.value("sender_name").toString();
        m_endReason.clear();
        m_declinedElsewhere = false;
        m_quiet = quiet;
        if (m_quiet)
            qInfo() << "voip: invite in a room that does not ring, not ringing";
        m_inviteTimer.start(int(lifetime - age));
        setState(QStringLiteral("incoming"));
        emit incoming(m_roomId, ev.value("room_name").toString(), m_peerName, int(lifetime - age));
        return;
    }

    if (callId != m_callId || m_state == QLatin1String("idle"))
        return;
    // only the person we call, or who calls us: someone else in the room
    // who saw the call's id cannot answer, hang up or send candidates
    const QString sender = ev.value("sender").toString();
    if (!own && !m_peerUser.isEmpty() && sender != m_peerUser) {
        qInfo() << "voip: an event for this call from someone else in the room, ignored";
        return;
    }

    if (type == QLatin1String("m.call.answer")) {
        if (own) {
            // we answered on another device
            if (m_state == QLatin1String("incoming"))
                finish(QStringLiteral("answered_elsewhere"), false);
            return;
        }
        if (!m_offerer || m_state != QLatin1String("outgoing"))
            return;
        if (!m_invitee.isEmpty() && sender != m_invitee)
            return;
        m_inviteTimer.stop();
        m_peerParty = party;
        m_peerUser = sender;
        m_remoteVideoMuted = metadataVideoMuted(c) == 1;
        setState(QStringLiteral("connecting"));
        applyRemote(QStringLiteral("answer"), c.value("answer").toMap().value("sdp").toString());
        if (version().toString() == QLatin1String("1"))
            send(QStringLiteral("m.call.select_answer"), { { "selected_party_id", party } });
    } else if (type == QLatin1String("m.call.select_answer")) {
        // the caller took another device's answer
        if (!m_offerer && c.value("selected_party_id").toString() != m_partyId)
            finish(QStringLiteral("answered_elsewhere"), false);
    } else if (type == QLatin1String("m.call.candidates")) {
        if (!m_peerParty.isEmpty() && !party.isEmpty() && party != m_peerParty)
            return;
        addRemoteCandidates(c.value("candidates").toList());
    } else if (type == QLatin1String("m.call.hangup")) {
        if (own && m_state == QLatin1String("incoming")) {
            m_declinedElsewhere = true;
            finish(QStringLiteral("answered_elsewhere"), false);
        } else if (!own && (m_peerParty.isEmpty() || party.isEmpty() || party == m_peerParty))
            finish(QStringLiteral("hangup"), false);
    } else if (type == QLatin1String("m.call.negotiate")) {
        // a renegotiation (a camera added, or the answer to ours): the
        // call's peer only, once the call is answered
        if (own || (!m_peerParty.isEmpty() && !party.isEmpty() && party != m_peerParty))
            return;
        if (m_state == QLatin1String("connecting") || m_state == QLatin1String("connected"))
            applyNegotiate(c);
    } else if (type == QLatin1String("m.call.sdp_stream_metadata_changed")
               || type == QLatin1String("org.matrix.call.sdp_stream_metadata_changed")) {
        // the far end's camera off or on, without a renegotiation (Element)
        const int muted = metadataVideoMuted(c);
        if (!own && muted >= 0 && (muted == 1) != m_remoteVideoMuted) {
            m_remoteVideoMuted = muted == 1;
            qInfo() << "voip: the far end's camera" << (m_remoteVideoMuted ? "off" : "on");
            emit changed();
        }
    } else if (type == QLatin1String("m.call.reject")) {
        if (own && m_state == QLatin1String("incoming")) {
            m_declinedElsewhere = true;
            finish(QStringLiteral("answered_elsewhere"), false);
        } else if (!own && m_offerer && m_state == QLatin1String("outgoing"))
            finish(QStringLiteral("rejected"), false);
    }
}

// ---- the pipeline ---------------------------------------------------------

bool Voip::startPipeline()
{
    stopPipeline();
    // every GStreamer object of a call is made below
    GstGuard::start();
    m_pipeGen.ref();
    m_farLinked.store(0);
    m_farVideoLinked.store(0);
    m_opusOut.store(0);
    // the answerer takes the offer's payload types (Firefox: Opus 109, VP8 120)
    const int opus = m_offerer ? -1 : payloadType(m_remoteOffer, QStringLiteral("audio"), QStringLiteral("opus"));
    m_opusPt = opus > 0 ? opus : 111;
    const int vp8 = m_offerer ? -1 : payloadType(m_remoteOffer, QStringLiteral("video"), QStringLiteral("VP8"));
    m_videoPt = vp8 > 0 ? vp8 : Keys::kVoipVideoPt;
    // key presses (RFC 4733): offered where asked, answered where offered
    const int dtmf = m_offerer ? -1 : telephoneEventPt(m_remoteOffer);
    m_dtmfPt = m_offerer ? (m_offerDtmf ? 101 : 0) : (dtmf > 0 ? dtmf : 0);
    m_dtmfAgreed = !m_offerer && m_dtmfPt > 0;
    m_dtmfIn.store(0);
    if (m_streamId.isEmpty())
        m_streamId = newId();
    const QString source = m_testTone
            ? QStringLiteral("audiotestsrc is-live=true wave=%2 freq=%1 volume=0.3").arg(m_toneHz)
                  .arg(m_toneWave.isEmpty() ? QStringLiteral("sine") : m_toneWave)
                  + (m_testMicDelayMs > 0 ? QStringLiteral(" ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 min-threshold-time=%1")
                                                    .arg(qint64(m_testMicDelayMs) * 1000000)
                                          : QString())
            : QStringLiteral("pulsesrc stream-properties=\"props,media.role=(string)phone\"");
    // with echo cancelling, the microphone goes through this process
    // (capture -> Speex -> aec) and on into the encoder
    const QString aecCaps = QStringLiteral("audio/x-raw,format=S16LE,rate=%1,channels=1,layout=interleaved").arg(Keys::kVoipAecRate);
    const QString mic = m_aec
            ? QStringLiteral("%1 ! audioconvert ! audioresample ! %2 ! appsink name=capture emit-signals=true sync=false "
                             "appsrc name=aec is-live=true format=time caps=%2 ! audioconvert ! audioresample")
                  .arg(source, aecCaps)
            : source + QStringLiteral(" ! audioconvert ! audioresample");
    const qint64 ssrc = g_random_int_range(1, G_MAXINT32);
    const QString desc = QStringLiteral(
            "webrtcbin name=w bundle-policy=max-bundle latency=%1 "
            "%2 ! volume name=mic ! "
            "queue name=upq leaky=downstream max-size-buffers=0 max-size-bytes=0 max-size-time=%4 ! opusenc bitrate=%3 ! "
            "rtpopuspay pt=%5 ssrc=%6 ! application/x-rtp,media=audio,encoding-name=OPUS,payload=%5,clock-rate=48000,"
            "ssrc=(uint)%6 ! %7w.")
            .arg(Keys::kVoipJitterMs).arg(mic).arg(Keys::kVoipOpusBitrate).arg(qint64(Keys::kVoipQueueMs) * 1000000)
            .arg(m_opusPt).arg(ssrc)
            .arg(m_dtmfPt > 0 ? QStringLiteral("rtpdtmfmux name=dmux ! ") : QString());
    const QString dtmfBranch = m_dtmfPt > 0
            ? QStringLiteral(" rtpdtmfsrc name=dtmf pt=%1 clock-rate=48000 ssrc=%2 ! dmux.priority_sink_0").arg(m_dtmfPt).arg(ssrc)
            : QString();
    GError *err = nullptr;
    m_pipe = gst_parse_launch((desc + dtmfBranch).toUtf8().constData(), &err);
    if (m_pipe)
        gst_object_ref_sink(m_pipe);
    if (err) {
        qWarning() << "voip: pipeline:" << err->message;
        g_error_free(err);
        if (m_pipe)
            gst_object_unref(m_pipe);
        m_pipe = nullptr;
        return false;
    }
    m_webrtc = gst_bin_get_by_name(GST_BIN(m_pipe), "w");
    m_volume = gst_bin_get_by_name(GST_BIN(m_pipe), "mic");
    // the microphone's pad (webrtcbin's first): one stream id for sound
    // and picture, the key of sdp_stream_metadata
    if (GstPad *audioPad = gst_element_get_static_pad(m_webrtc, "sink_0")) {
        setPadMsid(audioPad);
        // with key presses, rtpdtmfmux passes rtpdtmfsrc's caps
        // (telephone-event) on to this pad as that starts, before the
        // microphone's first Opus or, on a busy machine, after it; and
        // webrtcbin answers with the codecs of the pad's last caps: an
        // answer made then had no Opus (its audio m-line refused), and the
        // call no sound either way (a few calls in each run of
        // tests/cpp/voip). So only Opus caps reach the pad (a key's
        // packets need none: the mux sends no caps as it switches to
        // them), and the answer waits for them (answerWhenReady)
        if (m_dtmfPt > 0)
            gst_pad_add_probe(audioPad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, [](GstPad *, GstPadProbeInfo *info, gpointer self) -> GstPadProbeReturn {
                GstEvent *ev = GST_PAD_PROBE_INFO_EVENT(info);
                if (!ev || GST_EVENT_TYPE(ev) != GST_EVENT_CAPS)
                    return GST_PAD_PROBE_OK;
                GstCaps *caps = nullptr;
                gst_event_parse_caps(ev, &caps);
                const GstStructure *st = caps && gst_caps_get_size(caps) > 0 ? gst_caps_get_structure(caps, 0) : nullptr;
                const gchar *encoding = st ? gst_structure_get_string(st, "encoding-name") : nullptr;
                if (!encoding || g_ascii_strcasecmp(encoding, "OPUS") != 0)
                    return GST_PAD_PROBE_DROP;
                Voip *v = static_cast<Voip *>(self);
                if (v->m_opusOut.testAndSetOrdered(0, 1))
                    QMetaObject::invokeMethod(v, "answerWhenReady", Qt::QueuedConnection, Q_ARG(int, v->m_pipeGen.load()));
                return GST_PAD_PROBE_OK;
            }, this, nullptr);
        // key presses beside Opus in the description (the pad's own caps
        // name Opus only)
        if (m_dtmfPt > 0 && g_object_class_find_property(G_OBJECT_GET_CLASS(audioPad), "transceiver")) {
            GstWebRTCRTPTransceiver *t = nullptr;
            g_object_get(audioPad, "transceiver", &t, nullptr);
            if (t) {
                GstCaps *prefs = gst_caps_from_string(QStringLiteral(
                        "application/x-rtp,media=audio,encoding-name=OPUS,payload=%1,clock-rate=48000,encoding-params=(string)2;"
                        "application/x-rtp,media=audio,encoding-name=TELEPHONE-EVENT,payload=%2,clock-rate=48000")
                        .arg(m_opusPt).arg(m_dtmfPt).toUtf8().constData());
                g_object_set(t, "codec-preferences", prefs, nullptr);
                gst_caps_unref(prefs);
                gst_object_unref(t);
            }
        }
        gst_object_unref(audioPad);
    }
    applyAudioGates();
    m_dropsUp.store(0);
    m_dropsDown.store(0);
    m_micGaps.store(0);
    m_warnings = 0;
    m_lastWarnLog = 0;
    GstElement *upq = gst_bin_get_by_name(GST_BIN(m_pipe), "upq");
    g_signal_connect(upq, "overrun", G_CALLBACK(&Voip::onUplinkOverrun), this);
    gst_object_unref(upq);
    if (m_aec) {
        const int frame = Keys::kVoipAecRate * Keys::kVoipAecFrameMs / 1000;
        m_echo = speex_echo_state_init(frame, Keys::kVoipAecRate * Keys::kVoipAecTailMs / 1000);
        int rate = Keys::kVoipAecRate;
        speex_echo_ctl(m_echo, SPEEX_ECHO_SET_SAMPLING_RATE, &rate);
        m_denoise = speex_preprocess_state_init(frame, Keys::kVoipAecRate);
        speex_preprocess_ctl(m_denoise, SPEEX_PREPROCESS_SET_ECHO_STATE, m_echo);
        // only the echo's remains go; noise suppression on top took the
        // far end's tone down 15 dB and made voices crackle (the author)
        int off = 0;
        speex_preprocess_ctl(m_denoise, SPEEX_PREPROCESS_SET_DENOISE, &off);
        speex_preprocess_ctl(m_denoise, SPEEX_PREPROCESS_SET_AGC, &off);
        m_micIn.clear();
        m_farIn.clear();
        m_micClock = AecFrames::Clock();
        m_aecSrc = gst_bin_get_by_name(GST_BIN(m_pipe), "aec");
        GstElement *capture = gst_bin_get_by_name(GST_BIN(m_pipe), "capture");
        g_signal_connect(capture, "new-sample", G_CALLBACK(&Voip::onMicSample), this);
        gst_object_unref(capture);
    }

    // TURN from the homeserver; its host doubles as the STUN server (stunServer)
    if (m_relayOnly)
        gst_util_set_object_arg(G_OBJECT(m_webrtc), "ice-transport-policy", "relay");
    for (const QString &uri : m_turnUris) {
        const QString url = turnUrl(uri, m_turnUser, m_turnPass);
        if (url.isEmpty())
            continue;
        gboolean ok = FALSE;
        g_signal_emit_by_name(m_webrtc, "add-turn-server", url.toUtf8().constData(), &ok);
    }
    const QString stun = stunServer(m_turnUris, m_relayOnly, m_fallbackStun);
    if (!stun.isEmpty()) {
        g_object_set(m_webrtc, "stun-server", stun.toUtf8().constData(), nullptr);
        if (stun == QLatin1String(Keys::kVoipFallbackStunUrl))
            qInfo() << "voip: no relay from the server, the fallback STUN server";
    }

    // a video call: our camera's sender, or only a receiver (an answer
    // without our camera: the far end's video still comes)
    if (m_video) {
        bool sending = false;
        if (m_camera) {
            sending = addVideoSender();
            if (!sending) {
                qWarning() << "voip: the camera does not start, the call goes on without it";
                m_camera = false;
            }
        }
        if (!sending)
            addVideoReceiver();
    }

    g_signal_connect(m_webrtc, "on-negotiation-needed", G_CALLBACK(&Voip::onNegotiationNeeded), this);
    g_signal_connect(m_webrtc, "on-ice-candidate", G_CALLBACK(&Voip::onIceCandidateCb), this);
    g_signal_connect(m_webrtc, "pad-added", G_CALLBACK(&Voip::onPadAdded), this);
    g_signal_connect(m_webrtc, "notify::ice-connection-state", G_CALLBACK(&Voip::onIceStateCb), this);
    g_signal_connect(m_webrtc, "notify::ice-gathering-state", G_CALLBACK(&Voip::onGatheringCb), this);

    GstBus *bus = gst_pipeline_get_bus(GST_PIPELINE(m_pipe));
    m_busWatch = gst_bus_add_watch(bus, reinterpret_cast<GstBusFunc>(&Voip::onBusMessage), this);
    gst_object_unref(bus);

    if (gst_element_set_state(m_pipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        qWarning() << "voip: the pipeline does not play";
        stopPipeline();
        return false;
    }
    qInfo() << "voip: pipeline playing, test tone" << m_testTone << "TURN" << m_turnUris.size() << "video" << m_video
            << "camera" << m_camera;
    return true;
}

void Voip::stopPipeline()
{
    if (!m_pipe)
        return;
    // whatever the old pipeline still has queued here is dropped
    m_pipeGen.ref();
    if (m_busWatch) {
        g_source_remove(m_busWatch);
        m_busWatch = 0;
    }
    g_signal_handlers_disconnect_by_data(m_webrtc, this);
    gst_element_set_state(m_pipe, GST_STATE_NULL);
    if (m_aecSrc)
        gst_object_unref(m_aecSrc);
    m_aecSrc = nullptr;
    {
        QMutexLocker lock(&m_aecLock);
        if (m_denoise)
            speex_preprocess_state_destroy(m_denoise);
        if (m_echo)
            speex_echo_state_destroy(m_echo);
        m_denoise = nullptr;
        m_echo = nullptr;
    }
    gst_object_unref(m_volume);
    gst_object_unref(m_webrtc);
    gst_object_unref(m_pipe);
    m_pipe = m_webrtc = m_volume = nullptr;
    // the bins went with the pipeline
    m_camBin = m_encBin = nullptr;
    m_sendsVideo = false;
    m_remoteFrames->clear();
    m_localFrames->clear();
}

void Voip::applyRemote(const QString &type, const QString &sdp)
{
    if (!m_webrtc)
        return;
    GstSDPMessage *msg = nullptr;
    const QByteArray text = sdp.toUtf8();
    if (text.size() > kMaxRemoteSdp || gst_sdp_message_new_from_text(text.constData(), &msg) != GST_SDP_OK) {
        qWarning() << "voip: remote SDP does not parse, or is too big:" << text.size() << "bytes";
        if (msg)
            gst_sdp_message_free(msg);
        finish(QStringLiteral("ice_failed"), true, QStringLiteral("ice_failed"));
        return;
    }
    m_remoteMlines = int(gst_sdp_message_medias_len(msg));
    // a far end that does not trickle has its candidates here
    for (const QString &line : sdp.split(QStringLiteral("\r\n"))) {
        if (line.startsWith(QLatin1String("a=candidate:")))
            ++m_remoteTypes[candidateType(line)];
    }
    const bool offer = type == QLatin1String("offer");
    // an answer may name telephone-event only where this offer has it
    if (offer)
        m_remoteDtmf = m_dtmfPt > 0 && telephoneEventPt(sdp) == m_dtmfPt;
    if (!offer && m_dtmfPt > 0 && telephoneEventPt(sdp) == m_dtmfPt && !m_dtmfAgreed) {
        m_dtmfAgreed = true;
        emit changed();
    }
    GstWebRTCSessionDescription *desc = gst_webrtc_session_description_new(
            offer ? GST_WEBRTC_SDP_TYPE_OFFER : GST_WEBRTC_SDP_TYPE_ANSWER, msg);
    g_signal_emit_by_name(m_webrtc, "set-remote-description", desc, nullptr);
    gst_webrtc_session_description_free(desc);
    m_remoteSet = true;
    // candidates that came before the description
    const QVariantList waiting = m_remoteCandidates;
    m_remoteCandidates.clear();
    addRemoteCandidates(waiting);
    if (offer) {
        m_answerPending = true;
        m_answerWait.start();
        answerWhenReady(m_pipeGen.load());
    }
}

// our answer to the far end's offer, once our audio pad carried Opus (with
// key presses; see startPipeline), or kVoipAnswerCapsWaitMs on regardless
void Voip::answerWhenReady(int gen)
{
    if (gen != m_pipeGen.load() || !m_answerPending || !m_webrtc)
        return;
    if (m_dtmfPt > 0 && !m_opusOut.load() && m_answerWait.isActive())
        return;
    m_answerPending = false;
    m_answerWait.stop();
    GstPromise *p = gst_promise_new_with_change_func(&Voip::onAnswerReply, this, nullptr);
    g_signal_emit_by_name(m_webrtc, "create-answer", nullptr, p);
}

void Voip::addRemoteCandidates(const QVariantList &candidates)
{
    if (!m_remoteSet || !m_webrtc) {
        for (const QVariant &v : candidates) {
            if (m_candidatesAdded + m_remoteCandidates.size() >= kMaxRemoteCandidates)
                break;
            m_remoteCandidates << v;
        }
        return;
    }
    const QStringList remoteMids = mids(m_offerer ? QString() : m_remoteOffer);
    for (const QVariant &v : candidates) {
        const QVariantMap c = v.toMap();
        const QString line = c.value("candidate").toString();
        if (line.isEmpty())
            continue;   // the end of the far end's candidates
        int index = c.contains("sdpMLineIndex") ? c.value("sdpMLineIndex").toInt() : -1;
        if (index < 0)
            index = qMax(0, remoteMids.indexOf(c.value("sdpMid").toString()));
        if (m_remoteMlines > 0 && index >= m_remoteMlines)
            continue;
        if (m_candidatesAdded >= kMaxRemoteCandidates) {
            qInfo() << "voip: more remote candidates than" << kMaxRemoteCandidates << ", the rest ignored";
            break;
        }
        g_signal_emit_by_name(m_webrtc, "add-ice-candidate", guint(index), line.toUtf8().constData());
        ++m_candidatesAdded;
        ++m_remoteTypes[candidateType(line)];
    }
}

void Voip::flushCandidates()
{
    m_candidateTimer.stop();
    if (m_localCandidates.isEmpty() || m_state == QLatin1String("idle"))
        return;
    send(QStringLiteral("m.call.candidates"), { { "candidates", m_localCandidates } });
    m_localCandidates.clear();
}

// ---- video ----------------------------------------------------------------

// the RTP caps of our VP8: the payload type, and key frames on request
// (PLI, FIR) so one lost key frame does not freeze the far end's picture
// A sender's caps carry its SSRC: webrtcbin writes the a=ssrc lines with
// our stream id (msid) from them, also into an answer made before the
// first buffer (without them Element would not find our stream's metadata
// and drop the stream).
static GstCaps *vp8Caps(int pt, guint ssrc = 0)
{
    QString text = QStringLiteral("application/x-rtp,media=video,encoding-name=VP8,payload=%1,clock-rate=90000,"
                                  "rtcp-fb-nack-pli=(boolean)true,rtcp-fb-ccm-fir=(boolean)true").arg(pt);
    if (ssrc)
        text += QStringLiteral(",ssrc=(uint)%1").arg(ssrc);
    return gst_caps_from_string(text.toUtf8().constData());
}

void Voip::setPadMsid(GstPad *pad) const
{
    if (pad && g_object_class_find_property(G_OBJECT_GET_CLASS(pad), "msid"))
        g_object_set(pad, "msid", m_streamId.toUtf8().constData(), nullptr);
}

// The encoder's part: what the camera gives goes (a frame at most waiting,
// older ones dropped, so a slow phone drops frames instead of falling
// behind) through VP8 to webrtcbin, and beside it to our own preview. The
// camera itself is added by addCamera(), and taken out while it is off.
// `mline`: the m-line of the existing video transceiver it sends on.
bool Voip::addVideoSender(int mline)
{
    const guint ssrc = g_random_int_range(1, G_MAXINT32);
    const QString desc = QStringLiteral(
            "tee name=vt allow-not-linked=true "
            "vt. ! queue leaky=downstream max-size-buffers=1 max-size-bytes=0 max-size-time=0 ! videoconvert ! "
            "video/x-raw,format=I420 ! vp8enc name=venc deadline=1 cpu-used=8 end-usage=cbr target-bitrate=%1 "
            "lag-in-frames=0 error-resilient=default keyframe-max-dist=%2 threads=2 ! "
            "rtpvp8pay pt=%3 ssrc=%4 picture-id-mode=15-bit mtu=1200 ! capsfilter name=vcaps "
            "vt. ! queue leaky=downstream max-size-buffers=1 max-size-bytes=0 max-size-time=0 ! videoconvert ! "
            "video/x-raw,format=I420 ! appsink name=preview emit-signals=true sync=false async=false max-buffers=1 drop=true")
            .arg(Keys::kVoipVideoBitrate).arg(Keys::kVoipVideoKeyframeFrames).arg(m_videoPt).arg(ssrc);
    GError *err = nullptr;
    GstElement *bin = gst_parse_bin_from_description(desc.toUtf8().constData(), TRUE, &err);
    if (err) {
        qWarning() << "voip: video sender:" << err->message;
        g_error_free(err);
        if (bin)
            gst_object_unref(bin);
        return false;
    }
    GstCaps *caps = vp8Caps(m_videoPt, ssrc);
    GstElement *filter = gst_bin_get_by_name(GST_BIN(bin), "vcaps");
    g_object_set(filter, "caps", caps, nullptr);
    gst_object_unref(filter);
    GstElement *preview = gst_bin_get_by_name(GST_BIN(bin), "preview");
    g_signal_connect(preview, "new-sample", G_CALLBACK(&Voip::onLocalFrame), this);
    gst_object_unref(preview);
    gst_bin_add(GST_BIN(m_pipe), bin);
    // the pad named by its m-line binds to that transceiver (a
    // renegotiation); webrtcbin's own match by caps is inverted in
    // GStreamer 1.24 and made a third m-line beside the receiving one,
    // which named no stream (CI, Ubuntu 24.04). Else webrtcbin makes one.
    GstPadTemplate *templ = gst_element_class_get_pad_template(GST_ELEMENT_GET_CLASS(m_webrtc), "sink_%u");
    const QByteArray padName = mline >= 0 ? QByteArrayLiteral("sink_") + QByteArray::number(mline) : QByteArray();
    GstPad *sink = gst_element_request_pad(m_webrtc, templ, mline >= 0 ? padName.constData() : nullptr, caps);
    // that name taken by another pad (pad numbers need not be m-lines):
    // webrtcbin's own choice, as before
    if (!sink && mline >= 0)
        sink = gst_element_request_pad(m_webrtc, templ, nullptr, caps);
    gst_caps_unref(caps);
    GstPad *src = gst_element_get_static_pad(bin, "src");
    const bool linked = sink && src && gst_pad_link(src, sink) == GST_PAD_LINK_OK;
    if (sink) {
        setPadMsid(sink);
        gst_object_unref(sink);
    }
    if (src)
        gst_object_unref(src);
    if (!linked) {
        qWarning() << "voip: the video sender does not link";
        gst_element_set_state(bin, GST_STATE_NULL);
        gst_bin_remove(GST_BIN(m_pipe), bin);
        return false;
    }
    m_encBin = bin;
    // its sink does not preroll (async=false): added to a call that runs,
    // it must not take the pipeline back to paused while it waits
    if (GST_STATE(m_pipe) >= GST_STATE_PAUSED)
        gst_element_sync_state_with_parent(bin);
    m_sendsVideo = true;
    if (m_camera && !addCamera()) {
        m_camera = false;
        qWarning() << "voip: the camera does not start";
    }
    return true;
}

// The camera, upright: droidcamsrc's viewfinder (what Jolla's camera uses
// on hybris phones, 640x480 NV21 on the C2 and the jp26), turned by the
// sensor's orientation; v4l2src elsewhere (mainline), as it comes; a test
// picture in tests.
bool Voip::addCamera()
{
    if (!m_encBin || m_camBin)
        return m_camBin != nullptr;
    const bool droid = !m_testVideo && canSwitchCamera();
    const QString rate = QStringLiteral("videorate drop-only=true max-rate=%1").arg(Keys::kVoipVideoFps);
    QString desc;
    if (m_testVideo)
        desc = QStringLiteral("videotestsrc is-live=true pattern=ball ! video/x-raw,width=%2,height=%1,framerate=%3/1 ! identity")
                       .arg(Keys::kVoipVideoWidth).arg(Keys::kVoipVideoHeight).arg(Keys::kVoipVideoFps);
    else if (droid)
        desc = QStringLiteral("droidcamsrc name=cam mode=2 ! video/x-raw,width=%1,height=%2 ! %3 ! videoflip name=turn")
                       .arg(Keys::kVoipVideoWidth).arg(Keys::kVoipVideoHeight).arg(rate);
    else
        desc = QStringLiteral("v4l2src ! videoconvert ! videoscale ! video/x-raw,width=%1,height=%2 ! %3")
                       .arg(Keys::kVoipVideoWidth).arg(Keys::kVoipVideoHeight).arg(rate);
    GError *err = nullptr;
    GstElement *bin = gst_parse_bin_from_description(desc.toUtf8().constData(), TRUE, &err);
    if (err) {
        qWarning() << "voip: camera:" << err->message;
        g_error_free(err);
        if (bin)
            gst_object_unref(bin);
        return false;
    }
    gst_object_ref_sink(bin);
    // closing the camera must not end the encoder's part: droidcamsrc
    // sends end-of-stream as it stops, and after one the encoder and the
    // preview take nothing more (the camera on again stayed dark)
    if (GstPad *out = gst_element_get_static_pad(bin, "src")) {
        gst_pad_add_probe(out, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, reinterpret_cast<GstPadProbeCallback>(&Voip::dropEos), nullptr, nullptr);
        gst_object_unref(out);
    }
    if (droid) {
        // the device for front or back (gst-droid: 0 is usually the back
        // one); opened here to read which way it faces and is mounted
        GstElement *cam = gst_bin_get_by_name(GST_BIN(bin), "cam");
        int device = m_frontCamera ? 1 : 0, facing = -1, orientation = 0;
        bool open = false;
        for (int attempt = 0; attempt < 2 && !open; ++attempt) {
            g_object_set(cam, "camera-device", device, nullptr);
            if (gst_element_set_state(cam, GST_STATE_READY) == GST_STATE_CHANGE_FAILURE)
                break;
            facing = intProperty(cam, "sensor-direction", -1);
            orientation = intProperty(cam, "sensor-orientation", 0);
            if (attempt == 0 && facing >= 0 && (facing == 1) != m_frontCamera) {
                gst_element_set_state(cam, GST_STATE_NULL);
                device = 1 - device;
                continue;
            }
            open = true;
        }
        gst_object_unref(cam);
        if (!open) {
            qWarning() << "voip: the camera does not open";
            gst_element_set_state(bin, GST_STATE_NULL);
            gst_object_unref(bin);
            return false;
        }
        GstElement *turn = gst_bin_get_by_name(GST_BIN(bin), "turn");
        gst_util_set_object_arg(G_OBJECT(turn), "method", uprightMethod(orientation));
        gst_object_unref(turn);
        qInfo() << "voip: camera" << device << (facing == 1 ? "front" : facing == 0 ? "back" : "?")
                << "orientation" << orientation;
    }
    gst_bin_add(GST_BIN(m_pipe), bin);
    if (!gst_element_link(bin, m_encBin)) {
        qWarning() << "voip: the camera does not link";
        gst_element_set_state(bin, GST_STATE_NULL);
        gst_bin_remove(GST_BIN(m_pipe), bin);
        gst_object_unref(bin);
        return false;
    }
    gst_object_unref(bin);   // the pipeline holds it
    m_camBin = bin;
    if (GST_STATE(m_pipe) >= GST_STATE_PAUSED) {
        gst_element_sync_state_with_parent(bin);
        // a fresh picture starts with a key frame
        GstElement *enc = gst_bin_get_by_name(GST_BIN(m_encBin), "venc");
        if (enc) {
            gst_element_send_event(enc, gst_video_event_new_upstream_force_key_unit(GST_CLOCK_TIME_NONE, TRUE, 0));
            gst_object_unref(enc);
        }
    }
    return true;
}

// the camera closed (off, or switching): the encoder waits for the next
void Voip::removeCamera()
{
    if (!m_camBin)
        return;
    // cut off before it closes: whatever the camera still sends (a flush,
    // an end-of-stream) must not reach the encoder, whose way to webrtcbin
    // shares the call's transport with the sound (a flush from a closing
    // droidcamsrc stopped the sound out and kept the next camera dark)
    if (GstPad *out = gst_element_get_static_pad(m_camBin, "src")) {
        gst_pad_add_probe(out, GstPadProbeType(GST_PAD_PROBE_TYPE_DATA_DOWNSTREAM),
                          reinterpret_cast<GstPadProbeCallback>(&Voip::dropAll), nullptr, nullptr);
        gst_object_unref(out);
    }
    gst_element_unlink(m_camBin, m_encBin);
    gst_element_set_state(m_camBin, GST_STATE_NULL);
    gst_bin_remove(GST_BIN(m_pipe), m_camBin);
    m_camBin = nullptr;
    m_localFrames->clear();
}

GstWebRTCRTPTransceiver *Voip::videoTransceiver() const
{
    if (!m_webrtc)
        return nullptr;
    GArray *all = nullptr;
    g_signal_emit_by_name(m_webrtc, "get-transceivers", &all);
    GstWebRTCRTPTransceiver *found = nullptr;
    for (guint i = 0; all && i < all->len && !found; ++i) {
        GstWebRTCRTPTransceiver *t = g_array_index(all, GstWebRTCRTPTransceiver *, i);
        if (intProperty(t, "kind", -1) == GST_WEBRTC_KIND_VIDEO)
            found = GST_WEBRTC_RTP_TRANSCEIVER(gst_object_ref(t));
    }
    if (all)
        g_array_unref(all);
    return found;
}

// the far end's video without ours: a transceiver that only receives VP8
void Voip::addVideoReceiver()
{
    GstCaps *caps = vp8Caps(m_videoPt);
    GstWebRTCRTPTransceiver *t = nullptr;
    g_signal_emit_by_name(m_webrtc, "add-transceiver", GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_RECVONLY, caps, &t);
    gst_caps_unref(caps);
    if (t)
        gst_object_unref(t);
}

// The camera on or off. Off closes the camera and tells the far end
// (m.call.sdp_stream_metadata_changed, as Element does; the sender stays,
// so on again needs no renegotiation). On where we had no sender yet (an
// answer without our camera) adds it: a renegotiation, m.call.negotiate.
void Voip::setCamera(bool on)
{
    // not while we hold the call: its camera's part is not built
    if (on && m_held)
        return;
    if (on == m_camera)
        return;
    if (!m_video) {
        // an audio call gets video (every direct call starts as one call,
        // the author 12-03): a video m-line of our own, offered in a
        // renegotiation, as Element upgrades a call
        if (!on || !m_pipe || m_state != QLatin1String("connected") || m_makingOffer)
            return;
        m_videoPt = m_opusPt == Keys::kVoipVideoPt ? Keys::kVoipVideoPt + 1 : Keys::kVoipVideoPt;
        m_video = m_camera = true;
        if (!addVideoSender()) {
            m_video = m_camera = false;
            return;
        }
        qInfo() << "voip: video added to the call, renegotiating";
        offerAgain();
        emit changed();
        return;
    }
    if (!m_pipe) {
        m_camera = on;
        emit changed();
        return;
    }
    if (!on) {
        m_camera = false;
        removeCamera();
        qInfo() << "voip: camera off";
        sendMetadata();
        emit changed();
        return;
    }
    if (m_sendsVideo) {
        m_camera = addCamera();
        qInfo() << "voip: camera on" << m_camera;
        sendMetadata();
        emit changed();
        return;
    }
    if (m_makingOffer)
        return;
    GstWebRTCRTPTransceiver *t = videoTransceiver();
    if (!t) {
        qWarning() << "voip: no video transceiver to send on";
        return;
    }
    GstCaps *caps = vp8Caps(m_videoPt);
    g_object_set(t, "direction", GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDRECV, "codec-preferences", caps, nullptr);
    gst_caps_unref(caps);
    const int mline = intProperty(t, "mlineindex", -1);
    m_camera = true;
    if (!addVideoSender(mline)) {
        g_object_set(t, "direction", GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_RECVONLY, nullptr);
        m_camera = false;
    }
    gst_object_unref(t);
    if (m_sendsVideo) {
        qInfo() << "voip: camera on, renegotiating";
        offerAgain();
    }
    emit changed();
}

void Voip::switchCamera()
{
    if (!canSwitchCamera())
        return;
    m_frontCamera = !m_frontCamera;
    if (m_camBin) {
        removeCamera();
        if (!addCamera()) {
            // the other one does not open: back to the one that did
            m_frontCamera = !m_frontCamera;
            if (!addCamera()) {
                m_camera = false;
                sendMetadata();
            }
        }
    }
    emit changed();
}

void Voip::offerAgain()
{
    m_makingOffer = true;
    GstPromise *p = gst_promise_new_with_change_func(&Voip::onNegotiateReply, this, nullptr);
    g_signal_emit_by_name(m_webrtc, "create-offer", nullptr, p);
}

void Voip::insertMetadata(QVariantMap &content) const
{
    if (!m_video)
        return;
    const QString id = streamId(m_localSdp);
    if (id.isEmpty())
        return;
    // only where every m-line we send on names it: Element drops a stream
    // whose id its metadata lacks, sound included
    for (const QString &section : sections(m_localSdp)) {
        const bool sends = section.contains(QLatin1String("a=sendrecv")) || section.contains(QLatin1String("a=sendonly"));
        if (sends && !section.contains(QStringLiteral("msid:") + id)) {
            qInfo() << "voip: an m-line we send on has no stream id, no stream metadata";
            return;
        }
    }
    const QVariantMap streams{ { id, QVariantMap{ { "purpose", "m.usermedia" }, { "audio_muted", m_muted },
                                                  { "video_muted", !m_camera } } } };
    // the stable key, and MSC3077's for older Element
    content.insert("sdp_stream_metadata", streams);
    content.insert("org.matrix.msc3077.sdp_stream_metadata", streams);
}

void Voip::sendMetadata()
{
    if (!m_video || !m_pipe || (m_state != QLatin1String("connecting") && m_state != QLatin1String("connected")))
        return;
    QVariantMap content;
    insertMetadata(content);
    if (!content.isEmpty())
        send(QStringLiteral("m.call.sdp_stream_metadata_changed"), content);
}

// The far end's renegotiation, or its answer to ours. Two offers crossing:
// the caller's goes on, the callee rolls its own back and answers (the
// spec's polite and impolite sides, as matrix-js-sdk has them).
void Voip::applyNegotiate(const QVariantMap &c)
{
    const QVariantMap d = c.value("description").toMap();
    const QString kind = d.value("type").toString();
    const QString sdp = d.value("sdp").toString();
    const int muted = metadataVideoMuted(c);
    if (muted >= 0)
        m_remoteVideoMuted = muted == 1;
    if (kind == QLatin1String("offer")) {
        if (m_makingOffer) {
            if (m_offerer) {
                qInfo() << "voip: a renegotiation crossed ours, ours goes on";
                return;
            }
            qInfo() << "voip: a renegotiation crossed ours, ours rolled back";
            GstSDPMessage *empty = nullptr;
            gst_sdp_message_new(&empty);
            GstWebRTCSessionDescription *back = gst_webrtc_session_description_new(GST_WEBRTC_SDP_TYPE_ROLLBACK, empty);
            g_signal_emit_by_name(m_webrtc, "set-local-description", back, nullptr);
            gst_webrtc_session_description_free(back);
            m_makingOffer = false;
        }
        if (!m_video && hasMedia(sdp, QStringLiteral("video"))) {
            // the far end adds video to a call that had none: it is
            // received, our camera stays off until asked
            m_video = true;
            const int pt = payloadType(sdp, QStringLiteral("video"), QStringLiteral("VP8"));
            m_videoPt = pt > 0 ? pt : Keys::kVoipVideoPt;
        }
        const bool heldByPeer = holdsUs(sdp);
        if (heldByPeer != m_heldByPeer) {
            m_heldByPeer = heldByPeer;
            qInfo() << "voip: the far end" << (heldByPeer ? "holds the call" : "took the call back");
            applyAudioGates();
        }
        qInfo() << "voip: renegotiation offered, video" << hasMedia(sdp, QStringLiteral("video"));
        applyRemote(QStringLiteral("offer"), sdp);
    } else if (kind == QLatin1String("answer") && m_makingOffer) {
        m_makingOffer = false;
        qInfo() << "voip: renegotiation answered";
        applyRemote(QStringLiteral("answer"), sdp);
    }
    emit changed();
}

// ---- GStreamer's callbacks (its threads) ----------------------------------

void Voip::onNegotiationNeeded(GstElement *webrtc, void *self)
{
    Voip *v = static_cast<Voip *>(self);
    if (!v->m_offerer)
        return;   // the answerer waits for the offer
    // the invite's offer once (an audio and a video pad may each ask);
    // later offers are renegotiations, made by offerAgain()
    if (!v->m_offerAsked.testAndSetOrdered(0, 1))
        return;
    GstPromise *p = gst_promise_new_with_change_func(&Voip::onOfferReply, self, nullptr);
    g_signal_emit_by_name(webrtc, "create-offer", nullptr, p);
}

// dtmfPt: our telephone-event goes into our own description too, so the
// far end's key presses have a payload type here (rtpbin's pt map is
// read from the local description; without it they are dropped)
static QString takeDescription(GstPromise *promise, const char *field, GstElement *webrtc, int dtmfPt = 0)
{
    QString text;
    if (gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED) {
        const GstStructure *reply = gst_promise_get_reply(promise);
        GstWebRTCSessionDescription *desc = nullptr;
        if (reply && gst_structure_get(reply, field, GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &desc, nullptr) && desc) {
            gchar *sdp = gst_sdp_message_as_text(desc->sdp);
            text = QString::fromUtf8(sdp);
            g_free(sdp);
            GstSDPMessage *withKeys = nullptr;
            const QString keyed = Voip::withTelephoneEvent(text, dtmfPt);
            if (keyed != text && gst_sdp_message_new_from_text(keyed.toUtf8().constData(), &withKeys) == GST_SDP_OK) {
                GstWebRTCSessionDescription *mine = gst_webrtc_session_description_new(desc->type, withKeys);
                g_signal_emit_by_name(webrtc, "set-local-description", mine, nullptr);
                gst_webrtc_session_description_free(mine);
                text = keyed;
            } else {
                if (withKeys)
                    gst_sdp_message_free(withKeys);
                g_signal_emit_by_name(webrtc, "set-local-description", desc, nullptr);
            }
            gst_webrtc_session_description_free(desc);
        }
    }
    gst_promise_unref(promise);
    return text;
}

void Voip::onOfferReply(GstPromise *promise, void *self)
{
    Voip *v = static_cast<Voip *>(self);
    const QString sdp = takeDescription(promise, "offer", v->m_webrtc, v->m_dtmfPt);
    QMetaObject::invokeMethod(v, "onOfferCreated", Qt::QueuedConnection, Q_ARG(QString, sdp), Q_ARG(int, v->m_pipeGen.load()));
}

void Voip::onNegotiateReply(GstPromise *promise, void *self)
{
    Voip *v = static_cast<Voip *>(self);
    const QString sdp = takeDescription(promise, "offer", v->m_webrtc, v->m_dtmfPt);
    QMetaObject::invokeMethod(v, "onNegotiateCreated", Qt::QueuedConnection, Q_ARG(QString, sdp), Q_ARG(int, v->m_pipeGen.load()));
}

void Voip::onAnswerReply(GstPromise *promise, void *self)
{
    Voip *v = static_cast<Voip *>(self);
    const QString sdp = takeDescription(promise, "answer", v->m_webrtc, v->m_remoteDtmf ? v->m_dtmfPt : 0);
    QMetaObject::invokeMethod(v, "onAnswerCreated", Qt::QueuedConnection, Q_ARG(QString, sdp), Q_ARG(int, v->m_pipeGen.load()));
}

void Voip::onIceCandidateCb(GstElement *, unsigned mline, char *candidate, void *self)
{
    Voip *v = static_cast<Voip *>(self);
    QMetaObject::invokeMethod(v, "onIceCandidate", Qt::QueuedConnection,
                              Q_ARG(int, int(mline)), Q_ARG(QString, QString::fromUtf8(candidate)), Q_ARG(int, v->m_pipeGen.load()));
}

void Voip::onIceStateCb(GstElement *webrtc, void *, void *self)
{
    GstWebRTCICEConnectionState state = GST_WEBRTC_ICE_CONNECTION_STATE_NEW;
    g_object_get(webrtc, "ice-connection-state", &state, nullptr);
    Voip *v = static_cast<Voip *>(self);
    QMetaObject::invokeMethod(v, "onIceState", Qt::QueuedConnection, Q_ARG(int, int(state)), Q_ARG(int, v->m_pipeGen.load()));
}

void Voip::onGatheringCb(GstElement *webrtc, void *, void *self)
{
    GstWebRTCICEGatheringState state = GST_WEBRTC_ICE_GATHERING_STATE_NEW;
    g_object_get(webrtc, "ice-gathering-state", &state, nullptr);
    if (state == GST_WEBRTC_ICE_GATHERING_STATE_COMPLETE)
        QMetaObject::invokeMethod(static_cast<Voip *>(self), "onIceGatheringDone", Qt::QueuedConnection,
                                  Q_ARG(int, static_cast<Voip *>(self)->m_pipeGen.load()));
}

bool Voip::isFarAudio(const GstCaps *caps)
{
    if (!caps || gst_caps_get_size(caps) < 1)
        return false;
    const GstStructure *st = gst_caps_get_structure(caps, 0);
    const gchar *media = gst_structure_get_string(st, "media");
    const gchar *encoding = gst_structure_get_string(st, "encoding-name");
    return gst_structure_has_name(st, "application/x-rtp") && media && encoding
            && g_ascii_strcasecmp(media, "audio") == 0 && g_ascii_strcasecmp(encoding, "OPUS") == 0;
}

// the far end's audio: Opus out of RTP, to the call route (or, in a test,
// only measured). One stream only: any other pad (a second audio stream,
// video) goes to a fakesink, so it neither stalls webrtcbin nor feeds the
// echo canceller twice
// a pad of the far end's telephone-event (its caps)
static bool isTelephoneEvent(GstPad *pad)
{
    GstCaps *caps = gst_pad_get_current_caps(pad);
    bool yes = false;
    if (caps && gst_caps_get_size(caps) > 0) {
        const gchar *enc = gst_structure_get_string(gst_caps_get_structure(caps, 0), "encoding-name");
        yes = enc && g_ascii_strcasecmp(enc, "TELEPHONE-EVENT") == 0;
    }
    if (caps)
        gst_caps_unref(caps);
    return yes;
}

void Voip::onPadAdded(GstElement *, GstPad *pad, void *self)
{
    Voip *v = static_cast<Voip *>(self);
    if (GST_PAD_DIRECTION(pad) != GST_PAD_SRC)
        return;
    GstCaps *caps = gst_pad_get_current_caps(pad);
    // video by its caps, or by its transceiver's kind where it has none yet
    bool video = false;
    if (caps && gst_caps_get_size(caps) > 0) {
        const gchar *media = gst_structure_get_string(gst_caps_get_structure(caps, 0), "media");
        video = media && g_ascii_strcasecmp(media, "video") == 0;
    } else if (g_object_class_find_property(G_OBJECT_GET_CLASS(pad), "transceiver")) {
        GstWebRTCRTPTransceiver *t = nullptr;
        g_object_get(pad, "transceiver", &t, nullptr);
        if (t) {
            video = intProperty(t, "kind", -1) == GST_WEBRTC_KIND_VIDEO;
            gst_object_unref(t);
        }
    }
    if (video) {
        linkFarVideo(v, pad, caps);
        if (caps)
            gst_caps_unref(caps);
        return;
    }
    // without caps yet, the first pad as before
    const bool audio = caps ? isFarAudio(caps) : true;
    if (caps)
        gst_caps_unref(caps);
    if (!audio || !v->m_farLinked.testAndSetOrdered(0, 1)) {
        // the far end's key presses: counted (the status), not played
        if (pad && isTelephoneEvent(pad))
            gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, [](GstPad *, GstPadProbeInfo *, gpointer self) -> GstPadProbeReturn {
                static_cast<Voip *>(self)->m_dtmfIn.ref();
                return GST_PAD_PROBE_OK;
            }, v, nullptr);
        qInfo() << "voip: a further stream from the far end, not played";
        GstElement *drop = gst_element_factory_make("fakesink", nullptr);
        if (!drop)
            return;
        g_object_set(drop, "sync", FALSE, "async", FALSE, nullptr);
        gst_bin_add(GST_BIN(v->m_pipe), drop);
        gst_element_sync_state_with_parent(drop);
        GstPad *dropPad = gst_element_get_static_pad(drop, "sink");
        gst_pad_link(pad, dropPad);
        gst_object_unref(dropPad);
        return;
    }
    // at full volume: Sailfish's stream restore starts the "phone" role
    // 15 dB down, the far end was barely audible. On a low-latency output
    // a short buffer: what the player holds is heard that much later
    // (pulsesink's own 200 ms left about 100 ms in PulseAudio there); and
    // not synced to the clock: the jitter buffer in front already paces
    // the sound, and a synced sink kept blocking there (the clock is the
    // microphone's), so the leaky queue dropped buffers. On the policy's
    // media output the player stays as it was: there PulseAudio holds the
    // same whatever it asks, and the short unsynced one ran dry (docs/CALLS.md)
    const bool fast = v->m_lowLatencyOut.load();
    const Player player = playerFor(fast, v->m_testPlayMs, v->m_testQueueMs);
    const QString sink = v->m_testTone
            ? QStringLiteral("fakesink sync=false")
            : QStringLiteral("pulsesink volume=1.0 buffer-time=%1 latency-time=%2 sync=%3 stream-properties=\"props,media.role=(string)phone\"")
                  .arg(player.bufferUs).arg(qint64(Keys::kVoipPlayPeriodMs) * 1000)
                  .arg(player.sync ? QStringLiteral("true") : QStringLiteral("false"));
    if (!v->m_testTone)
        qInfo() << "voip: the far end's player for" << (fast ? "the low-latency output" : "the policy's output") << player.bufferUs / 1000 << "ms";
    // with echo cancelling, what is played also goes to Speex as the echo
    // to take out of the microphone
    const QString ref = v->m_aec
            ? QStringLiteral(" far. ! queue ! audioconvert ! audioresample ! "
                             "audio/x-raw,format=S16LE,rate=%1,channels=1,layout=interleaved ! "
                             "appsink name=farref emit-signals=true sync=false").arg(Keys::kVoipAecRate)
            : QString();
    // leaky: while the phone switches its audio to the call, the player
    // can stall for seconds; what arrives meanwhile is dropped instead of
    // played in order afterwards, seconds late (the author's first calls).
    // In front of the unsynced player shorter: nothing else drains it
    const QString leaky = QStringLiteral("queue name=%1 leaky=downstream max-size-buffers=0 max-size-bytes=0 max-size-time=%2");
    const QString desc = QStringLiteral(
            "%4 ! rtpopusdepay ! opusdec ! audioconvert ! audioresample ! volume name=farvol mute=%6 ! "
            "level interval=%1 post-messages=true ! tee name=far ! %5 ! %2%3")
            .arg(qint64(Keys::kVoipLevelMs) * 1000000)
            .arg(sink, ref, leaky.arg(QStringLiteral("rtpq")).arg(qint64(Keys::kVoipQueueMs) * 1000000),
                 leaky.arg(QStringLiteral("playq")).arg(qint64(v->m_testTone ? Keys::kVoipQueueMs : player.queueMs) * 1000000))
            // held meanwhile (GStreamer's thread; the GUI thread's flag, set before)
            .arg(v->m_held ? QStringLiteral("true") : QStringLiteral("false"));
    GError *err = nullptr;
    GstElement *bin = gst_parse_bin_from_description(desc.toUtf8().constData(), TRUE, &err);
    if (err) {
        const QString what = QString::fromUtf8(err->message);
        g_error_free(err);
        if (bin)
            gst_object_unref(bin);
        QMetaObject::invokeMethod(v, "onMediaError", Qt::QueuedConnection, Q_ARG(QString, what), Q_ARG(int, v->m_pipeGen.load()));
        return;
    }
    for (const char *name : { "rtpq", "playq" }) {
        GstElement *q = gst_bin_get_by_name(GST_BIN(bin), name);
        g_signal_connect(q, "overrun", G_CALLBACK(&Voip::onDownlinkOverrun), v);
        gst_object_unref(q);
    }
    if (v->m_aec) {
        GstElement *far = gst_bin_get_by_name(GST_BIN(bin), "farref");
        if (far && GST_IS_APP_SINK(far))
            g_signal_connect(far, "new-sample", G_CALLBACK(&Voip::onFarSample), v);
        if (far)
            gst_object_unref(far);
    }
    gst_bin_add(GST_BIN(v->m_pipe), bin);
    gst_element_sync_state_with_parent(bin);
    GstPad *sinkPad = gst_element_get_static_pad(bin, "sink");
    if (gst_pad_link(pad, sinkPad) != GST_PAD_LINK_OK)
        QMetaObject::invokeMethod(v, "onMediaError", Qt::QueuedConnection, Q_ARG(QString, QStringLiteral("the far end's audio does not link")), Q_ARG(int, v->m_pipeGen.load()));
    gst_object_unref(sinkPad);
    if (!v->m_testTone)
        QMetaObject::invokeMethod(v, "farAudioStarted", Qt::QueuedConnection);
}

// The far end's video: VP8 (or H.264 where the far end sends that and the
// phone has a decoder), decoded to I420 for its VideoOutput. Waiting for a
// key frame and asking for one after a loss, so a lost one shows as a
// short pause instead of a broken picture. One stream; another goes to a
// fakesink.
void Voip::linkFarVideo(Voip *v, GstPad *pad, const GstCaps *caps)
{
    const gchar *enc = caps && gst_caps_get_size(caps) > 0
            ? gst_structure_get_string(gst_caps_get_structure(caps, 0), "encoding-name") : nullptr;
    const bool h264 = enc && g_ascii_strcasecmp(enc, "H264") == 0;
    QString decode;
    if (h264 && haveElement("avdec_h264"))
        decode = QStringLiteral("rtph264depay name=depay ! h264parse ! avdec_h264");
    else if (!enc || g_ascii_strcasecmp(enc, "VP8") == 0)
        decode = QStringLiteral("rtpvp8depay name=depay ! vp8dec threads=2");
    GstElement *bin = nullptr;
    if (!decode.isEmpty() && v->m_farVideoLinked.testAndSetOrdered(0, 1)) {
        const QString desc = QStringLiteral("queue ! %1 ! videoconvert ! video/x-raw,format=I420 ! "
                                            "appsink name=farvideo emit-signals=true sync=false async=false max-buffers=1 drop=true")
                .arg(decode);
        GError *err = nullptr;
        bin = gst_parse_bin_from_description(desc.toUtf8().constData(), TRUE, &err);
        if (err) {
            qWarning() << "voip: far video:" << err->message;
            g_error_free(err);
            if (bin)
                gst_object_unref(bin);
            bin = nullptr;
        }
    }
    if (!bin) {
        qInfo() << "voip: a video stream from the far end not shown," << (enc ? enc : "no caps");
        GstElement *drop = gst_element_factory_make("fakesink", nullptr);
        if (!drop)
            return;
        g_object_set(drop, "sync", FALSE, "async", FALSE, nullptr);
        gst_bin_add(GST_BIN(v->m_pipe), drop);
        gst_element_sync_state_with_parent(drop);
        GstPad *dropPad = gst_element_get_static_pad(drop, "sink");
        gst_pad_link(pad, dropPad);
        gst_object_unref(dropPad);
        return;
    }
    GstElement *depay = gst_bin_get_by_name(GST_BIN(bin), "depay");
    setIfThere(depay, "request-keyframe", TRUE);
    setIfThere(depay, "wait-for-keyframe", TRUE);
    gst_object_unref(depay);
    GstElement *sink = gst_bin_get_by_name(GST_BIN(bin), "farvideo");
    g_signal_connect(sink, "new-sample", G_CALLBACK(&Voip::onRemoteFrame), v);
    gst_object_unref(sink);
    gst_bin_add(GST_BIN(v->m_pipe), bin);
    gst_element_sync_state_with_parent(bin);
    GstPad *sinkPad = gst_element_get_static_pad(bin, "sink");
    if (gst_pad_link(pad, sinkPad) != GST_PAD_LINK_OK)
        qWarning() << "voip: the far end's video does not link";
    gst_object_unref(sinkPad);
    qInfo() << "voip: the far end's video," << (h264 ? "H.264" : "VP8");
}

int Voip::dropAll(GstPad *, GstPadProbeInfo *, void *)
{
    return GST_PAD_PROBE_DROP;
}

int Voip::dropEos(GstPad *, GstPadProbeInfo *info, void *)
{
    GstEvent *ev = GST_PAD_PROBE_INFO_EVENT(info);
    return ev && GST_EVENT_TYPE(ev) == GST_EVENT_EOS ? GST_PAD_PROBE_DROP : GST_PAD_PROBE_OK;
}

int Voip::onRemoteFrame(GstElement *sink, void *self)
{
    GstSample *sample = gst_app_sink_pull_sample(GST_APP_SINK(sink));
    if (sample) {
        static_cast<Voip *>(self)->m_remoteFrames->push(sample);
        gst_sample_unref(sample);
    }
    return GST_FLOW_OK;
}

int Voip::onLocalFrame(GstElement *sink, void *self)
{
    GstSample *sample = gst_app_sink_pull_sample(GST_APP_SINK(sink));
    if (sample) {
        static_cast<Voip *>(self)->m_localFrames->push(sample);
        gst_sample_unref(sample);
    }
    return GST_FLOW_OK;
}

// ---- echo cancelling (Speex), on GStreamer's threads ---------------------

// and with pts, when it was captured (the running time, -1 unknown)
static QByteArray takeSample(GstElement *sink, qint64 *pts = nullptr)
{
    QByteArray out;
    GstSample *sample = gst_app_sink_pull_sample(GST_APP_SINK(sink));
    if (!sample)
        return out;
    GstBuffer *buf = gst_sample_get_buffer(sample);
    if (pts) {
        *pts = -1;
        const GstSegment *segment = gst_sample_get_segment(sample);
        if (buf && segment && GST_BUFFER_PTS_IS_VALID(buf)) {
            const GstClockTime t = gst_segment_to_running_time(segment, GST_FORMAT_TIME, GST_BUFFER_PTS(buf));
            if (GST_CLOCK_TIME_IS_VALID(t))
                *pts = qint64(t);
        }
    }
    GstMapInfo map;
    if (buf && gst_buffer_map(buf, &map, GST_MAP_READ)) {
        out = QByteArray(reinterpret_cast<const char *>(map.data), int(map.size));
        gst_buffer_unmap(buf, &map);
    }
    gst_sample_unref(sample);
    return out;
}

// What the far end says, as it goes to the loudspeaker: Speex's echo
// reference, queued until the microphone's next frame takes it. It comes
// in bursts (the network); the queue is kept short, so the echo in the
// microphone stays within what the canceller learns (kVoipAecTailMs).
int Voip::onFarSample(GstElement *sink, void *self)
{
    Voip *v = static_cast<Voip *>(self);
    const QByteArray data = takeSample(sink);
    QMutexLocker lock(&v->m_aecLock);
    if (!v->m_echo)
        return GST_FLOW_OK;
    AecFrames::queueFar(v->m_farIn, data, AecFrames::farQueueBytes());
    return GST_FLOW_OK;
}

// the microphone: the echo out, then noise suppression, on to the encoder
int Voip::onMicSample(GstElement *sink, void *self)
{
    Voip *v = static_cast<Voip *>(self);
    qint64 pts = -1;
    const QByteArray data = takeSample(sink, &pts);
    QByteArray clean;
    qint64 cleanPts = -1;
    bool discont = false;
    {
        QMutexLocker lock(&v->m_aecLock);
        if (!v->m_echo || !v->m_aecSrc)
            return GST_FLOW_OK;
        // no capture time at all (not seen): the clock's, at the start
        if (pts < 0 && v->m_micClock.base < 0) {
            GstClock *clock = gst_element_get_clock(sink);
            pts = clock ? qint64(gst_clock_get_time(clock) - gst_element_get_base_time(sink)) : 0;
            if (clock)
                gst_object_unref(clock);
        }
        if (v->m_micClock.captured(pts, data.size(), v->m_micIn))
            v->m_micGaps.ref();
        v->m_micIn += data;
        // each microphone frame with one frame of the far end (silence
        // when none came): the two in step, whatever the network does
        clean = AecFrames::pair(v->m_micIn, v->m_farIn, AecFrames::frameBytes(), [v](const char *mic, const char *far, char *out) {
            speex_echo_cancellation(v->m_echo, reinterpret_cast<const spx_int16_t *>(mic),
                                    reinterpret_cast<const spx_int16_t *>(far), reinterpret_cast<spx_int16_t *>(out));
            speex_preprocess_run(v->m_denoise, reinterpret_cast<spx_int16_t *>(out));
        });
        if (!clean.isEmpty()) {
            cleanPts = v->m_micClock.ptsOf(clean, v->m_micIn);
            discont = v->m_micClock.discont;
            v->m_micClock.discont = false;
        }
    }
    if (clean.isEmpty())
        return GST_FLOW_OK;
    GstBuffer *buf = gst_buffer_new_allocate(nullptr, gsize(clean.size()), nullptr);
    gst_buffer_fill(buf, 0, clean.constData(), gsize(clean.size()));
    GST_BUFFER_PTS(buf) = GstClockTime(cleanPts);
    GST_BUFFER_DURATION(buf) = GstClockTime(AecFrames::Clock::ns(clean.size() / 2));
    if (discont)
        GST_BUFFER_FLAG_SET(buf, GST_BUFFER_FLAG_DISCONT);
    gst_app_src_push_buffer(GST_APP_SRC(v->m_aecSrc), buf);
    return GST_FLOW_OK;
}

void Voip::onUplinkOverrun(GstElement *, void *self)
{
    static_cast<Voip *>(self)->m_dropsUp.ref();
}

void Voip::onDownlinkOverrun(GstElement *, void *self)
{
    static_cast<Voip *>(self)->m_dropsDown.ref();
}

void Voip::onStatsReply(GstPromise *promise, void *self)
{
    int in = 0, out = 0;
    // the selected pair's types; ids only to match (they hold addresses)
    QHash<QString, QString> types;
    QString localId, remoteId;
    if (gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED) {
        const GstStructure *reply = gst_promise_get_reply(promise);
        const int n = reply ? gst_structure_n_fields(reply) : 0;
        for (int i = 0; i < n; ++i) {
            const GValue *val = gst_structure_get_value(reply, gst_structure_nth_field_name(reply, i));
            if (!GST_VALUE_HOLDS_STRUCTURE(val))
                continue;
            const GstStructure *s = gst_value_get_structure(val);
            GstWebRTCStatsType type;
            if (!gst_structure_get(s, "type", GST_TYPE_WEBRTC_STATS_TYPE, &type, nullptr))
                continue;
            if (type == GST_WEBRTC_STATS_LOCAL_CANDIDATE || type == GST_WEBRTC_STATS_REMOTE_CANDIDATE) {
                const gchar *id = gst_structure_get_string(s, "id");
                const gchar *kind = gst_structure_get_string(s, "candidate-type");
                if (id && kind)
                    types.insert(QString::fromUtf8(id), QString::fromUtf8(kind));
                continue;
            }
            if (type == GST_WEBRTC_STATS_CANDIDATE_PAIR || type == GST_WEBRTC_STATS_TRANSPORT) {
                const gchar *l = gst_structure_get_string(s, "local-candidate-id");
                const gchar *r = gst_structure_get_string(s, "remote-candidate-id");
                if (!l) l = gst_structure_get_string(s, "selected-candidate-pair-local-id");
                if (!r) r = gst_structure_get_string(s, "selected-candidate-pair-remote-id");
                if (l && r) {
                    localId = QString::fromUtf8(l);
                    remoteId = QString::fromUtf8(r);
                }
                continue;
            }
            guint64 packets = 0;
            if (type == GST_WEBRTC_STATS_INBOUND_RTP && gst_structure_get_uint64(s, "packets-received", &packets))
                in += int(packets);
            else if (type == GST_WEBRTC_STATS_OUTBOUND_RTP && gst_structure_get_uint64(s, "packets-sent", &packets))
                out += int(packets);
        }
    }
    gst_promise_unref(promise);
    Voip *v = static_cast<Voip *>(self);
    const QString pair = types.contains(localId) && types.contains(remoteId)
            ? types.value(localId) + QLatin1Char('/') + types.value(remoteId) : QString();
    QMetaObject::invokeMethod(v, "onStats", Qt::QueuedConnection, Q_ARG(int, in), Q_ARG(int, out), Q_ARG(QString, pair),
                              Q_ARG(int, v->m_pipeGen.load()));
}

// the bus runs on the main loop (Qt's glib dispatcher)
int Voip::onBusMessage(GstBus *, GstMessage *msg, void *self)
{
    Voip *v = static_cast<Voip *>(self);
    switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_ERROR: {
        GError *err = nullptr;
        gst_message_parse_error(msg, &err, nullptr);
        const QString what = QString::fromUtf8(err ? err->message : "unknown");
        if (err)
            g_error_free(err);
        v->onMediaError(QStringLiteral("%1: %2").arg(QString::fromUtf8(GST_OBJECT_NAME(msg->src)), what), v->m_pipeGen.load());
        break;
    }
    case GST_MESSAGE_WARNING: {
        // a source that cannot keep up ("Can't record audio fast enough",
        // samples dropped) and the like; a burst of them makes one line,
        // the stats line counts them all
        ++v->m_warnings;
        const qint64 now = nowMs();
        if (now - v->m_lastWarnLog < Keys::kVoipStatsMs)
            break;
        v->m_lastWarnLog = now;
        GError *err = nullptr;
        gchar *debug = nullptr;
        gst_message_parse_warning(msg, &err, &debug);
        QString line = QStringLiteral("voip: warning from %1: %2").arg(QString::fromUtf8(GST_OBJECT_NAME(msg->src)),
                                                                        QString::fromUtf8(err ? err->message : "unknown"));
        // the debug text's last line is its detail (file, function and
        // element path come before it)
        const QString detail = QString::fromUtf8(debug ? debug : "").section(QLatin1Char('\n'), -1).trimmed();
        if (!detail.isEmpty())
            line += QStringLiteral(" (%1)").arg(detail);
        qInfo().noquote() << line;
        if (err)
            g_error_free(err);
        g_free(debug);
        break;
    }
    case GST_MESSAGE_ELEMENT: {
        const GstStructure *s = gst_message_get_structure(msg);
        if (s && gst_structure_has_name(s, "level")) {
            const GValue *rms = gst_structure_get_value(s, "rms");
            double db = -100;
            // level gives a GValueArray (deprecated in GLib, still what it sends)
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
            if (rms && GST_VALUE_HOLDS_ARRAY(rms) && gst_value_array_get_size(rms) > 0) {
                db = g_value_get_double(gst_value_array_get_value(rms, 0));
            } else if (rms && G_VALUE_HOLDS(rms, g_value_array_get_type())) {
                GValueArray *a = static_cast<GValueArray *>(g_value_get_boxed(rms));
                if (a && a->n_values > 0)
                    db = g_value_get_double(g_value_array_get_nth(a, 0));
            }
G_GNUC_END_IGNORE_DEPRECATIONS
            v->onRemoteLevel(db);
        }
        break;
    }
    default:
        break;
    }
    return TRUE;
}

// ---- back on this thread --------------------------------------------------

void Voip::onOfferCreated(const QString &sdp, int gen)
{
    if (gen != m_pipeGen.load())
        return;   // from a pipeline that is gone
    if (sdp.isEmpty() || m_state != QLatin1String("outgoing")) {
        if (sdp.isEmpty())
            finish(QStringLiteral("user_media_failed"), false);
        return;
    }
    // webrtcbin should gather only relays then; what it finds anyway stays here
    QString out = m_relayOnly ? relayOnlySdp(sdp) : sdp;
    if (m_dtmfPt > 0)
        out = withTelephoneEvent(out, m_dtmfPt);
    if (m_video)
        out = withMediaMsid(out);
    m_localSdp = out;
    QVariantMap content{ { "lifetime", m_inviteLifetime },
                         { "offer", QVariantMap{ { "type", "offer" }, { "sdp", out } } } };
    if (!m_invitee.isEmpty())
        content.insert("invitee", m_invitee);
    insertMetadata(content);
    send(QStringLiteral("m.call.invite"), content);
    // the far end rings for the lifetime from the invite's server time; an
    // answer sent in time may arrive a little later
    m_inviteTimer.start(m_inviteLifetime + Keys::kVoipAnswerGraceMs);
}

// The core sends each command on its own, so a candidates event could
// overtake the invite or answer it belongs to, and the far end would drop
// it as a call it does not know: candidates wait until the core says the
// invite or answer is out.
void Voip::handleSent(const QVariantMap &ev)
{
    const QString type = ev.value("type").toString();
    if (type == QLatin1String("m.call.hangup") && ev.value("call_id").toString() == m_callId)
        emit hangupSent();
    if (ev.value("call_id").toString() != m_callId || m_state == QLatin1String("idle"))
        return;
    if (type == QLatin1String("m.call.invite") || type == QLatin1String("m.call.answer")) {
        m_descSent = true;
        if (!m_localCandidates.isEmpty() && !m_candidateTimer.isActive())
            m_candidateTimer.start();
    }
}

// our answer: the call's (m.call.answer), or later one to the far end's
// renegotiation (m.call.negotiate)
void Voip::onAnswerCreated(const QString &sdp, int gen)
{
    if (gen != m_pipeGen.load())
        return;
    if (m_state != QLatin1String("connecting") && m_state != QLatin1String("connected"))
        return;
    const bool first = !m_offerer && !m_answerSent;
    if (sdp.isEmpty()) {
        if (first)
            finish(QStringLiteral("ice_failed"), true, QStringLiteral("ice_failed"));
        else
            qWarning() << "voip: no answer to the renegotiation";
        return;
    }
    QString out = m_relayOnly ? relayOnlySdp(sdp) : sdp;
    if (m_dtmfPt > 0 && m_remoteDtmf)
        out = withTelephoneEvent(out, m_dtmfPt);
    if (m_video)
        out = withMediaMsid(out);
    m_localSdp = out;
    QVariantMap content;
    insertMetadata(content);
    if (first) {
        m_answerSent = true;
        content.insert("answer", QVariantMap{ { "type", "answer" }, { "sdp", out } });
        send(QStringLiteral("m.call.answer"), content);
    } else {
        content.insert("description", QVariantMap{ { "type", "answer" }, { "sdp", out } });
        content.insert("lifetime", m_inviteLifetime);
        send(QStringLiteral("m.call.negotiate"), content);
    }
}

// our renegotiation's offer (the camera added)
void Voip::onNegotiateCreated(const QString &sdp, int gen)
{
    if (gen != m_pipeGen.load())
        return;
    if (m_state != QLatin1String("connecting") && m_state != QLatin1String("connected"))
        return;
    if (sdp.isEmpty()) {
        qWarning() << "voip: no offer for the renegotiation";
        m_makingOffer = false;
        emit changed();
        return;
    }
    QString out = m_relayOnly ? relayOnlySdp(sdp) : sdp;
    if (m_dtmfPt > 0)
        out = withTelephoneEvent(out, m_dtmfPt);
    if (m_video)
        out = withMediaMsid(out);
    m_localSdp = out;
    QVariantMap content{ { "description", QVariantMap{ { "type", "offer" }, { "sdp", out } } },
                         { "lifetime", m_inviteLifetime } };
    insertMetadata(content);
    send(QStringLiteral("m.call.negotiate"), content);
}

void Voip::onIceCandidate(int mline, const QString &candidate, int gen)
{
    if (gen != m_pipeGen.load())
        return;
    if (m_state == QLatin1String("idle"))
        return;
    if (!candidate.isEmpty())
        ++m_localTypes[candidateType(candidate)];
    if (m_relayOnly && !isRelayCandidate(candidate))
        return;
    m_localCandidates << QVariantMap{ { "candidate", candidate }, { "sdpMLineIndex", mline } };
    // not before the invite or answer is out (it starts the timer then)
    if (m_descSent && !m_candidateTimer.isActive())
        m_candidateTimer.start();
}

void Voip::onIceGatheringDone(int gen)
{
    if (gen != m_pipeGen.load())
        return;
    // the end of our candidates, as an empty one (VoIP version 1)
    if (m_state == QLatin1String("idle"))
        return;
    logCandidates("gathered");
    m_localCandidates << QVariantMap{ { "candidate", QString() } };
    if (m_descSent && !m_candidateTimer.isActive())
        m_candidateTimer.start();
}

void Voip::onIceState(int state, int gen)
{
    if (gen != m_pipeGen.load())
        return;
    qInfo() << "voip: ICE state" << state;
    if (state == GST_WEBRTC_ICE_CONNECTION_STATE_CONNECTED || state == GST_WEBRTC_ICE_CONNECTION_STATE_COMPLETED
        || state == GST_WEBRTC_ICE_CONNECTION_STATE_FAILED)
        logCandidates(state == GST_WEBRTC_ICE_CONNECTION_STATE_FAILED ? "failed" : "connected");
    if (state == GST_WEBRTC_ICE_CONNECTION_STATE_CONNECTED || state == GST_WEBRTC_ICE_CONNECTION_STATE_COMPLETED) {
        m_iceFailTimer.stop();
        if (m_state == QLatin1String("connecting")) {
            m_connectedAt = nowMs();
            setState(QStringLiteral("connected"));
            m_statsTimer.start();
        }
    } else if (state == GST_WEBRTC_ICE_CONNECTION_STATE_FAILED) {
        // not yet the end: the other side's replies may still come (a late
        // answer, a network that is back)
        if (!m_iceFailTimer.isActive())
            m_iceFailTimer.start();
    }
}

void Voip::onRemoteLevel(double rms)
{
    // in the stats line (onStats)
    m_lastLevel = rms;
}

void Voip::onStats(int packetsIn, int packetsOut, const QString &pair, int gen)
{
    if (gen != m_pipeGen.load())
        return;
    if (pair != m_pairTypes || !m_pairLogged) {
        m_pairLogged = true;
        m_pairTypes = pair;
        qInfo().noquote() << "voip: ICE pair" << (pair.isEmpty() ? QStringLiteral("unknown") : pair);
    }
    // every kVoipStatsLogMs, and at once when something went wrong (one
    // line every 2 s was most of a call's log)
    const bool stalled = m_packetsIn > 0 && packetsIn == m_packetsIn;
    m_packetsIn = packetsIn;
    m_packetsOut = packetsOut;
    const QString trouble = QStringLiteral("%1 %2 %3 %4").arg(m_dropsUp.load()).arg(m_dropsDown.load())
            .arg(m_micGaps.load()).arg(m_warnings);
    const qint64 now = nowMs();
    if (!statsLineDue(now - m_lastStatsLog, trouble != m_statsTrouble, stalled != m_statsStalled))
        return;
    m_lastStatsLog = now;
    m_statsTrouble = trouble;
    m_statsStalled = stalled;
    // what waits in front of the player: the far end heard that much later
    guint64 queued = 0;
    if (GstElement *q = m_pipe ? gst_bin_get_by_name(GST_BIN(m_pipe), "playq") : nullptr) {
        g_object_get(q, "current-level-time", &queued, nullptr);
        gst_object_unref(q);
    }
    qInfo() << "voip: packets in" << packetsIn << "out" << packetsOut << "dropped up" << m_dropsUp.load()
            << "down" << m_dropsDown.load() << "mic gaps" << m_micGaps.load() << "warnings" << m_warnings
            << "far end level" << qRound(m_lastLevel) << "dB" << "player queue" << int(queued / 1000000) << "ms"
            << (stalled ? "stalled" : "");
    if (m_video)
        qInfo() << "voip: video frames in" << m_remoteFrames->frames() << "camera" << m_localFrames->frames();
}

void Voip::onMediaError(const QString &what, int gen)
{
    if (gen != m_pipeGen.load())
        return;
    qWarning().noquote() << "voip: media error" << what;
    if (m_state != QLatin1String("idle"))
        finish(QStringLiteral("user_media_failed"), true, QStringLiteral("user_media_failed"));
}
