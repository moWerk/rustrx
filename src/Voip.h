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
#pragma once

#include "AecFrames.h"
#include "Keys.h"

#include <QByteArray>
#include <QMap>
#include <QAtomicInt>
#include <QMutex>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

typedef struct _GstElement GstElement;
typedef struct _GstPromise GstPromise;
typedef struct _GstPad GstPad;
typedef struct _GstPadProbeInfo GstPadProbeInfo;
typedef struct _GstBus GstBus;
typedef struct _GstMessage GstMessage;
typedef struct _GstCaps GstCaps;
typedef struct _GstWebRTCRTPTransceiver GstWebRTCRTPTransceiver;
typedef struct SpeexEchoState_ SpeexEchoState;
typedef struct SpeexPreprocessState_ SpeexPreprocessState;
class CallKeepAlive;
class VideoFrames;

// One-to-one calls the classic Matrix way (m.call.invite, answer,
// candidates, select_answer, hangup, reject; VoIP version 1), with
// GStreamer's webrtcbin for the media: the same ICE, DTLS and SRTP every
// WebRTC client speaks, so Element and nheko can call Rustrx and back.
// The events are ordinary room events, encrypted in encrypted rooms like
// any message. The core only carries them ("voip_send" out, "voip" in)
// and fetches the server's TURN credentials; the call itself is here.
//
// One call at a time: Opus from the microphone, played back on the
// phone's call route; in a video call (0.8.9) also VP8 from the camera and
// the far end's video into a VideoOutput (VideoFrames).
class Voip : public QObject
{
    Q_OBJECT
    // "idle", "incoming" (ringing here), "outgoing" (ringing there),
    // "connecting" (answered, media not up yet), "connected"
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString roomId READ roomId NOTIFY changed)
    Q_PROPERTY(QString peerName READ peerName NOTIFY changed)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY changed)
    // heard on the loudspeaker instead of the earpiece (every call starts on the earpiece)
    Q_PROPERTY(bool speaker READ speaker WRITE setSpeaker NOTIFY changed)
    // when the media came up (ms since the epoch), 0 before
    Q_PROPERTY(qint64 connectedAt READ connectedAt NOTIFY changed)
    // why the last call ended: "", "hangup", "rejected", "answered_elsewhere",
    // "invite_timeout", "ice_failed", "user_media_failed", "send_failed",
    // "replaced" (a quiet ring that gave way to one that rings)
    Q_PROPERTY(QString endReason READ endReason NOTIFY changed)
    // the call came in a room whose "Ring me in this room" is off (the
    // core's `ring`): its notification only, with no ringtone and no call page
    Q_PROPERTY(bool quiet READ quiet NOTIFY changed)
    // a video call: the invite or a renegotiation has a video m-line
    Q_PROPERTY(bool video READ video NOTIFY changed)
    // our camera sends (in a video call only); off closes the camera
    Q_PROPERTY(bool camera READ camera WRITE setCamera NOTIFY changed)
    // the front camera (the start of every call), else the back one
    Q_PROPERTY(bool frontCamera READ frontCamera NOTIFY changed)
    // the phone has a camera we can switch (droidcamsrc): front and back
    Q_PROPERTY(bool canSwitchCamera READ canSwitchCamera CONSTANT)
    // the far end said its camera is off (sdp_stream_metadata)
    Q_PROPERTY(bool remoteVideoMuted READ remoteVideoMuted NOTIFY changed)
    // video shows (our camera, or the far end's while it has not said it is
    // off): the sound is on the loudspeaker meanwhile, the screen never dark
    Q_PROPERTY(bool videoActive READ videoActive NOTIFY changed)
    // a renegotiation of ours waits for its answer: the camera button waits too
    Q_PROPERTY(bool negotiating READ negotiating NOTIFY changed)
    // VideoOutput sources: the far end's video and our own camera
    Q_PROPERTY(QObject *remoteVideo READ remoteVideo CONSTANT)
    Q_PROPERTY(QObject *localVideo READ localVideo CONSTANT)
    // a classic call; NativeCall says true (VoipPage shows either)
    Q_PROPERTY(bool native READ native CONSTANT)
    // we hold the call (MSC2746's hold, as matrix-js-sdk does it: a
    // renegotiation that sends only); our microphone and the far end's
    // sound are off until it is taken back
    Q_PROPERTY(bool held READ held WRITE setHeld NOTIFY changed)
    // the far end holds it: its offer receives nothing from us
    // (sendonly or inactive); our microphone is off meanwhile
    Q_PROPERTY(bool heldByPeer READ heldByPeer NOTIFY changed)
    // the far end takes key presses (RFC 4733 telephone-event in both
    // descriptions): the dial pad
    Q_PROPERTY(bool canDial READ canDial NOTIFY changed)

public:
    explicit Voip(QObject *parent = nullptr);
    ~Voip() override;

    QString state() const { return m_state; }
    QString roomId() const { return m_roomId; }
    QString peerName() const { return m_peerName; }
    bool muted() const { return m_muted; }
    void setMuted(bool on);
    bool speaker() const { return m_speaker; }
    void setSpeaker(bool on);
    qint64 connectedAt() const { return m_connectedAt; }
    QString endReason() const { return m_endReason; }
    bool quiet() const { return m_quiet; }
    bool video() const { return m_video; }
    bool camera() const { return m_camera; }
    void setCamera(bool on);
    bool frontCamera() const { return m_frontCamera; }
    bool canSwitchCamera() const;
    bool remoteVideoMuted() const { return m_remoteVideoMuted; }
    bool negotiating() const { return m_makingOffer; }
    bool videoActive() const;
    QObject *remoteVideo() const;
    QObject *localVideo() const;
    VideoFrames *remoteFrames() const { return m_remoteFrames; }
    VideoFrames *localFrames() const { return m_localFrames; }
    bool native() const { return false; }
    bool held() const { return m_held; }
    void setHeld(bool on);
    bool heldByPeer() const { return m_heldByPeer; }
    bool canDial() const { return m_dtmfPt > 0 && m_dtmfAgreed; }
    // a key of the dial pad (0-9, *, #, A-D) to the far end, as a
    // telephone-event of about 160 ms
    Q_INVOKABLE void dial(const QString &key);
    // our offers carry telephone-event (the dial pad where the far end
    // takes it too), as Element's do: on by default (0.9.3, the author),
    // so the pad works between two Rustrx phones; off only in tests (a far
    // end without it)
    void setOfferDtmf(bool on) { m_offerDtmf = on; }
    // a key's RFC 4733 event number, -1 for none
    static int dtmfEvent(QChar key);
    // the audio m-line's telephone-event at 48 kHz (the rate of Opus and
    // of our rtpdtmfsrc; a browser offers an 8 kHz one too), -1 for none
    static int telephoneEventPt(const QString &sdp);
    // the SDP with telephone-event (payload pt) in its audio m-line
    static QString withTelephoneEvent(const QString &sdp, int pt);
    // the last call ended as "answered_elsewhere" because another device of
    // ours declined it (a reject or hangup), not answered it: a missed call
    Q_INVOKABLE bool declinedElsewhere() const { return m_declinedElsewhere; }

    void setOwnUserId(const QString &id) { m_ownUserId = id; }

    // call someone in a room (a direct chat: invitee is the other person)
    // video: with our camera on, offering VP8 beside Opus
    Q_INVOKABLE void place(const QString &roomId, const QString &invitee, const QString &peerName, bool video = false);
    // camera: our own video too (a video call only); without it the far
    // end's video still comes, and the camera can be turned on later
    Q_INVOKABLE void answer(bool camera = false);
    Q_INVOKABLE void reject();
    Q_INVOKABLE void hangup();
    // the other camera (front or back), the call goes on
    Q_INVOKABLE void switchCamera();

    // tests: a tone instead of the microphone, and the far end's level and
    // packet counts in the log and in status(); for the next call only
    void setTestTone(bool on, int hz = 440) { m_testTone = on; m_toneHz = hz; }
    // tests: the tone's kind, audiotestsrc's "sine", "ticks", "pink-noise"
    // (an echo canceller cancels a steady sine at any delay, noise only
    // at the right one); and the player's buffer (ms, 0: the usual,
    // Keys::kVoipPlayBufferMs); both for the next call only
    void setTestWave(const QString &wave) { m_toneWave = wave; }
    void setTestPlayBuffer(int ms) { m_testPlayMs = ms; }
    void setTestPlayQueue(int ms) { m_testQueueMs = ms; }
    // tests: the tone this late (ms) into the call, as a microphone slow
    // to start; for the next call only
    void setTestMicDelay(int ms) { m_testMicDelayMs = ms; }
    // the call plays through a low-latency output (CallRoute): the far
    // end's player then holds little and leaves the pacing to the jitter
    // buffer; elsewhere it stays as it always was
    void setLowLatencyOutput(bool on) { m_lowLatencyOut.store(on ? 1 : 0); }
    // tests: a moving test picture instead of the camera, for the next call
    void setTestVideo(bool on) { m_testVideo = on; }
    // echo cancelling (Speex) on the microphone; on unless a test turns it off
    void setEchoCancelling(bool on) { m_aec = on; }
    // only relay (TURN) candidates: the peer sees the server's address,
    // never this phone's; with no relay to be had the call ends
    void setRelayOnly(bool on) { m_relayOnly = on; }
    // a public STUN server where the homeserver gives no TURN (Keys::kVoipFallbackStun)
    void setFallbackStun(bool on) { m_fallbackStun = on; }
    // the STUN server a call uses: the TURN host's, else the fallback where
    // allowed; none with relay only (STUN would only find the address to hide)
    static QString stunServer(const QStringList &turnUris, bool relayOnly, bool fallback);
    // another call runs (a native one, NativeCall.h): an invite meanwhile is
    // answered busy, as one during a classic call is
    void setOtherCall(bool on) { m_otherCall = on; }
    // tests: the lifetime our next invites carry (Keys::kVoipInviteLifetimeMs)
    void setInviteLifetime(int ms) { m_inviteLifetime = ms; }
    // held from ringing or calling until the call ends (not owned)
    void setKeepAlive(CallKeepAlive *k) { m_keepAlive = k; }
    QVariantMap status() const;
    // tests: the running call's pipeline, or null
    GstElement *pipeline() const { return m_pipe; }

    // a TURN uri with credentials as webrtcbin takes it, or "" for one it
    // cannot use; the a=mid of each m-line of an SDP (both for tests too)
    static QString turnUrl(const QString &uri, const QString &user, const QString &pass);
    static QStringList mids(const QString &sdp);
    // a candidate through a relay; an SDP without the others' lines
    static bool isRelayCandidate(const QString &candidate);
    static QString relayOnlySdp(const QString &sdp);
    // a candidate's type (host, srflx, prflx, relay), "" for none or another word;
    // the log counts them, never their addresses
    static QString candidateType(const QString &candidate);
    // the stats line goes into the log (onStats): the first one, then every
    // kVoipStatsLogMs, or at once when a trouble count moved or the far
    // end's packets stopped or came back
    static bool statsLineDue(qint64 sinceLastMs, bool troubleMoved, bool stallChanged)
    {
        return troubleMoved || stallChanged || sinceLastMs >= Keys::kVoipStatsLogMs;
    }
    // the far end's player (pulsesink): its buffer-time (us), whether it
    // syncs to the clock, and the most its leaky queue holds (ms), on a
    // low-latency output or on the policy's (a test's buffer and queue in
    // ms, 0 for the usual)
    struct Player { qint64 bufferUs; bool sync; int queueMs; };
    static Player playerFor(bool lowLatency, int testMs, int testQueueMs = 0)
    {
        const int ms = testMs > 0 ? testMs : lowLatency ? Keys::kVoipPlayBufferMs : Keys::kVoipPlayBufferPolicyMs;
        const int queue = testQueueMs > 0 ? testQueueMs : lowLatency ? Keys::kVoipPlayQueueMs : Keys::kVoipQueueMs;
        return { qint64(ms) * 1000, !lowLatency, queue };
    }
    // the far end's limits: a bigger SDP is refused as one that does not
    // parse, candidates past the cap are dropped (a few dozen is a lot)
    static const int kMaxRemoteSdp = 64 * 1024;
    static const int kMaxRemoteCandidates = 200;
    // a pad's caps the far end's player takes: RTP, audio, Opus
    static bool isFarAudio(const GstCaps *caps);

    // the SDP's payload type for a codec of a media ("video", "VP8"), -1
    // for none; the answerer must use the offer's (Firefox's VP8 is 120)
    static int payloadType(const QString &sdp, const QString &media, const QString &codec);
    // an m-line of this media that is not refused (port 0)
    static bool hasMedia(const QString &sdp, const QString &media);
    // the first audio m-line's direction: "sendrecv", "sendonly",
    // "recvonly" or "inactive" (an m-line that names none sends and receives)
    static QString audioDirection(const QString &sdp);
    // an offer that puts us on hold: it receives nothing from us
    static bool holdsUs(const QString &offerSdp)
    {
        const QString d = audioDirection(offerSdp);
        return d == QLatin1String("sendonly") || d == QLatin1String("inactive");
    }
    // the stream id our SDP names (a=msid, or an a=ssrc's msid): the key
    // of sdp_stream_metadata
    static QString streamId(const QString &sdp);
    // an a=msid line in each m-line that names its stream only in a=ssrc
    static QString withMediaMsid(const QString &sdp);
    // the far end's video muted in an event's sdp_stream_metadata (stable
    // or MSC3077 key): 1 muted, 0 not, -1 nothing said
    static int metadataVideoMuted(const QVariantMap &content);
    // videoflip's method that turns a sensor's picture upright (its
    // orientation as Android's HAL gives it: 0, 90, 180, 270)
    static const char *uprightMethod(int sensorOrientation);

    // a ringing invite as it stands, to hand over from the stand-in to the
    // app (which never saw the event), and taken up there; "answer" in it
    // answers at once (Answer was pressed in the notification)
    QVariantMap ringing() const;
    // quitting: hang up a running call and wait up to waitMs for it to leave
    void endForQuit(int waitMs);
    void takeRinging(const QVariantMap &invite);

    // from the core
    void handleEvent(const QVariantMap &ev);
    void handleTurn(const QVariantMap &ev);
    // the core sent one of our events ("voip_sent"), or could not
    void handleSent(const QVariantMap &ev);
    void sendFailed();

signals:
    void changed();
    void command(const QVariantMap &cmd);
    // an invite arrived: ring (the UI shows the call and a notification)
    // for ringMs: what is left of its lifetime
    void incoming(const QString &roomId, const QString &roomName, const QString &peerName, int ringMs);
    // the call wants the phone's call audio (from placing to the end)
    void audioNeeded(bool on);
    void speakerChanged(bool on);
    // the far end's audio has a player now (its stream follows shortly)
    void farAudioStarted();
    // the core sent this call's hangup
    void hangupSent();

private slots:
    // from GStreamer's threads, queued onto this one
    void onOfferCreated(const QString &sdp, int gen);
    void onAnswerCreated(const QString &sdp, int gen);
    void onIceCandidate(int mline, const QString &candidate, int gen);
    void onIceGatheringDone(int gen);
    void onIceState(int state, int gen);
    void onRemoteLevel(double rms);
    void onStats(int packetsIn, int packetsOut, const QString &pair, int gen);
    void onMediaError(const QString &what, int gen);
    void onNegotiateCreated(const QString &sdp, int gen);
    void answerWhenReady(int gen);
    // the loudspeaker while video shows, back to the earlier route after
    void rethinkVideoRoute();

private:
    void send(const QString &type, QVariantMap content);
    void applySpeaker(bool on);
    void setState(const QString &state);
    bool startPipeline();
    void stopPipeline();
    void negotiateAsOfferer();
    bool relayMissing();
    void applyRemote(const QString &type, const QString &sdp);
    void addRemoteCandidates(const QVariantList &candidates);
    void flushCandidates();
    void finish(const QString &reason, bool tellPeer, const QString &wireReason = QString());
    void reset();
    QVariant version() const;
    void logCandidates(const char *when) const;
    // video: the encoder's part (camera in, RTP out, the preview beside),
    // the camera's (removed while it is off), the far end's player
    bool addVideoSender(int mline = -1);
    bool addCamera();
    void removeCamera();
    GstWebRTCRTPTransceiver *videoTransceiver() const;
    void addVideoReceiver();
    void offerAgain();
    void applyNegotiate(const QVariantMap &c);
    void sendMetadata();
    void insertMetadata(QVariantMap &content) const;
    // the microphone and the far end's sound as mute, hold and the far
    // end's hold have them; each transceiver's direction for our hold
    void applyAudioGates();
    void setHoldDirections(bool hold);
    void setPadMsid(GstPad *pad) const;
    static void linkFarVideo(Voip *v, GstPad *pad, const GstCaps *caps);
    static int onRemoteFrame(GstElement *sink, void *self);
    static int onLocalFrame(GstElement *sink, void *self);
    static int dropEos(GstPad *pad, GstPadProbeInfo *info, void *);
    static int dropAll(GstPad *pad, GstPadProbeInfo *info, void *);
    static void onNegotiateReply(GstPromise *promise, void *self);

    static void onNegotiationNeeded(GstElement *webrtc, void * self);
    static void onIceCandidateCb(GstElement *webrtc, unsigned mline, char *candidate, void * self);
    static void onPadAdded(GstElement *webrtc, GstPad *pad, void * self);
    static void onIceStateCb(GstElement *webrtc, void * pspec, void * self);
    static void onGatheringCb(GstElement *webrtc, void * pspec, void * self);
    static void onOfferReply(GstPromise *promise, void * self);
    static void onAnswerReply(GstPromise *promise, void * self);
    static void onStatsReply(GstPromise *promise, void * self);
    static int onBusMessage(GstBus *bus, GstMessage *msg, void * self);
    static int onMicSample(GstElement *sink, void *self);
    static int onFarSample(GstElement *sink, void *self);
    static void onUplinkOverrun(GstElement *queue, void *self);
    static void onDownlinkOverrun(GstElement *queue, void *self);

    QString m_ownUserId;
    QString m_state = QStringLiteral("idle");
    QString m_roomId;
    QString m_callId;
    QString m_partyId;          // ours, for this call
    QString m_peerParty;        // the answer we picked, or the caller's
    QString m_peerUser;         // who that is: events of this call from others are ignored
    QString m_invitee;
    QString m_peerName;
    QString m_remoteOffer;
    QVariant m_version;         // the invite's: 0 (a number) or "1"
    bool m_offerer = false;
    bool m_remoteSet = false;
    bool m_descSent = false;    // our invite or answer is out: candidates may follow
    bool m_muted = false;
    bool m_speaker = false;
    bool m_testTone = false;
    int m_toneHz = 440;
    QString m_toneWave;
    int m_testPlayMs = 0;
    int m_testMicDelayMs = 0;
    int m_testQueueMs = 0;
    qint64 m_connectedAt = 0;
    QString m_endReason;
    bool m_declinedElsewhere = false;
    bool m_otherCall = false;
    bool m_quiet = false;
    bool m_held = false;
    bool m_heldByPeer = false;
    bool m_offerDtmf = true;
    bool m_remoteDtmf = false;   // the far end's last offer has our telephone-event
    int m_dtmfPt = 0;            // our telephone-event payload type, 0 none
    bool m_dtmfAgreed = false;   // the far end's description has it too
    QAtomicInt m_dtmfIn;         // telephone-event packets from the far end
    // video
    bool m_video = false;
    bool m_camera = false;
    bool m_frontCamera = true;
    bool m_remoteVideoMuted = false;
    bool m_remoteSeen = false;      // the far end's picture came this call
    bool m_videoRoute = false;      // the loudspeaker is video's now
    bool m_speakerBefore = false;   // the route before it
    bool m_routeTouched = false;    // the user changed the route meanwhile
    int m_aecResets = 0;            // the echo canceller started afresh (a new route)
    bool m_testVideo = false;
    bool m_sendsVideo = false;      // our video sender exists (a pad on webrtcbin)
    bool m_makingOffer = false;     // a renegotiation offer of ours is out
    bool m_answerSent = false;      // our m.call.answer went (later answers are negotiations)
    int m_videoPt = 0;
    int m_opusPt = 0;
    QString m_localSdp;             // our last description, for its stream id
    GstElement *m_camBin = nullptr;
    GstElement *m_encBin = nullptr;
    QAtomicInt m_farVideoLinked;
    QAtomicInt m_offerAsked;        // the invite's offer was asked of webrtcbin once
    VideoFrames *m_remoteFrames = nullptr;
    VideoFrames *m_localFrames = nullptr;
    QString m_streamId;
    QVariantList m_localCandidates;   // waiting to go out in one event
    QVariantList m_remoteCandidates;  // waiting for the remote description
    QStringList m_turnUris;
    QString m_turnUser, m_turnPass;
    bool m_turnAsked = false;
    bool m_waitingForTurn = false;
    bool m_relayOnly = false;
    bool m_fallbackStun = false;

    GstElement *m_pipe = nullptr;
    GstElement *m_webrtc = nullptr;
    GstElement *m_volume = nullptr;   // the microphone's, for mute
    unsigned m_busWatch = 0;
    // the running pipeline's number: its callbacks carry it, and one from
    // a pipeline that was stopped meanwhile (a call ended) is dropped
    QAtomicInt m_pipeGen;

    // echo cancelling: the microphone and the far end in 10 ms frames
    bool m_aec = true;
    GstElement *m_aecSrc = nullptr;
    SpeexEchoState *m_echo = nullptr;
    SpeexPreprocessState *m_denoise = nullptr;
    QMutex m_aecLock;
    QByteArray m_micIn, m_farIn;
    AecFrames::Clock m_micClock;

    QTimer m_candidateTimer;   // batches candidates into one event
    QTimer m_inviteTimer;      // the invite's lifetime
    QTimer m_statsTimer;       // packet counts while connected
    QTimer m_turnTimer;        // stop waiting for TURN credentials
    QTimer m_iceFailTimer;     // failed ICE ends the call after this
    QTimer m_answerWait;       // an answer stops waiting for Opus (answerWhenReady)
    bool m_answerPending = false;   // the far end's offer applied, our answer not yet asked
    double m_lastLevel = -100;
    int m_packetsIn = 0, m_packetsOut = 0;
    int m_candidatesAdded = 0;
    int m_inviteLifetime = Keys::kVoipInviteLifetimeMs;
    // candidate types seen this call, ours as gathered and the far end's
    // (trickled or in its SDP), and the pair ICE took ("local/remote")
    QMap<QString, int> m_localTypes, m_remoteTypes;
    QString m_pairTypes;
    bool m_pairLogged = false;   // once at the first stats, "unknown" where webrtcbin names none
    int m_remoteMlines = 0;     // the remote description's m-lines, 0 before it
    // the far end's audio has its player; another pad goes to a fakesink
    QAtomicInt m_farLinked;
    // our audio pad has carried Opus (a CAPS event), on GStreamer's thread
    QAtomicInt m_opusOut;
    QAtomicInt m_lowLatencyOut;
    // the stats line's last time, its trouble counts, whether packets stalled
    qint64 m_lastStatsLog = 0;
    QString m_statsTrouble;
    bool m_statsStalled = false;
    // sound the leaky queues dropped (before the encoder, before the
    // player), counted on GStreamer's threads; warnings logged sparingly
    QAtomicInt m_dropsUp, m_dropsDown;
    QAtomicInt m_micGaps;   // captured sound missing (AecFrames::Clock)
    qint64 m_lastWarnLog = 0;
    int m_warnings = 0;
    CallKeepAlive *m_keepAlive = nullptr;
    bool m_cpuHeld = false;
};
