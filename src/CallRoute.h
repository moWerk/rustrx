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

#include "CallRoutePlan.h"

#include <QHash>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QWaitCondition>

struct pa_threaded_mainloop;
struct pa_context;
struct pa_operation;
struct pa_time_event;
struct pa_sink_input_info;
struct pa_source_output_info;
struct pa_mainloop_api;
struct pa_card_info;
struct pa_sink_info;
struct pa_source_info;
struct timeval;

// Where a call is heard, on phones with Android's audio (droid): Sailfish's
// audio policy keeps an app's streams on the loudspeaker as media, and
// does not give apps its call mode. During a call this switches the
// phone's card to its communication mode (the one Android VoIP apps use:
// earpiece, and on many phones the phone's own echo cancelling) and puts
// the call where it belongs; afterwards everything goes back as it was.
// The call's streams join the policy's "aliencall" group (App Support's
// calls) by the rule rpm/harbour-rustrx-xpolicy.conf installs, so the
// policy leaves them there, until the app's first Qt Multimedia sound
// (the ringback) puts all its streams in "player" (docs/CALLS.md "The
// earpiece"): the moves below hold in either group. A phone without a communication mode (the
// mainline Pro¹-X) keeps its own profiles for earpiece and loudspeaker,
// and a Bluetooth device in hands-free has a sink and a source of its own
// there: the call's streams and its microphone streams move to them.
// The choices are in CallRoutePlan.h.
//
// Where the call belongs: on what is connected besides the phone, a USB-C
// or wired headset or a Bluetooth device (hands-free where the phone
// offers it, else music mode), on the earpiece without one, on the
// loudspeaker while the speaker button is on. A device that comes during
// the call takes it, one that goes gives it back to the earpiece, and
// choose() moves it between them (the call page's route button). A USB
// device's microphone is used only once chosen for it (setMic, remembered
// by the app): a USB-C dongle reports one whatever is plugged into it.
// Each pass (Op::Apply) reads the cards, the phone's output and input,
// decides, and changes only what differs, so its own changes, which
// PulseAudio reports back, end in a pass that changes nothing. It runs at
// the start, on the buttons, and on each card change and each sink that
// comes or goes during the call: no polling.
//
// The call's own streams play through the card's low-latency output
// (droid's sink.fast; the HAL plays it on the card's route, a USB-C headset
// or hands-free included), a Bluetooth device's own sink in music mode,
// and on mainline follow the card to its new profile's sink: when they
// appear, after every pass, and whenever PulseAudio reports that one of
// them moved (the policy moves the group on a route change of its own).
// follow() is that one step, for any call's streams (callStream in
// CallRoutePlan.h). They need no way back: they end with the call.
//
// Nothing here waits on the GUI thread (audit B7): the calls below queue
// a step and return, and PulseAudio's own thread (a threaded mainloop)
// works the queue in order, each step from its callbacks. A step
// PulseAudio does not finish within Keys::kCallRouteTimeoutMs is given up
// and logged, and the connection is dropped (the next step connects anew;
// during a call one pass follows at once, so the call is watched again).
// The destructor gives a pending restore Keys::kCallRouteQuitWaitMs, then
// stops that thread.
class CallRoute : public QObject
{
    Q_OBJECT
    // what is connected besides the phone during a call: [{ id, kind
    // ("usb", "wired", "bluetooth", "car"), name (the device's own, or ""),
    // mic (whether a microphone choice is offered for it), key (what that
    // choice is remembered by), headsetMic (the choice now) }]; empty
    // outside a call or with nothing connected
    Q_PROPERTY(QVariantList routes READ routes NOTIFY routesChanged)
    // the id the call is on, "" the phone (the earpiece, or the
    // loudspeaker on the speaker button, which goes over any of them)
    Q_PROPERTY(QString current READ current NOTIFY routesChanged)
    // the key of the device the call is on when its microphone was never
    // chosen (the call page asks once; the phone's microphone meanwhile)
    Q_PROPERTY(QString micAsk READ micAsk NOTIFY routesChanged)
    // the call's route is set: its first pass ended (or gave up), so a
    // sound the call makes now plays where the call is heard (the
    // ringback waits for it: its first tone, made before, played on the
    // loudspeaker with a USB-C headset in); false outside a call
    Q_PROPERTY(bool settled READ settled NOTIFY settledChanged)
public:
    explicit CallRoute(QObject *parent = nullptr);
    ~CallRoute() override;

    void setActive(bool on);
    void setSpeaker(bool on);
    // the call to this accessory (an id from routes), "" to the phone
    Q_INVOKABLE void choose(const QString &id);
    // a device's microphone (by its key) for its calls or not; told on
    // through micChosen, for the app to keep
    Q_INVOKABLE void setMic(const QString &key, bool headset);
    // the choices kept: { key: headset }
    void setMics(const QVariantMap &mics);
    // the call's streams that are not yet on the call's sink go there
    void follow();
    // streams of this PulseAudio client name are a call's too, though they
    // carry no call role (a native call's WebRTC audio device)
    void followClient(const QString &app);
    // TEST ONLY (the dev hook): the streams stay on the policy's sink for
    // the next call, to measure against
    void setLowLatency(bool on);

    QVariantList routes() const { return m_routes; }
    QString current() const { return m_current; }
    QString micAsk() const { return m_micAsk; }
    bool settled() const { return m_settled; }

    // tests: no step queued or running
    bool idle();

signals:
    // whether the call's streams play through a low-latency output (droid's
    // sink.fast) from now on; from PulseAudio's thread
    void lowLatencyChanged(bool on);
    void routesChanged();
    void settledChanged();
    void micChosen(const QString &key, bool headset);
    // a pass's outcome, from PulseAudio's thread to the GUI thread's copy
    void passed(const QVariantList &routes, const QString &current, const QString &micAsk);
    // the first pass's end, or the restore's, to the GUI thread's copy
    void settle(bool on);

private:
    enum class Op { Activate, Apply, Restore, Follow };
    enum class Step { Idle, Connecting, Cards, Profile, Sinks, Sources, BtProfile, Port, InPort, CallSink, CallInputs, Move,
                      RestoreProfile, RestoreSinks, RestorePort, RestoreSources, RestoreInPort, RestoreBt,
                      CallSource, CallOutputs, MoveOutput };
    struct Job {
        Job(Op o = Op::Activate) : op(o) {}
        Op op;
        bool setSpeaker = false, speaker = false;
        bool setChoice = false;
        QString chosen;
    };

    void onPassed(const QVariantList &routes, const QString &current, const QString &micAsk);
    void onSettle(bool on);

    // all below run on PulseAudio's thread, or with its lock held
    void enqueue(const Job &job);
    void queue(const Job &job);
    void next();
    void begin();
    void connectPulse();
    void subscribe(bool on);
    void listCards();
    void setProfile();
    void listSinks();
    void listSources();
    void decide();
    void setBtProfile();
    void setPort();
    void setInPort();
    void listCallSink();
    void moveNextInput();
    // mainline: the call's microphone streams to the call's source
    void listCallSource();
    void moveNextOutput();
    void streamsDone();
    void fastOut(bool on);
    void restoreProfile();
    void restorePort();
    void restoreInPort();
    void restoreBt();
    void restored();
    void done();
    void giveUp(const char *why);
    void dropContext();
    void track(pa_operation *op);
    bool ours(const pa_sink_input_info *info) const;
    bool ours(const pa_source_output_info *info) const;

    static void onKick(pa_mainloop_api *api, void *self);
    static void onState(pa_context *ctx, void *self);
    static void onEvent(pa_context *ctx, int type, uint32_t index, void *self);   // a pa_subscription_event_type_t
    static void onEventInput(pa_context *ctx, const pa_sink_input_info *info, int eol, void *self);
    static void onCard(pa_context *ctx, const pa_card_info *info, int eol, void *self);
    static void onSink(pa_context *ctx, const pa_sink_info *info, int eol, void *self);
    static void onSource(pa_context *ctx, const pa_source_info *info, int eol, void *self);
    static void onSuccess(pa_context *ctx, int success, void *self);
    static void onCallSink(pa_context *ctx, const pa_sink_info *info, int eol, void *self);
    static void onCallInput(pa_context *ctx, const pa_sink_input_info *info, int eol, void *self);
    static void onCallSource(pa_context *ctx, const pa_source_info *info, int eol, void *self);
    static void onCallOutput(pa_context *ctx, const pa_source_output_info *info, int eol, void *self);
    static void onTimeout(pa_mainloop_api *api, pa_time_event *e, const struct timeval *tv, void *self);

    // the GUI thread's view
    bool m_active = false;
    QVariantList m_routes;
    QString m_current, m_micAsk;
    bool m_settled = false;

    // PulseAudio's thread (under its lock)
    pa_threaded_mainloop *m_loop = nullptr;
    pa_context *m_ctx = nullptr;
    pa_operation *m_op = nullptr;      // the one request in flight
    pa_time_event *m_timer = nullptr;  // the running step's time limit
    QList<Job> m_queue;
    Job m_job{ Op::Activate };
    Step m_step = Step::Idle;
    bool m_routed = false;             // the call is on our route now
    bool m_routeSpeaker = false;       // the speaker as last asked
    bool m_reapplied = false;          // a pass queued after a give-up mid-call (once a streak)
    QString m_chosen;                  // the accessory asked for (CallRoutePlan::pick), "" the phone
    QStringList m_there;               // the accessories seen at the last pass
    QHash<QString, bool> m_mics;       // setMic's choices, by key

    // what each pass reads
    QList<CallRoutePlan::Card> m_cards;
    QList<uint32_t> m_cardIndexes;     // m_cards' PulseAudio indexes
    QList<CallRoutePlan::BtCard> m_btCards;
    QHash<QString, uint32_t> m_btCardIndex; // a Bluetooth card's index by its name
    CallRoutePlan::Sink m_out;         // the phone's output (the sink with the earpiece)
    CallRoutePlan::Source m_in;        // the phone's microphone input
    CallRoutePlan::Route m_route;      // the pass's decision
    QString m_portName;                // the port or profile being set (for the log)
    QString m_lastHeard;               // the route last logged

    // the call's card, and what was there before the call
    uint32_t m_cardIndex = uint32_t(-1);    // PA_INVALID_INDEX
    QString m_card, m_cardProfile, m_sink, m_sinkPort, m_source, m_sourcePort;
    QHash<QString, QString> m_btBefore;     // Bluetooth cards' profiles before the call changed them
    // mainline (ALSA UCM): outputs are profiles, the call switches those
    bool m_ucm = false;
    CallRoutePlan::Card m_ucmCard;
    QString m_targetProfile;           // the profile being set

    // the call's streams and the sink they play through
    QList<CallRoutePlan::Output> m_outputs;
    uint32_t m_callSink = uint32_t(-1);    // PA_INVALID_INDEX: none found
    QString m_callSinkName;
    QList<uint32_t> m_inputs;          // our call streams still to move
    QList<uint32_t> m_known;           // our call streams seen this call
    // mainline: the call's microphone streams and the source they record from
    QList<CallRoutePlan::Input> m_sources;
    uint32_t m_callSource = uint32_t(-1);
    QString m_callSourceName;
    QList<uint32_t> m_micStreams;      // our microphone streams still to move
    QStringList m_clients;             // followClient's names
    int m_moves = 0;                   // moves since the route last changed (a policy that keeps moving them back)
    bool m_saidNoSink = false;         // logged once a route
    bool m_fastOut = false;            // lowLatencyChanged's last
    bool m_lowLatency = true;
    bool m_lowLatencyNext = true;      // setLowLatency's, taken at activation

    // the destructor's wait for the queue to empty
    QMutex m_idleLock;
    QWaitCondition m_idleCond;
    bool m_idle = true;
};
