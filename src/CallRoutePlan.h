// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RUSTRX_CALLROUTEPLAN_H
#define RUSTRX_CALLROUTEPLAN_H

#include <cstdint>
#include <QList>
#include <QString>
#include <QStringList>

// CallRoute's choices, apart from PulseAudio (tested in tests/cpp/callroute):
// which card goes into its communication mode, which sink and port the
// call is heard on, which sink the call's streams play through, and where
// the sink goes back to afterwards.
namespace CallRoutePlan {

static const char kCommunication[] = "communication";
static const char kEarpiece[] = "output-earpiece";
static const char kSpeaker[] = "output-speaker";
static const char kParking[] = "output-parking";
static const char kBuiltinMic[] = "input-builtin_mic";

struct Card { QString name, active; QStringList profiles; };
// ports: all of them; available: those not known to be unplugged
struct Sink { QString name, active; QStringList ports, available; };
// the phone's microphone input, as a sink's ports
struct Source { QString name, active; QStringList ports, available; };
// a Bluetooth device's card: its available profiles, and its own name and
// kind (PulseAudio's device.description, device.form_factor: "car", ...)
struct BtCard { QString name, active, description, formFactor; QStringList profiles; };

// the card with a communication mode (the last one listed, as before),
// or -1: a phone without one is left alone
inline int card(const QList<Card> &cards)
{
    int found = -1;
    for (int i = 0; i < cards.size(); ++i)
        if (cards.at(i).profiles.contains(QLatin1String(kCommunication)))
            found = i;
    return found;
}

// the first sink with an earpiece, or -1
inline int sink(const QList<Sink> &sinks)
{
    for (int i = 0; i < sinks.size(); ++i)
        if (sinks.at(i).ports.contains(QLatin1String(kEarpiece)))
            return i;
    return -1;
}

// What can be connected besides the phone, on droid: each output with the
// microphone input that comes with it ("" where it has none: the phone
// keeps the microphone). The Jolla Phone has no 3.5 mm jack: a headset is
// a USB-C one (2026-12-06, in-ear phones on a train call were not heard,
// as only the wired ports were known). Plugged ones first: the order the
// call's start picks by.
struct Plugged { const char *out, *in, *kind; };
static const Plugged kPlugged[] = {
    { "output-usb_headset", "input-usb_headset", "usb" },
    { "output-usb_device", "input-usb_device", "usb" },
    { "output-wired_headset", "input-wired_headset", "wired" },
    { "output-wired_headphone", "", "wired" },
};
// Bluetooth: hands-free (sound and microphone, through the phone's own
// card: the policy's bthfpforalien, xpolicy.conf) when the device's card
// offers it, else music mode only (its own sink; the phone keeps the
// microphone). Sailfish offers hands-free only while a SIM is ready (oFono
// plugins/hfp_ag_bluez5.c, 2026-12-06).
static const char kBtOut[] = "output-bluetooth_sco";
static const char kBtIn[] = "input-bluetooth_sco_headset";
static const char *const kBtHandsFree[] = { "handsfree_head_unit", "headset_head_unit" };
static const char kBtMusic[] = "a2dp_sink";

// a device the call can go to besides the phone itself
struct Accessory {
    QString id;        // "usb", "wired", or the Bluetooth device's card
    QString kind;      // "usb", "wired", "bluetooth", "car"
    QString name;      // Bluetooth: the device's own name
    QString outPort;   // the phone's port it plays on; "" in music mode (its own sink)
    QString inPort;    // its microphone's port, or "" (the phone keeps the microphone)
    QString profile;   // Bluetooth: its card's profile during the call
};

// what is connected, from the phone's output and input and the Bluetooth
// cards; plugged ones first, then Bluetooth
inline QList<Accessory> accessories(const Sink &out, const Source &in, const QList<BtCard> &bt)
{
    QList<Accessory> found;
    QStringList kinds;
    for (const Plugged &p : kPlugged) {
        const QString kind = QLatin1String(p.kind);
        // one per kind: a USB headset is not listed again as a USB device
        if (kinds.contains(kind) || !out.available.contains(QLatin1String(p.out)))
            continue;
        kinds << kind;
        const QString mic = QLatin1String(p.in);
        found << Accessory{ kind, kind, QString(), QLatin1String(p.out),
                            in.available.contains(mic) ? mic : QString(), QString() };
    }
    for (const BtCard &c : bt) {
        const QString kind = c.formFactor == QLatin1String("car") ? QStringLiteral("car") : QStringLiteral("bluetooth");
        QString handsFree;
        for (const char *p : kBtHandsFree)
            if (handsFree.isEmpty() && c.profiles.contains(QLatin1String(p)))
                handsFree = QLatin1String(p);
        if (!handsFree.isEmpty())
            found << Accessory{ c.name, kind, c.description, QLatin1String(kBtOut), QLatin1String(kBtIn), handsFree };
        else if (c.profiles.contains(QLatin1String(kBtMusic)))
            found << Accessory{ c.name, kind, c.description, QString(), QString(), QLatin1String(kBtMusic) };
    }
    return found;
}

// the start of a call: the first accessory there is
static const char kAuto[] = "auto";

// Which accessory the call is on, by id, or "" for the phone: one that came
// since the last look (`known`, the ids then) takes the call, as a headset
// plugged in during a call does on any phone; else the one `chosen` (the
// route button), while it is there; else the phone. `chosen` kAuto: the
// first one.
inline QString pick(const QList<Accessory> &now, const QStringList &known, const QString &chosen)
{
    if (chosen == QLatin1String(kAuto))
        return now.isEmpty() ? QString() : now.first().id;
    for (const Accessory &a : now)
        if (!known.contains(a.id))
            return a.id;
    for (const Accessory &a : now)
        if (a.id == chosen)
            return chosen;
    return QString();
}

// where the call's sound and microphone go
struct Route {
    QString port;      // the phone's output port
    QString inPort;    // the phone's input port
    QString btCard;    // a Bluetooth card in the call, or ""
    QString btProfile; // and its profile for it
    bool btSink = false;   // the call plays on that card's own sink (music mode)
    bool btSource = false; // and records from its own source (mainline hands-free)
};

// whether to ask which microphone a device's calls use: a USB one that
// reports a microphone, with nothing remembered for it yet. A wired jack
// tells a headset from headphones by its plug (input-wired_headset is
// there only with a microphone); a USB-C dongle reports its microphone
// input whatever is plugged into it.
inline bool needsMicChoice(const Accessory &a, bool remembered)
{
    return !remembered && a.kind == QLatin1String("usb") && !a.inPort.isEmpty();
}

// The route for an accessory (nullptr: the phone), or the loudspeaker,
// which the speaker button puts over any of them. In music mode the call
// plays on the device's own sink and the phone's output stays on the
// earpiece, for the phone's own microphone's echo cancelling. On mainline
// (ucm) hands-free is no port of the phone's card: PulseAudio's bluez5
// module (oFono's backend, the Pro1-X) gives the device's card a sink and
// a source of its own, so the call plays and records there.
inline Route route(const Accessory *a, bool speaker, bool headsetMic, bool ucm = false)
{
    Route r;
    r.port = QLatin1String(speaker ? kSpeaker : kEarpiece);
    r.inPort = QLatin1String(kBuiltinMic);
    if (speaker || !a)
        return r;
    if (!a->outPort.isEmpty())
        r.port = a->outPort;
    // a USB device's microphone only when chosen for it: a USB-C dongle
    // reports one whether or not its plug has one (2026-12-06, a train call
    // with in-ear phones heard nothing); a wired headset's jack and
    // hands-free know theirs
    if (!a->inPort.isEmpty() && (a->kind != QLatin1String("usb") || headsetMic))
        r.inPort = a->inPort;
    if (!a->profile.isEmpty()) {
        r.btCard = a->id;
        r.btProfile = a->profile;
        r.btSink = a->outPort.isEmpty() || ucm;
        r.btSource = ucm && !a->inPort.isEmpty();
    }
    if (ucm && r.btSink) {
        r.port = QLatin1String(kEarpiece);
        r.inPort = QLatin1String(kBuiltinMic);
    }
    return r;
}

// Mainline ports (ALSA UCM, the Pro1-X #2): each output is a profile of
// its own, "HiFi (Earpiece, Mic)", "HiFi (Mic, Speaker)", "HiFi
// (Headphones, Mic)", so the call switches profiles and no port. The
// "Voice Call (...)" ones are the modem's DSP path and stay the policy's
// (memeline session, 2026-11-19: xpolicy.conf maps card_profile_earpiece
// to "HiFi (Earpiece, Mic)" there).
static const char kUcmHiFi[] = "HiFi (";

// the card's HiFi profile for one output ("Earpiece", "Speaker",
// "Headphones"), or "": the one with the phone's own microphone ("Mic")
// where there is one. A card that also lists the output with the headset
// microphone lists that first ("HiFi (Earpiece, Headset)" before
// "HiFi (Earpiece, Mic)": the Pro1-X, 2026-12-06), and a call without a
// headset on it sent nothing
inline QString ucmProfile(const Card &c, const char *output)
{
    QString any;
    for (const QString &p : c.profiles) {
        if (!p.startsWith(QLatin1String(kUcmHiFi)) || !p.contains(QLatin1String(output)))
            continue;
        if (p.contains(QLatin1String("Mic")))
            return p;
        if (any.isEmpty())
            any = p;
    }
    return any;
}

// a card with a HiFi earpiece profile (the last one listed), or -1
inline int ucmCard(const QList<Card> &cards)
{
    int found = -1;
    for (int i = 0; i < cards.size(); ++i)
        if (!ucmProfile(cards.at(i), "Earpiece").isEmpty())
            found = i;
    return found;
}

// the profile the call is heard on: headphones when they were the output
// before the call (their jack does not report itself there), else the
// earpiece, or the loudspeaker on the speaker button
inline QString ucmCallProfile(const Card &c, const QString &before, bool speaker)
{
    if (before.startsWith(QLatin1String(kUcmHiFi)) && before.contains(QLatin1String("Headphones")))
        return before;
    const QString p = ucmProfile(c, speaker ? "Speaker" : "Earpiece");
    return p.isEmpty() ? before : p;
}

// where the sink goes back to: "parking" is no output at all, the
// loudspeaker instead (the policy moves it on from there for whatever
// plays next)
inline QString restorePort(const QString &saved)
{
    return saved.isEmpty() || saved == QLatin1String(kParking) ? QLatin1String(kSpeaker) : saved;
}

// the same, and a headset unplugged during the call is no output any more;
// "parking" with a headset still plugged in goes to the headset (the
// loudspeaker is what the policy would leave a USB-C headset's sound on
// until something plays: 2026-12-06, "back to output-speaker" with the
// dongle in)
inline QString restorePort(const QString &saved, const QStringList &available)
{
    if (saved.isEmpty() || saved == QLatin1String(kParking)) {
        for (const Plugged &p : kPlugged)
            if (available.contains(QLatin1String(p.out)))
                return QLatin1String(p.out);
        return QLatin1String(kSpeaker);
    }
    // droid reports the earpiece as not available (the C2, the Jolla Phone,
    // 2026-12-06), but a built-in port is always there
    return available.contains(saved) || saved == QLatin1String(kEarpiece) ? saved : QLatin1String(kSpeaker);
}

// where the input goes back to: as it was, while that is still there
inline QString restoreInPort(const QString &saved, const QStringList &available)
{
    if (saved.isEmpty() || saved == QLatin1String("input-parking") || !available.contains(saved))
        return QLatin1String(kBuiltinMic);
    return saved;
}

// droid's low-latency output (sink.fast) has this property "true". The
// policy plays the "aliencall" group through the media output instead
// (xpolicy.conf: sink_class_voip = $output_media_latency): on the Jolla
// Phone sink.deep_buffer, 106 to 128 ms of the HAL's buffer and as much
// again held in front of it; on the C2 sink.primary_output, 80 ms and
// about 110 ms. sink.fast has 20 to 26 ms. The sinks share the card's
// route, so the earpiece or the loudspeaker port set on the primary
// output holds for sink.fast too.
static const char kLowLatency[] = "droid.output.low_latency";

// one output, as far as the call's streams care; bluetooth: a Bluetooth
// device's own sink (music mode)
struct Output {
    Output(const QString &n, uint32_t i, uint32_t c, bool fast, bool bt = false)
        : name(n), index(i), card(c), lowLatency(fast), bluetooth(bt) {}
    QString name;
    uint32_t index, card;
    bool lowLatency, bluetooth;
};

// whether a sink is a Bluetooth device's own (PulseAudio's bluez module)
inline bool bluetoothSink(const char *name)
{
    return name && qstrncmp(name, "bluez_sink.", 11) == 0;
}

// The sink the call's streams play through, or -1 (they stay where the
// policy put them): a Bluetooth device in music mode, its own sink (its
// card `btCard`; the phone's card has no way to it); on mainline the card's
// sink (its profile is the output, a profile switch replaces the sink), on
// droid the card's low-latency output (never the communication mode's own
// voip_rx, or a sink of another card): the HAL plays it on whatever the
// card's route is, a USB-C headset or hands-free included.
inline int callSink(const QList<Output> &outputs, uint32_t card, bool ucm, uint32_t btCard = uint32_t(-1))
{
    for (int i = 0; i < outputs.size(); ++i) {
        const Output &o = outputs.at(i);
        if (btCard != uint32_t(-1) ? o.card == btCard && o.bluetooth : o.card == card && (ucm || o.lowLatency))
            return i;
    }
    return -1;
}

// whether a source is a Bluetooth device's own (hands-free on mainline)
inline bool bluetoothSource(const char *name)
{
    return name && qstrncmp(name, "bluez_source.", 13) == 0;
}

// one input, as far as the call's microphone cares (mainline only); a
// sink's monitor is none
struct Input {
    Input(const QString &n, uint32_t i, uint32_t c, bool mon, bool bt = false)
        : name(n), index(i), card(c), monitor(mon), bluetooth(bt) {}
    QString name;
    uint32_t index, card;
    bool monitor, bluetooth;
};

// The source the call's microphone records from on mainline, or -1: a
// Bluetooth device's own in hands-free (its card `btCard`), else the
// phone card's; never a monitor. On droid the microphone stays where the
// policy and the card's input port put it.
inline int callSource(const QList<Input> &inputs, uint32_t card, uint32_t btCard = uint32_t(-1))
{
    for (int i = 0; i < inputs.size(); ++i) {
        const Input &s = inputs.at(i);
        if (s.monitor)
            continue;
        if (btCard != uint32_t(-1) ? s.card == btCard && s.bluetooth : s.card == card && !s.bluetooth)
            return i;
    }
    return -1;
}

// PulseAudio's null sink (module-null-sink, no card): sound that plays
// nowhere
inline bool nullSink(const Output &o)
{
    return o.card == uint32_t(-1) && o.name == QLatin1String("sink.null");
}

// Whether a call stream on sink `on` goes to the call's sink `to`: on
// droid from another output of the call's card (the policy's media
// output) or a Bluetooth device's sink (the policy sends the call to music
// mode, and the call is elsewhere: 2026-12-06, the ringback on AirPods,
// the call on the earpiece) or the null sink (the policy parks the call
// there while Bluetooth hands-free is on, where it is heard nowhere:
// 2026-12-06, the Jolla Phone with a SIM, a test tone not heard in the
// earbuds until moved to sink.fast); a sink not listed yet, or of another
// card, stays. On mainline from anywhere (the profile switch leaves it on
// the null sink too).
inline bool pullBack(const QList<Output> &outputs, uint32_t on, uint32_t to, uint32_t card, bool ucm)
{
    if (on == to)
        return false;
    if (ucm)
        return true;
    for (const Output &o : outputs)
        if (o.index == on)
            return o.card == card || o.bluetooth || nullSink(o);
    return false;
}

// A USB sound device's own name and id, by its ALSA card: what the call's
// route shows ("Kiwi Ears AD1 Pro") and remembers the microphone choice by
// ("usb:31b2:0113"). Droid's card does not say which device its USB port
// plays on; the kernel's does (/proc/asound/cards, and the card's usbid).
struct UsbCard { int number; QString name; };

// the USB cards in /proc/asound/cards: " 1 [AD1Pro         ]: USB-Audio -
// Kiwi Ears AD1 Pro" (the driver, then the card's own name)
inline QList<UsbCard> usbCards(const QString &cards)
{
    QList<UsbCard> found;
    static const QLatin1String usb("USB-Audio - ");
    for (const QString &line : cards.split(QLatin1Char('\n'))) {
        const int bracket = line.indexOf(QLatin1Char('['));
        const int driver = line.indexOf(QLatin1String("]: "));
        if (bracket < 0 || driver < bracket)
            continue;
        bool ok = false;
        const int number = line.left(bracket).trimmed().toInt(&ok);
        if (!ok || line.mid(driver + 3, usb.size()) != usb)
            continue;
        found << UsbCard{ number, line.mid(driver + 3 + usb.size()).trimmed() };
    }
    return found;
}

// what a device's microphone choice is remembered by: a USB one by its id
// (a card's usbid, "31b2:0113"), "usb" for any where that is not known
inline QString micKey(const Accessory &a, const QString &usbId)
{
    if (a.kind != QLatin1String("usb"))
        return a.id;
    return usbId.isEmpty() ? QStringLiteral("usb") : QStringLiteral("usb:") + usbId.trimmed();
}

// whether one of our own streams belongs to the call: the role "phone"
// (Voip's pulsesink and pulsesrc), or a client named in `clients` (a
// stream that carries no call role, as WebRTC's own PulseAudio device)
inline bool callStream(const char *role, const char *app, const QStringList &clients)
{
    if (role && qstrcmp(role, "phone") == 0)
        return true;
    return app && clients.contains(QString::fromUtf8(app));
}

}

#endif
