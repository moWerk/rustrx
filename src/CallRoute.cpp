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
#include "CallRoute.h"
#include "Keys.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QMutexLocker>
#include <unistd.h>
#include <pulse/pulseaudio.h>

using namespace CallRoutePlan;

CallRoute::CallRoute(QObject *parent) : QObject(parent)
{
    connect(this, &CallRoute::passed, this, &CallRoute::onPassed, Qt::QueuedConnection);
    connect(this, &CallRoute::settle, this, &CallRoute::onSettle, Qt::QueuedConnection);
}

// A restore still pending (or the one a running call needs) gets a moment,
// bounded: a hung PulseAudio must not hold up quitting. Then PulseAudio's
// thread is stopped; nothing of ours runs on it after that.
CallRoute::~CallRoute()
{
    if (!m_loop)
        return;
    if (m_active) {
        m_active = false;
        enqueue({ Op::Restore });
    }
    {
        QMutexLocker lock(&m_idleLock);
        QElapsedTimer waited;
        waited.start();
        while (!m_idle && waited.elapsed() < Keys::kCallRouteQuitWaitMs)
            m_idleCond.wait(&m_idleLock, ulong(Keys::kCallRouteQuitWaitMs - waited.elapsed()));
        if (!m_idle)
            qWarning() << "voip: call route still busy on quitting, left as it is";
    }
    pa_threaded_mainloop_lock(m_loop);
    m_queue.clear();
    if (m_op) {
        pa_operation_cancel(m_op);
        pa_operation_unref(m_op);
        m_op = nullptr;
    }
    if (m_timer) {
        pa_mainloop_api *api = pa_threaded_mainloop_get_api(m_loop);
        api->time_free(m_timer);
        m_timer = nullptr;
    }
    dropContext();
    m_step = Step::Idle;
    pa_threaded_mainloop_unlock(m_loop);
    pa_threaded_mainloop_stop(m_loop);
    pa_threaded_mainloop_free(m_loop);
}

void CallRoute::setActive(bool on)
{
    if (on == m_active)
        return;
    m_active = on;
    if (!on)
        setLowLatency(true);
    enqueue({ on ? Op::Activate : Op::Restore });
    // no PulseAudio thread: nothing to wait for
    if (!m_loop)
        onSettle(on);
}

void CallRoute::setSpeaker(bool on)
{
    Job job{ Op::Apply };
    job.setSpeaker = true;
    job.speaker = on;
    enqueue(job);
}

void CallRoute::choose(const QString &id)
{
    if (!m_active)
        return;
    Job job{ Op::Apply };
    job.setChoice = true;
    job.chosen = id;
    enqueue(job);
}

void CallRoute::setMic(const QString &key, bool headset)
{
    if (key.isEmpty())
        return;
    if (m_loop)
        pa_threaded_mainloop_lock(m_loop);
    m_mics.insert(key, headset);
    if (m_loop)
        pa_threaded_mainloop_unlock(m_loop);
    emit micChosen(key, headset);
    if (m_active)
        enqueue({ Op::Apply });
}

void CallRoute::setMics(const QVariantMap &mics)
{
    if (m_loop)
        pa_threaded_mainloop_lock(m_loop);
    m_mics.clear();
    for (auto i = mics.cbegin(); i != mics.cend(); ++i)
        m_mics.insert(i.key(), i.value().toBool());
    if (m_loop)
        pa_threaded_mainloop_unlock(m_loop);
}

void CallRoute::follow()
{
    if (m_active)
        enqueue({ Op::Follow });
}

void CallRoute::followClient(const QString &app)
{
    if (m_loop)
        pa_threaded_mainloop_lock(m_loop);
    if (!m_clients.contains(app))
        m_clients << app;
    if (m_loop)
        pa_threaded_mainloop_unlock(m_loop);
}

void CallRoute::setLowLatency(bool on)
{
    if (m_loop)
        pa_threaded_mainloop_lock(m_loop);
    m_lowLatencyNext = on;
    if (m_loop)
        pa_threaded_mainloop_unlock(m_loop);
}

bool CallRoute::idle()
{
    QMutexLocker lock(&m_idleLock);
    return m_idle;
}

void CallRoute::onSettle(bool on)
{
    // a restore's end after a new call started is not that call's
    on = on && m_active;
    if (on == m_settled)
        return;
    m_settled = on;
    emit settledChanged();
}

void CallRoute::onPassed(const QVariantList &routes, const QString &current, const QString &micAsk)
{
    if (routes == m_routes && current == m_current && micAsk == m_micAsk)
        return;
    m_routes = routes;
    m_current = current;
    m_micAsk = micAsk;
    emit routesChanged();
}

// ---- the GUI thread hands a step over -------------------------------------

void CallRoute::enqueue(const Job &job)
{
    if (!m_loop) {
        m_loop = pa_threaded_mainloop_new();
        if (m_loop && pa_threaded_mainloop_start(m_loop) < 0) {
            pa_threaded_mainloop_free(m_loop);
            m_loop = nullptr;
        }
        if (!m_loop) {
            qWarning() << "voip: no PulseAudio thread for the call's route";
            return;
        }
    }
    // held only while PulseAudio's thread runs one of the callbacks below,
    // none of which waits
    pa_threaded_mainloop_lock(m_loop);
    m_queue << job;
    {
        QMutexLocker lock(&m_idleLock);
        m_idle = false;
    }
    pa_mainloop_api_once(pa_threaded_mainloop_get_api(m_loop), &CallRoute::onKick, this);
    pa_threaded_mainloop_unlock(m_loop);
}

// ---- PulseAudio's thread, its lock held -----------------------------------

// a step of PulseAudio's own news, once: one queued already does it
void CallRoute::queue(const Job &job)
{
    for (const Job &j : m_queue)
        if (j.op == job.op && !j.setSpeaker && !j.setChoice)
            return;
    m_queue << job;
    {
        QMutexLocker lock(&m_idleLock);
        m_idle = false;
    }
    next();
}

void CallRoute::onKick(pa_mainloop_api *, void *self)
{
    static_cast<CallRoute *>(self)->next();
}

void CallRoute::next()
{
    if (m_step != Step::Idle)
        return;   // the running step calls next() when it is done
    if (m_queue.isEmpty()) {
        QMutexLocker lock(&m_idleLock);
        m_idle = true;
        m_idleCond.wakeAll();
        return;
    }
    m_job = m_queue.takeFirst();
    pa_mainloop_api *api = pa_threaded_mainloop_get_api(m_loop);
    struct timeval tv;
    pa_gettimeofday(&tv);
    pa_timeval_add(&tv, pa_usec_t(Keys::kCallRouteTimeoutMs) * PA_USEC_PER_MSEC);
    m_timer = api->time_new(api, &tv, &CallRoute::onTimeout, this);
    begin();
}

void CallRoute::begin()
{
    const bool ready = m_ctx && pa_context_get_state(m_ctx) == PA_CONTEXT_READY;
    switch (m_job.op) {
    case Op::Activate:
        // a new call, on the first accessory there is
        m_chosen = QLatin1String(kAuto);
        m_there.clear();
        m_known.clear();
        m_moves = 0;
        m_saidNoSink = false;
        m_callSink = PA_INVALID_INDEX;
        m_lowLatency = m_lowLatencyNext;
        m_lastHeard.clear();
        m_reapplied = false;
        // the player is made for the policy's output until this call's own is found
        fastOut(false);
        break;
    case Op::Apply:
        if (m_job.setSpeaker)
            m_routeSpeaker = m_job.speaker;
        if (m_job.setChoice)
            m_chosen = m_job.chosen;
        if (!m_routed) {
            done();   // taken up by the next activation
            return;
        }
        break;
    case Op::Restore:
        if (m_card.isEmpty()) {
            // nothing was switched
            restored();
            return;
        }
        break;
    case Op::Follow:
        if (!m_routed) {
            done();
            return;
        }
        break;
    }
    if (!ready) {
        connectPulse();
        return;
    }
    switch (m_job.op) {
    case Op::Activate:
        subscribe(true);
        listCards();
        break;
    case Op::Apply:
        listCards();
        break;
    case Op::Restore:
        restoreProfile();
        break;
    case Op::Follow:
        listCallSink();
        break;
    }
}

void CallRoute::connectPulse()
{
    dropContext();
    m_step = Step::Connecting;
    pa_context *ctx = pa_context_new(pa_threaded_mainloop_get_api(m_loop), "Rustrx call route");
    m_ctx = ctx;
    if (!ctx) {
        giveUp("no PulseAudio context");
        return;
    }
    pa_context_set_state_callback(ctx, &CallRoute::onState, this);
    pa_context_set_subscribe_callback(ctx, [](pa_context *c, pa_subscription_event_type_t type, uint32_t index, void *self) {
        CallRoute::onEvent(c, int(type), index, self);
    }, this);
    // no autospawn: starting a sound server is not an app's business, and
    // it would wait here
    if (pa_context_connect(ctx, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0 && m_ctx == ctx && m_step == Step::Connecting)
        giveUp("no PulseAudio for the call's route");
}

void CallRoute::onState(pa_context *ctx, void *self)
{
    CallRoute *r = static_cast<CallRoute *>(self);
    if (ctx != r->m_ctx)
        return;
    const pa_context_state_t state = pa_context_get_state(ctx);
    if (state == PA_CONTEXT_READY) {
        if (r->m_step != Step::Connecting)
            return;
        // a connection made anew during a call watches it again
        if (r->m_routed || r->m_job.op == Op::Activate)
            r->subscribe(true);
        switch (r->m_job.op) {
        case Op::Activate:
        case Op::Apply:
            r->listCards();
            break;
        case Op::Restore:
            r->restoreProfile();
            break;
        case Op::Follow:
            r->listCallSink();
            break;
        }
    } else if (!PA_CONTEXT_IS_GOOD(state)) {
        if (r->m_step != Step::Idle)
            r->giveUp("PulseAudio went away");
        else
            r->dropContext();
    }
}

void CallRoute::track(pa_operation *op)
{
    if (!op) {
        giveUp("PulseAudio refused a request");
        return;
    }
    m_op = op;
}

// PulseAudio's news, from the call's start to its end: the streams (a new
// one, or one of the call's that changed: moved by the policy, say), the
// cards (a headset plugged or unplugged changes its port's availability, a
// Bluetooth device brings or takes its card) and the sinks that come or go
// (a Bluetooth one). Not a sink's changes: its volume and state change all
// the time.
void CallRoute::subscribe(bool on)
{
    if (!m_ctx || pa_context_get_state(m_ctx) != PA_CONTEXT_READY)
        return;
    const auto mask = on ? pa_subscription_mask_t(PA_SUBSCRIPTION_MASK_SINK_INPUT | PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_CARD
                                                  | PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT)
                         : PA_SUBSCRIPTION_MASK_NULL;
    if (pa_operation *o = pa_context_subscribe(m_ctx, mask, nullptr, nullptr))
        pa_operation_unref(o);
}

void CallRoute::onEvent(pa_context *ctx, int type, uint32_t index, void *self)
{
    CallRoute *r = static_cast<CallRoute *>(self);
    if (ctx != r->m_ctx || !r->m_routed)
        return;
    const int facility = type & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
    const int what = type & PA_SUBSCRIPTION_EVENT_TYPE_MASK;
    if (facility == PA_SUBSCRIPTION_EVENT_CARD || (facility == PA_SUBSCRIPTION_EVENT_SINK && what != PA_SUBSCRIPTION_EVENT_CHANGE)) {
        // on mainline the call's own profile switches replace the card's
        // sink and change the card: only another card (a Bluetooth device
        // that comes, goes or changes its profile) asks for a pass
        if (!r->m_ucm || (facility == PA_SUBSCRIPTION_EVENT_CARD && index != r->m_cardIndex))
            r->queue({ Op::Apply });
        return;
    }
    // mainline: a new microphone stream (a native call opens its own
    // later) goes to the call's source
    if (facility == PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT) {
        if (r->m_ucm && what == PA_SUBSCRIPTION_EVENT_NEW && r->m_callSink != PA_INVALID_INDEX)
            r->queue({ Op::Follow });
        return;
    }
    if (facility != PA_SUBSCRIPTION_EVENT_SINK_INPUT || r->m_callSink == PA_INVALID_INDEX)
        return;
    // every app's new streams are looked at, of the changed ones only ours
    if (what != PA_SUBSCRIPTION_EVENT_NEW && !(what == PA_SUBSCRIPTION_EVENT_CHANGE && r->m_known.contains(index)))
        return;
    if (pa_operation *o = pa_context_get_sink_input_info(ctx, index, &CallRoute::onEventInput, r))
        pa_operation_unref(o);
}

void CallRoute::onEventInput(pa_context *ctx, const pa_sink_input_info *i, int eol, void *self)
{
    CallRoute *r = static_cast<CallRoute *>(self);
    if (ctx != r->m_ctx || eol != 0 || !i || !r->m_routed || r->m_callSink == PA_INVALID_INDEX
            || !r->ours(i))
        return;
    // a sink not listed yet (a headset that just came) is looked at anew
    bool listed = false;
    for (const Output &o : r->m_outputs)
        listed = listed || o.index == i->sink;
    if (listed && !pullBack(r->m_outputs, i->sink, r->m_callSink, r->m_cardIndex, r->m_ucm))
        return;
    r->queue({ Op::Follow });
}

// ---- a pass: read what is there --------------------------------------------

void CallRoute::listCards()
{
    m_step = Step::Cards;
    m_cards.clear();
    m_cardIndexes.clear();
    m_btCards.clear();
    m_btCardIndex.clear();
    track(pa_context_get_card_info_list(m_ctx, &CallRoute::onCard, this));
}

void CallRoute::onCard(pa_context *, const pa_card_info *i, int eol, void *self)
{
    CallRoute *r = static_cast<CallRoute *>(self);
    if (r->m_step != Step::Cards)
        return;
    if (eol == 0 && i) {
        const QString name = QString::fromUtf8(i->name);
        const QString active = i->active_profile2 ? QString::fromUtf8(i->active_profile2->name) : QString();
        Card c{ name, active, {} };
        for (uint32_t k = 0; k < i->n_profiles; ++k)
            c.profiles << QString::fromUtf8(i->profiles2[k]->name);
        r->m_cards << c;
        r->m_cardIndexes << i->index;
        if (name.startsWith(QLatin1String("bluez_card."))) {
            BtCard b{ name, active, QString::fromUtf8(pa_proplist_gets(i->proplist, PA_PROP_DEVICE_DESCRIPTION)),
                      QString::fromUtf8(pa_proplist_gets(i->proplist, PA_PROP_DEVICE_FORM_FACTOR)), {} };
            // only what the device offers now: hands-free is listed while
            // the phone cannot give it (no SIM)
            for (uint32_t k = 0; k < i->n_profiles; ++k)
                if (i->profiles2[k]->available)
                    b.profiles << QString::fromUtf8(i->profiles2[k]->name);
            r->m_btCards << b;
            r->m_btCardIndex.insert(name, i->index);
        }
        return;
    }
    if (r->m_op) {
        pa_operation_unref(r->m_op);
        r->m_op = nullptr;
    }
    if (eol < 0) {
        r->giveUp("the cards could not be listed");
        return;
    }
    int found = card(r->m_cards);
    r->m_ucm = false;
    if (found < 0) {
        found = ucmCard(r->m_cards);
        if (found < 0) {
            if (r->m_job.op == Op::Activate)
                qInfo() << "voip: no communication mode or earpiece profile here, the call stays on the loudspeaker";
            r->done();
            return;
        }
        r->m_ucm = true;
        r->m_ucmCard = r->m_cards.at(found);
    }
    r->m_cardIndex = r->m_cardIndexes.at(found);
    // a route that was never restored (PulseAudio gave up) keeps what was
    // there before it
    if (r->m_card.isEmpty()) {
        r->m_card = r->m_cards.at(found).name;
        r->m_cardProfile = r->m_cards.at(found).active;
    }
    r->m_targetProfile = r->m_ucm ? ucmCallProfile(r->m_ucmCard, r->m_cardProfile, r->m_routeSpeaker)
                                  : QString::fromLatin1(kCommunication);
    // mainline's first switch is the call's start, whatever was set before
    if (r->m_cards.at(found).active != r->m_targetProfile || (r->m_ucm && !r->m_routed))
        r->setProfile();
    else if (r->m_ucm)
        r->decide();
    else
        r->listSinks();
}

void CallRoute::setProfile()
{
    m_step = Step::Profile;
    track(pa_context_set_card_profile_by_name(m_ctx, m_card.toUtf8().constData(), m_targetProfile.toUtf8().constData(),
                                              &CallRoute::onSuccess, this));
}

void CallRoute::listSinks()
{
    m_step = m_job.op == Op::Restore ? Step::RestoreSinks : Step::Sinks;
    m_out = Sink();
    track(pa_context_get_sink_info_list(m_ctx, &CallRoute::onSink, this));
}

// the phone's output: the sink with the earpiece
void CallRoute::onSink(pa_context *, const pa_sink_info *i, int eol, void *self)
{
    CallRoute *r = static_cast<CallRoute *>(self);
    if (r->m_step != Step::Sinks && r->m_step != Step::RestoreSinks)
        return;
    if (eol == 0 && i) {
        Sink s{ QString::fromUtf8(i->name), i->active_port ? QString::fromUtf8(i->active_port->name) : QString(), {}, {} };
        for (uint32_t k = 0; k < i->n_ports; ++k) {
            s.ports << QString::fromUtf8(i->ports[k]->name);
            if (i->ports[k]->available != PA_PORT_AVAILABLE_NO)
                s.available << QString::fromUtf8(i->ports[k]->name);
        }
        if (r->m_out.name.isEmpty() && s.ports.contains(QLatin1String(kEarpiece)))
            r->m_out = s;
        return;
    }
    if (r->m_op) {
        pa_operation_unref(r->m_op);
        r->m_op = nullptr;
    }
    if (eol < 0) {
        r->giveUp("the sinks could not be listed");
        return;
    }
    if (r->m_step == Step::RestoreSinks)
        r->restorePort();
    else
        r->listSources();
}

void CallRoute::listSources()
{
    m_step = m_job.op == Op::Restore ? Step::RestoreSources : Step::Sources;
    m_in = Source();
    track(pa_context_get_source_info_list(m_ctx, &CallRoute::onSource, this));
}

// the phone's microphone input: the source with the built-in microphone
void CallRoute::onSource(pa_context *, const pa_source_info *i, int eol, void *self)
{
    CallRoute *r = static_cast<CallRoute *>(self);
    if (r->m_step != Step::Sources && r->m_step != Step::RestoreSources)
        return;
    if (eol == 0 && i) {
        Source s{ QString::fromUtf8(i->name), i->active_port ? QString::fromUtf8(i->active_port->name) : QString(), {}, {} };
        for (uint32_t k = 0; k < i->n_ports; ++k) {
            s.ports << QString::fromUtf8(i->ports[k]->name);
            if (i->ports[k]->available != PA_PORT_AVAILABLE_NO)
                s.available << QString::fromUtf8(i->ports[k]->name);
        }
        if (r->m_in.name.isEmpty() && s.ports.contains(QLatin1String(kBuiltinMic)))
            r->m_in = s;
        return;
    }
    if (r->m_op) {
        pa_operation_unref(r->m_op);
        r->m_op = nullptr;
    }
    if (eol < 0) {
        r->giveUp("the inputs could not be listed");
        return;
    }
    if (r->m_step == Step::RestoreSources)
        r->restoreInPort();
    else
        r->decide();
}

// ---- a pass: decide, then change what differs -------------------------------

// the first USB sound card's name and id (the kernel's; sailjail leaves
// /proc/asound readable), or none
static UsbCard firstUsbCard(QString *usbId)
{
    QFile cards(QStringLiteral("/proc/asound/cards"));
    if (!cards.open(QIODevice::ReadOnly))
        return UsbCard{ -1, QString() };
    const QList<UsbCard> usb = usbCards(QString::fromUtf8(cards.readAll()));
    if (usb.isEmpty())
        return UsbCard{ -1, QString() };
    QFile id(QStringLiteral("/proc/asound/card%1/usbid").arg(usb.first().number));
    if (id.open(QIODevice::ReadOnly))
        *usbId = QString::fromLatin1(id.readAll()).trimmed();
    return usb.first();
}

void CallRoute::decide()
{
    m_reapplied = false;   // PulseAudio answered a whole pass
    QList<Accessory> there = accessories(m_out, m_in, m_btCards);
    QString usbId;
    UsbCard usb{ -1, QString() };
    for (const Accessory &a : there)
        if (a.kind == QLatin1String("usb"))
            usb = firstUsbCard(&usbId);
    const QString id = pick(there, m_there, m_chosen);
    m_there.clear();
    const Accessory *on = nullptr;
    QString onKey, ask;
    QVariantList routes;
    QStringList connected;
    for (Accessory &a : there) {
        if (a.kind == QLatin1String("usb"))
            a.name = usb.name;
        m_there << a.id;
        const QString key = micKey(a, usbId);
        const bool offered = a.kind == QLatin1String("usb") && !a.inPort.isEmpty();
        if (a.id == id) {
            on = &a;
            onKey = key;
            if (needsMicChoice(a, m_mics.contains(key)))
                ask = key;
        }
        routes << QVariantMap{ { "id", a.id }, { "kind", a.kind }, { "name", a.name }, { "mic", offered },
                               { "key", key }, { "headsetMic", m_mics.value(key, false) } };
        connected << a.kind + (a.inPort.isEmpty() ? QStringLiteral(" without microphone") : QStringLiteral(" with microphone"));
    }
    m_chosen = id;
    m_route = route(on, m_routeSpeaker, m_mics.value(onKey, false), m_ucm);
    if (m_sink.isEmpty() && !m_out.name.isEmpty()) {
        m_sink = m_out.name;
        m_sinkPort = m_out.active;
    }
    if (m_source.isEmpty() && !m_in.name.isEmpty()) {
        m_source = m_in.name;
        m_sourcePort = m_in.active;
    }
    if (!m_routed)
        qInfo().noquote() << "voip: call route on" << m_card << "was" << m_cardProfile << "sink" << m_sink << "was" << m_sinkPort
                          << "input" << m_source << "was" << m_sourcePort;
    m_routed = true;
    // by kind and port only: the devices' names stay out of the log
    const QString kind = on ? on->kind : QString();
    const QString heard = (m_route.btSource ? kind + QStringLiteral(" hands-free")
                           : m_route.btSink ? kind + QStringLiteral(" music mode")
                           : m_ucm ? m_targetProfile : m_route.port)
        + QStringLiteral(", microphone ") + m_route.inPort + QStringLiteral("; connected: ")
        + (connected.isEmpty() ? QStringLiteral("nothing") : connected.join(QStringLiteral(", ")));
    if (heard != m_lastHeard) {
        qInfo().noquote() << "voip: call heard on" << heard;
        // the streams follow the new route, however often they moved before
        m_moves = 0;
        m_saidNoSink = false;
    }
    m_lastHeard = heard;
    emit passed(routes, id, ask);
    setBtProfile();
}

// a Bluetooth device the call is on takes its profile for it (hands-free);
// one it left goes back to the profile it had
void CallRoute::setBtProfile()
{
    for (BtCard &c : m_btCards) {
        QString want;
        if (c.name == m_route.btCard)
            want = m_route.btProfile;
        else if (m_btBefore.contains(c.name))
            want = m_btBefore.value(c.name);
        else
            continue;
        if (c.active == want) {
            if (c.name != m_route.btCard)
                m_btBefore.remove(c.name);
            continue;
        }
        if (c.name == m_route.btCard && !m_btBefore.contains(c.name))
            m_btBefore.insert(c.name, c.active);
        c.active = want;
        m_step = Step::BtProfile;
        m_portName = want;
        track(pa_context_set_card_profile_by_name(m_ctx, c.name.toUtf8().constData(), want.toUtf8().constData(),
                                                  &CallRoute::onSuccess, this));
        return;
    }
    setPort();
}

void CallRoute::setPort()
{
    if (m_out.name.isEmpty() || m_out.active == m_route.port) {
        setInPort();
        return;
    }
    m_step = Step::Port;
    m_portName = m_route.port;
    m_out.active = m_route.port;
    track(pa_context_set_sink_port_by_name(m_ctx, m_out.name.toUtf8().constData(), m_route.port.toUtf8().constData(),
                                           &CallRoute::onSuccess, this));
}

void CallRoute::setInPort()
{
    if (m_in.name.isEmpty() || m_in.active == m_route.inPort) {
        listCallSink();
        return;
    }
    m_step = Step::InPort;
    m_portName = m_route.inPort;
    m_in.active = m_route.inPort;
    track(pa_context_set_source_port_by_name(m_ctx, m_in.name.toUtf8().constData(), m_route.inPort.toUtf8().constData(),
                                             &CallRoute::onSuccess, this));
}

// The call's streams to the call's sink (CallRoutePlan::callSink). On
// mainline the profile switch takes the old sink away and PulseAudio moves
// the call to its fallback, the null sink, where the policy leaves it (its
// route still names the loudspeaker), so they follow the card to its new
// profile's sink. On droid they go to the low-latency output, or to a
// Bluetooth device's own sink in music mode.
void CallRoute::listCallSink()
{
    m_step = Step::CallSink;
    m_outputs.clear();
    track(pa_context_get_sink_info_list(m_ctx, &CallRoute::onCallSink, this));
}

void CallRoute::onCallSink(pa_context *, const pa_sink_info *i, int eol, void *self)
{
    CallRoute *r = static_cast<CallRoute *>(self);
    if (r->m_step != Step::CallSink)
        return;
    if (eol == 0 && i) {
        const char *fast = pa_proplist_gets(i->proplist, kLowLatency);
        r->m_outputs << Output{ QString::fromUtf8(i->name), i->index, i->card, fast && qstrcmp(fast, "true") == 0,
                                bluetoothSink(i->name) };
        return;
    }
    if (r->m_op) {
        pa_operation_unref(r->m_op);
        r->m_op = nullptr;
    }
    // a Bluetooth device's own sink: music mode, or hands-free on mainline
    const bool music = r->m_route.btSink;
    const bool off = !r->m_ucm && !music && !r->m_lowLatency;
    const uint32_t btCard = music ? r->m_btCardIndex.value(r->m_route.btCard, PA_INVALID_INDEX) : PA_INVALID_INDEX;
    const int found = eol < 0 || off || (music && btCard == PA_INVALID_INDEX)
        ? -1 : callSink(r->m_outputs, r->m_cardIndex, r->m_ucm, btCard);
    r->m_callSink = found < 0 ? PA_INVALID_INDEX : r->m_outputs.at(found).index;
    // only for the log: a Bluetooth sink's name carries the device's address
    r->m_callSinkName = found < 0 ? QString()
        : r->m_outputs.at(found).bluetooth ? QStringLiteral("the Bluetooth device's sink")
        : r->m_outputs.at(found).name;
    r->fastOut(found >= 0 && !r->m_ucm && !music);
    if (found < 0) {
        if (!r->m_saidNoSink)
            qInfo() << (r->m_ucm ? "voip: the card has no sink for the call"
                        : music ? "voip: the Bluetooth device has no sink for the call"
                        : off ? "voip: TEST ONLY: the call stays on the policy's sink"
                              : "voip: no low-latency output, the call plays where the policy puts it");
        r->m_saidNoSink = true;
        r->streamsDone();
        return;
    }
    r->m_step = Step::CallInputs;
    r->m_inputs.clear();
    r->track(pa_context_get_sink_input_info_list(r->m_ctx, &CallRoute::onCallInput, r));
}

// one of our own streams, of the call
bool CallRoute::ours(const pa_sink_input_info *i) const
{
    const char *pid = pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_PROCESS_ID);
    return pid && QByteArray(pid) == QByteArray::number(qint64(getpid()))
            && callStream(pa_proplist_gets(i->proplist, PA_PROP_MEDIA_ROLE),
                          pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_NAME), m_clients);
}

void CallRoute::onCallInput(pa_context *, const pa_sink_input_info *i, int eol, void *self)
{
    CallRoute *r = static_cast<CallRoute *>(self);
    if (r->m_step != Step::CallInputs)
        return;
    if (eol == 0 && i) {
        if (r->ours(i)) {
            if (!r->m_known.contains(i->index))
                r->m_known << i->index;
            if (pullBack(r->m_outputs, i->sink, r->m_callSink, r->m_cardIndex, r->m_ucm))
                r->m_inputs << i->index;
        }
        return;
    }
    if (r->m_op) {
        pa_operation_unref(r->m_op);
        r->m_op = nullptr;
    }
    r->moveNextInput();
}

void CallRoute::moveNextInput()
{
    if (m_inputs.isEmpty()) {
        streamsDone();
        return;
    }
    // a policy that moves them back each time is not fought for good
    if (m_moves >= Keys::kCallRouteMaxMoves) {
        if (m_moves++ == Keys::kCallRouteMaxMoves)
            qWarning() << "voip: the call's streams keep being moved away, left where they are";
        m_inputs.clear();
        done();
        return;
    }
    ++m_moves;
    m_step = Step::Move;
    const uint32_t input = m_inputs.takeFirst();
    qInfo().noquote() << "voip: call stream" << input << "moved to" << m_callSinkName;
    track(pa_context_move_sink_input_by_index(m_ctx, input, m_callSink, &CallRoute::onSuccess, this));
}

// the playing streams are where they belong: on mainline the microphone's
// follow (a Bluetooth device's own source in hands-free, else the phone's);
// on droid the card's input port did that already
void CallRoute::streamsDone()
{
    if (m_ucm)
        listCallSource();
    else
        done();
}

void CallRoute::listCallSource()
{
    m_step = Step::CallSource;
    m_sources.clear();
    track(pa_context_get_source_info_list(m_ctx, &CallRoute::onCallSource, this));
}

void CallRoute::onCallSource(pa_context *, const pa_source_info *i, int eol, void *self)
{
    CallRoute *r = static_cast<CallRoute *>(self);
    if (r->m_step != Step::CallSource)
        return;
    if (eol == 0 && i) {
        r->m_sources << Input{ QString::fromUtf8(i->name), i->index, i->card, i->monitor_of_sink != PA_INVALID_INDEX,
                               bluetoothSource(i->name) };
        return;
    }
    if (r->m_op) {
        pa_operation_unref(r->m_op);
        r->m_op = nullptr;
    }
    const uint32_t btCard = r->m_route.btSource ? r->m_btCardIndex.value(r->m_route.btCard, PA_INVALID_INDEX) : PA_INVALID_INDEX;
    const int found = eol < 0 || (r->m_route.btSource && btCard == PA_INVALID_INDEX)
        ? -1 : callSource(r->m_sources, r->m_cardIndex, btCard);
    r->m_callSource = found < 0 ? PA_INVALID_INDEX : r->m_sources.at(found).index;
    // only for the log: a Bluetooth source's name carries the device's address
    r->m_callSourceName = found < 0 ? QString()
        : r->m_sources.at(found).bluetooth ? QStringLiteral("the Bluetooth device's microphone")
        : r->m_sources.at(found).name;
    if (found < 0) {
        r->done();
        return;
    }
    r->m_step = Step::CallOutputs;
    r->m_micStreams.clear();
    r->track(pa_context_get_source_output_info_list(r->m_ctx, &CallRoute::onCallOutput, r));
}

bool CallRoute::ours(const pa_source_output_info *i) const
{
    const char *pid = pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_PROCESS_ID);
    return pid && QByteArray(pid) == QByteArray::number(qint64(getpid()))
            && callStream(pa_proplist_gets(i->proplist, PA_PROP_MEDIA_ROLE),
                          pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_NAME), m_clients);
}

void CallRoute::onCallOutput(pa_context *, const pa_source_output_info *i, int eol, void *self)
{
    CallRoute *r = static_cast<CallRoute *>(self);
    if (r->m_step != Step::CallOutputs)
        return;
    if (eol == 0 && i) {
        if (r->ours(i) && i->source != r->m_callSource)
            r->m_micStreams << i->index;
        return;
    }
    if (r->m_op) {
        pa_operation_unref(r->m_op);
        r->m_op = nullptr;
    }
    r->moveNextOutput();
}

void CallRoute::moveNextOutput()
{
    if (m_micStreams.isEmpty() || m_moves >= Keys::kCallRouteMaxMoves) {
        m_micStreams.clear();
        done();
        return;
    }
    ++m_moves;
    m_step = Step::MoveOutput;
    const uint32_t output = m_micStreams.takeFirst();
    qInfo().noquote() << "voip: call microphone stream" << output << "moved to" << m_callSourceName;
    track(pa_context_move_source_output_by_index(m_ctx, output, m_callSource, &CallRoute::onSuccess, this));
}

void CallRoute::fastOut(bool on)
{
    if (on == m_fastOut)
        return;
    m_fastOut = on;
    emit lowLatencyChanged(on);
}

// ---- after the call: everything back ---------------------------------------

void CallRoute::restoreProfile()
{
    if (m_cardProfile.isEmpty()) {
        m_ucm ? restoreBt() : listSinks();
        return;
    }
    m_step = Step::RestoreProfile;
    track(pa_context_set_card_profile_by_name(m_ctx, m_card.toUtf8().constData(), m_cardProfile.toUtf8().constData(),
                                              &CallRoute::onSuccess, this));
}

void CallRoute::restorePort()
{
    m_step = Step::RestorePort;
    if (m_sink.isEmpty() || m_out.name.isEmpty()) {
        listSources();
        return;
    }
    m_portName = CallRoutePlan::restorePort(m_sinkPort, m_out.available);
    if (m_out.active == m_portName) {
        listSources();
        return;
    }
    track(pa_context_set_sink_port_by_name(m_ctx, m_sink.toUtf8().constData(), m_portName.toUtf8().constData(),
                                           &CallRoute::onSuccess, this));
}

void CallRoute::restoreInPort()
{
    m_step = Step::RestoreInPort;
    if (m_source.isEmpty() || m_in.name.isEmpty()) {
        restoreBt();
        return;
    }
    const QString port = CallRoutePlan::restoreInPort(m_sourcePort, m_in.available);
    if (m_in.active == port) {
        restoreBt();
        return;
    }
    track(pa_context_set_source_port_by_name(m_ctx, m_source.toUtf8().constData(), port.toUtf8().constData(),
                                             &CallRoute::onSuccess, this));
}

// Bluetooth devices back to the profile they had (music mode); one that
// went meanwhile is refused, and that is all right
void CallRoute::restoreBt()
{
    if (m_btBefore.isEmpty()) {
        restored();
        return;
    }
    m_step = Step::RestoreBt;
    const QString card = m_btBefore.cbegin().key(), profile = m_btBefore.cbegin().value();
    m_btBefore.remove(card);
    track(pa_context_set_card_profile_by_name(m_ctx, card.toUtf8().constData(), profile.toUtf8().constData(),
                                              &CallRoute::onSuccess, this));
}

void CallRoute::restored()
{
    if (!m_card.isEmpty())
        qInfo().noquote() << "voip: call route back to" << m_cardProfile << (m_ucm ? QString() : m_portName);
    m_card.clear();
    m_cardProfile.clear();
    m_sink.clear();
    m_sinkPort.clear();
    m_source.clear();
    m_sourcePort.clear();
    m_btBefore.clear();
    m_lastHeard.clear();
    m_chosen.clear();
    m_there.clear();
    m_routed = false;
    m_routeSpeaker = false;
    m_ucm = false;
    m_route = Route();
    m_callSink = PA_INVALID_INDEX;
    m_callSource = PA_INVALID_INDEX;
    m_known.clear();
    subscribe(false);
    fastOut(false);
    emit passed({}, QString(), QString());
    emit settle(false);
    done();
}

void CallRoute::onSuccess(pa_context *, int success, void *self)
{
    CallRoute *r = static_cast<CallRoute *>(self);
    if (r->m_op) {
        pa_operation_unref(r->m_op);
        r->m_op = nullptr;
    }
    switch (r->m_step) {
    case Step::Profile:
        if (!success)
            qWarning().noquote() << "voip: the profile" << r->m_targetProfile << "was refused";
        if (r->m_ucm) {
            // the profile is the output: nothing more to set
            if (!r->m_routed)
                qInfo().noquote() << "voip: call route on" << r->m_card << "was" << r->m_cardProfile;
            if (success)
                qInfo().noquote() << "voip: call heard on" << r->m_targetProfile << "of" << r->m_card;
            r->m_routed = true;
            r->m_reapplied = false;
            // Bluetooth, the only accessory decided there
            r->decide();
        } else {
            r->listSinks();
        }
        break;
    case Step::BtProfile:
        if (!success)
            qWarning().noquote() << "voip: the Bluetooth profile" << r->m_portName << "was refused";
        r->setBtProfile();
        break;
    case Step::Port:
        if (!success)
            qWarning().noquote() << "voip: the port" << r->m_portName << "was refused";
        r->setInPort();
        break;
    case Step::InPort:
        if (!success)
            qWarning().noquote() << "voip: the input" << r->m_portName << "was refused";
        r->listCallSink();
        break;
    case Step::Move:
        if (!success)
            qWarning().noquote() << "voip: the call could not be moved to" << r->m_callSinkName;
        r->moveNextInput();
        break;
    case Step::MoveOutput:
        if (!success)
            qWarning().noquote() << "voip: the call's microphone could not be moved to" << r->m_callSourceName;
        r->moveNextOutput();
        break;
    case Step::RestoreProfile:
        if (!success)
            qWarning() << "voip: the card's own mode was refused";
        if (r->m_ucm)
            r->restoreBt();
        else
            r->listSinks();
        break;
    case Step::RestorePort:
        if (!success)
            qWarning().noquote() << "voip: the port" << r->m_portName << "was refused";
        r->listSources();
        break;
    case Step::RestoreInPort:
        if (!success)
            qWarning() << "voip: the microphone input could not go back";
        r->restoreBt();
        break;
    case Step::RestoreBt:
        r->restoreBt();
        break;
    default:
        break;
    }
}

void CallRoute::onTimeout(pa_mainloop_api *, pa_time_event *, const struct timeval *, void *self)
{
    static_cast<CallRoute *>(self)->giveUp("PulseAudio did not answer in time");
}

// the step ends unfinished: its request is cancelled (no callback of it
// comes any more) and the connection dropped, so whatever PulseAudio
// still holds is not waited for; what was saved before the call stays,
// for the next restore
void CallRoute::giveUp(const char *why)
{
    static const char *const steps[] = { "idle", "connecting", "cards", "profile", "sinks", "inputs", "Bluetooth profile",
                                         "port", "input port", "the call's sink", "the call's streams", "moving a stream",
                                         "restoring the profile", "reading the sinks back", "restoring the port",
                                         "reading the inputs back", "restoring the input", "restoring Bluetooth",
                                         "the call's source", "the call's microphone streams", "moving a microphone stream" };
    static_assert(sizeof(steps) / sizeof(steps[0]) == int(Step::MoveOutput) + 1, "a name for every step");
    qWarning().noquote() << "voip: call route given up," << why << "at" << steps[int(m_step)];
    if (m_op) {
        pa_operation_cancel(m_op);
        pa_operation_unref(m_op);
        m_op = nullptr;
    }
    dropContext();
    // the call is over even where its route could not be put back: the
    // next call starts on the earpiece again
    if (m_job.op == Op::Restore) {
        m_routed = false;
        m_routeSpeaker = false;
        m_lastHeard.clear();
        m_route = Route();
        emit passed({}, QString(), QString());
        // the next call is not settled before its own first pass
        emit settle(false);
    } else if (m_routed && !m_reapplied) {
        // the dropped connection took the call's watch with it: one pass
        // connects anew and watches again, so a headset plugged in now is
        // seen without a button press first; once a streak, so a hung
        // PulseAudio is not asked every time limit
        m_reapplied = true;
        m_queue << Job{ Op::Apply };
    }
    done();
}

void CallRoute::dropContext()
{
    if (!m_ctx)
        return;
    pa_context *ctx = m_ctx;
    m_ctx = nullptr;
    pa_context_set_state_callback(ctx, nullptr, nullptr);
    pa_context_set_subscribe_callback(ctx, nullptr, nullptr);
    pa_context_disconnect(ctx);
    pa_context_unref(ctx);
}

void CallRoute::done()
{
    if (m_timer) {
        pa_mainloop_api *api = pa_threaded_mainloop_get_api(m_loop);
        api->time_free(m_timer);
        m_timer = nullptr;
    }
    m_step = Step::Idle;
    // the call's first pass is over, however it ended
    if (m_job.op == Op::Activate)
        emit settle(true);
    m_job = Job{ Op::Follow };
    next();
}
