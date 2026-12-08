// SPDX-License-Identifier: GPL-3.0-or-later
// src/CallRoutePlan.h: which card, sink and port a call takes and where the
// sink goes back to (audit T4). src/CallRoute.cpp: nothing waits on the
// calling thread (audit B7): against a PulseAudio that never answers (a
// socket nobody serves) the calls return at once, the route gives up
// after its time limit, and destroying it while a step hangs is bounded.
// Once more against this machine's own sound server, where there is one:
// the steps run through to the end (a desktop has no communication mode,
// so nothing is switched).
//
// Each test names the bug it exists to catch ("Planted-bug:"); it was
// trusted only after failing against that bug planted on purpose.
#include <QElapsedTimer>
#include <QLocalServer>
#include <QMutex>
#include <QTemporaryDir>
#include <QtTest>
#include "CallRoute.h"
#include "Keys.h"

using namespace CallRoutePlan;

static QMutex s_lock;
static QStringList s_log;
static QtMessageHandler s_previous = nullptr;

static void capture(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    {
        QMutexLocker lock(&s_lock);
        s_log << message;
    }
    if (s_previous)
        s_previous(type, context, message);
}

static int logged(const QString &part)
{
    QMutexLocker lock(&s_lock);
    int n = 0;
    for (const QString &line : s_log)
        n += line.contains(part) ? 1 : 0;
    return n;
}

// the Jolla Phone's output and microphone input, nothing plugged (2026-12-06)
static Sink droidOut()
{
    return Sink{ "sink.primary_output", "output-speaker",
                 { "output-parking", "output-earpiece", "output-speaker", "output-wired_headset", "output-wired_headphone",
                   "output-usb_device", "output-usb_headset", "output-bluetooth_sco" },
                 { "output-parking", "output-speaker" } };
}
static Source droidIn()
{
    return Source{ "source.primary_input", "input-builtin_mic",
                   { "input-parking", "input-builtin_mic", "input-back_mic", "input-wired_headset",
                     "input-bluetooth_sco_headset", "input-usb_device", "input-usb_headset" },
                   { "input-parking", "input-builtin_mic", "input-back_mic" } };
}

class TestCallRoute : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { s_previous = qInstallMessageHandler(capture); }
    // The mainline Pro1-X's card as pactl lists it (2026-11-19): the call
    // goes to the HiFi earpiece profile, never a Voice Call one, the
    // speaker button to HiFi's speaker, headphones stay headphones.
    // Planted-bug: ucmProfile matches "Voice Call (Earpiece, Mic)" first.
    void mainlineProfiles()
    {
        const CallRoutePlan::Card pro1x{ QStringLiteral("alsa_card.Pro1X"), QStringLiteral("HiFi (Mic, Speaker)"),
            { QStringLiteral("Voice Call (Earpiece, Mic)"), QStringLiteral("Voice Call (Headphones, Mic)"),
              QStringLiteral("Voice Call (Mic, Speaker)"), QStringLiteral("HiFi (Earpiece, Mic)"),
              QStringLiteral("HiFi (Headphones, Mic)"), QStringLiteral("HiFi (Mic, Speaker)"), QStringLiteral("off") } };
        const CallRoutePlan::Card droid{ QStringLiteral("droid_card.primary"), QStringLiteral("default"),
            { QStringLiteral("default"), QStringLiteral("communication") } };
        QCOMPARE(CallRoutePlan::ucmCard({ droid }), -1);
        QCOMPARE(CallRoutePlan::ucmCard({ droid, pro1x }), 1);
        QCOMPARE(CallRoutePlan::card({ pro1x }), -1);
        QCOMPARE(CallRoutePlan::ucmCallProfile(pro1x, pro1x.active, false), QStringLiteral("HiFi (Earpiece, Mic)"));
        QCOMPARE(CallRoutePlan::ucmCallProfile(pro1x, pro1x.active, true), QStringLiteral("HiFi (Mic, Speaker)"));
        QCOMPARE(CallRoutePlan::ucmCallProfile(pro1x, QStringLiteral("HiFi (Headphones, Mic)"), false),
                 QStringLiteral("HiFi (Headphones, Mic)"));
    }

    // The same card since its headset microphone came (2026-12-06): each
    // output is listed with "Headset" before "Mic", and the call took the
    // headset microphone with nothing plugged in (b10).
    // Planted-bug: ucmProfile takes the first match again.
    void mainlineProfilesWithAHeadsetMicrophone()
    {
        const CallRoutePlan::Card pro1x{ QStringLiteral("alsa_card.Pro1X"), QStringLiteral("HiFi (Mic, Speaker)"),
            { QStringLiteral("Voice Call (Earpiece, Headset)"), QStringLiteral("Voice Call (Earpiece, Mic)"),
              QStringLiteral("Voice Call (Headphones, Headset)"), QStringLiteral("Voice Call (Headphones, Mic)"),
              QStringLiteral("Voice Call (Headset, Speaker)"), QStringLiteral("Voice Call (Mic, Speaker)"),
              QStringLiteral("HiFi (Earpiece, Headset)"), QStringLiteral("HiFi (Earpiece, Mic)"),
              QStringLiteral("HiFi (Headphones, Headset)"), QStringLiteral("HiFi (Headphones, Mic)"),
              QStringLiteral("HiFi (Headset, Speaker)"), QStringLiteral("HiFi (Mic, Speaker)"), QStringLiteral("off") } };
        QCOMPARE(CallRoutePlan::ucmCard({ pro1x }), 0);
        QCOMPARE(CallRoutePlan::ucmCallProfile(pro1x, pro1x.active, false), QStringLiteral("HiFi (Earpiece, Mic)"));
        QCOMPARE(CallRoutePlan::ucmCallProfile(pro1x, pro1x.active, true), QStringLiteral("HiFi (Mic, Speaker)"));
        // a headset that was on before the call keeps its profile
        QCOMPARE(CallRoutePlan::ucmCallProfile(pro1x, QStringLiteral("HiFi (Headphones, Headset)"), false),
                 QStringLiteral("HiFi (Headphones, Headset)"));
        // a card with only the headset variant still gets it
        const CallRoutePlan::Card onlyHeadset{ QStringLiteral("alsa_card.x"), QStringLiteral("HiFi (Headset, Speaker)"),
            { QStringLiteral("HiFi (Earpiece, Headset)"), QStringLiteral("HiFi (Headset, Speaker)") } };
        QCOMPARE(CallRoutePlan::ucmCallProfile(onlyHeadset, onlyHeadset.active, false), QStringLiteral("HiFi (Earpiece, Headset)"));
    }

    void init()
    {
        QMutexLocker lock(&s_lock);
        s_log.clear();
    }

    // Planted-bug: a card counts without its communication profile (a
    // desktop's card would be switched).
    void theCardWithACommunicationMode()
    {
        QCOMPARE(card({}), -1);
        QCOMPARE(card({ Card{ "alsa", "output:analog-stereo", { "output:analog-stereo", "off" } } }), -1);
        QCOMPARE(card({ Card{ "alsa", "a", { "a" } }, Card{ "droid_card.primary", "default", { "default", "communication" } } }), 1);
        // not by a part of the name
        QCOMPARE(card({ Card{ "x", "a", { "communication-hfp" } } }), -1);
    }

    // Planted-bug: the earpiece taken over a plugged headset. Planted-bug:
    // a headset port taken that is there but unplugged. Planted-bug: a
    // wired headset's microphone (its jack knows it) asked about or left out.
    void aWiredHeadset()
    {
        const QList<Sink> sinks{ Sink{ "hdmi", "hdmi-out", { "hdmi-out" }, { "hdmi-out" } },
                                 Sink{ "sink.primary", "output-speaker",
                                       { "output-speaker", "output-earpiece", "output-wired_headset" },
                                       { "output-speaker", "output-earpiece" } } };
        QCOMPARE(sink(sinks), 1);
        QCOMPARE(sink({ sinks.first() }), -1);
        QVERIFY(accessories(sinks.at(1), droidIn(), {}).isEmpty());   // unplugged
        Sink plugged = sinks.at(1);
        plugged.available << "output-wired_headset";
        Source in = droidIn();
        in.available << "input-wired_headset";
        const QList<Accessory> headset = accessories(plugged, in, {});
        QCOMPARE(headset.size(), 1);
        QVERIFY(!needsMicChoice(headset.first(), false));
        QCOMPARE(route(&headset.first(), false, false).port, QStringLiteral("output-wired_headset"));
        QCOMPARE(route(&headset.first(), false, false).inPort, QStringLiteral("input-wired_headset"));
        QCOMPARE(route(&headset.first(), true, false).port, QStringLiteral("output-speaker"));
        Sink phones = sinks.at(1);
        phones.available << "output-wired_headphone";
        const QList<Accessory> headphones = accessories(phones, droidIn(), {});
        QCOMPARE(route(&headphones.first(), false, false).port, QStringLiteral("output-wired_headphone"));
        QCOMPARE(route(&headphones.first(), false, false).inPort, QStringLiteral("input-builtin_mic"));
    }

    // What the route shows and remembers a USB device by. Planted-bug: the
    // phone's own card taken for a USB one. Planted-bug: the driver's name
    // shown ("USB-Audio") instead of the device's. Planted-bug: a USB
    // choice kept for every USB device although its id is known.
    void aUsbDevicesName()
    {
        const QString cards = QStringLiteral(
            " 0 [mt6858mt6369   ]: mt6858-mt6369 - mt6858-mt6369\n"
            "                      mt6858-mt6369\n"
            " 1 [AD1Pro         ]: USB-Audio - Kiwi Ears AD1 Pro\n"
            "                      Kiwi Ears Kiwi Ears AD1 Pro at usb-11201000.usb-1, high speed\n");
        const QList<UsbCard> usb = usbCards(cards);
        QCOMPARE(usb.size(), 1);
        QCOMPARE(usb.first().number, 1);
        QCOMPARE(usb.first().name, QStringLiteral("Kiwi Ears AD1 Pro"));
        QVERIFY(usbCards(QStringLiteral("--- no soundcards ---")).isEmpty());
        Accessory dongle{ "usb", "usb", "Kiwi Ears AD1 Pro", "output-usb_headset", "input-usb_headset", QString() };
        QCOMPARE(micKey(dongle, "31b2:0113\n"), QStringLiteral("usb:31b2:0113"));
        QCOMPARE(micKey(dongle, QString()), QStringLiteral("usb"));
        const Accessory car{ "bluez_card.0C_29", "car", "Car", "output-bluetooth_sco", "input-bluetooth_sco_headset", "handsfree_head_unit" };
        QCOMPARE(micKey(car, "31b2:0113"), QStringLiteral("bluez_card.0C_29"));
    }

    // Planted-bug: "parking" restored as it was (no output at all after
    // the call).
    void whereTheSinkGoesBack()
    {
        QCOMPARE(restorePort("output-parking"), QStringLiteral("output-speaker"));
        QCOMPARE(restorePort(QString()), QStringLiteral("output-speaker"));
        QCOMPARE(restorePort("output-wired_headset"), QStringLiteral("output-wired_headset"));
        QCOMPARE(restorePort("output-earpiece"), QStringLiteral("output-earpiece"));
    }

    // The sinks as the two phones list them during a call (2026-12-05).
    // Planted-bug: the card's first sink on droid (the Jolla Phone's
    // deep_buffer, 470 ms). Planted-bug: the communication mode's voip_rx
    // or another card's low-latency sink. Planted-bug: mainline waits for a
    // low-latency flag its sinks never carry. Planted-bug: music mode played
    // on the phone's sink.
    void whereTheCallsStreamsPlay()
    {
        const uint32_t none = uint32_t(-1);
        const QList<Output> jp26{ Output{ "sink.primary_output", 0, 0, false }, Output{ "sink.deep_buffer", 1, 0, false },
                                  Output{ "sink.null", 3, none, false }, Output{ "sink.voip_rx", 6, 0, false },
                                  Output{ "sink.fast", 2, 0, true } };
        QCOMPARE(jp26.at(callSink(jp26, 0, false)).name, QStringLiteral("sink.fast"));
        const QList<Output> c2{ Output{ "sink.primary_output", 0, 0, false }, Output{ "sink.fast", 1, 0, true },
                                Output{ "sink.null", 2, none, false }, Output{ "sink.voip_rx", 6, 0, false } };
        QCOMPARE(c2.at(callSink(c2, 0, false)).name, QStringLiteral("sink.fast"));
        // no low-latency output: the policy's sink stays
        QCOMPARE(callSink({ c2.at(0), c2.at(2), c2.at(3) }, 0, false), -1);
        // only the call's card
        QCOMPARE(callSink({ c2.at(0), Output{ "bluez_sink.fast", 7, 4, true } }, 0, false), -1);
        // music mode: the device's own sink, not the phone's
        const QList<Output> bt{ c2.at(1), Output{ "bluez_sink.40_DA.a2dp_sink", 9, 5, false, true } };
        QCOMPARE(callSink(bt, 0, false, 5), 1);
        QCOMPARE(callSink(bt, 0, false, 6), -1);
        QVERIFY(bluetoothSink("bluez_sink.40_DA.a2dp_sink"));
        QVERIFY(!bluetoothSink("sink.fast"));
        QVERIFY(!bluetoothSink(nullptr));
        // mainline: the card's sink, whatever it is called
        const QList<Output> ucm{ Output{ "sink.null", 0, none, false },
                                 Output{ "alsa_output.platform-sound.HiFi__Earpiece__sink", 5, 1, false } };
        QCOMPARE(callSink(ucm, 1, true), 1);
        QCOMPARE(callSink(ucm, 2, true), -1);
    }

    // Planted-bug: a call stream left on a Bluetooth device's sink while
    // the call is on the phone (2026-12-06: the ringback on AirPods, the
    // call on the earpiece). Planted-bug: another card's own sink taken. Planted-bug: a sink not listed taken
    // for the card's. Planted-bug: mainline's stream left on the null sink.
    // Planted-bug: the call left on the null sink on droid (2026-12-06,
    // Bluetooth hands-free with a SIM: the policy parks it there, and the
    // earbuds heard nothing).
    void whichSinksTheCallIsPulledFrom()
    {
        const uint32_t none = uint32_t(-1);
        const QList<Output> jp26{ Output{ "sink.primary_output", 0, 0, false }, Output{ "sink.deep_buffer", 1, 0, false },
                                  Output{ "sink.fast", 2, 0, true }, Output{ "sink.null", 3, none, false },
                                  Output{ "bluez_sink.00_11_22_33_44_55.a2dp_sink", 40, 7, false, true },
                                  Output{ "alsa_output.usb", 42, 8, false } };
        QVERIFY(pullBack(jp26, 1, 2, 0, false));     // the media output
        QVERIFY(pullBack(jp26, 0, 2, 0, false));
        QVERIFY(!pullBack(jp26, 2, 2, 0, false));    // there already
        QVERIFY(pullBack(jp26, 40, 2, 0, false));    // music mode, the call elsewhere (the ringback on AirPods)
        QVERIFY(!pullBack(jp26, 40, 40, 0, false));  // music mode, the call there
        QVERIFY(pullBack(jp26, 2, 40, 0, false));    // to music mode
        QVERIFY(!pullBack(jp26, 42, 2, 0, false));   // another card's own
        QVERIFY(!pullBack(jp26, 41, 2, 0, false));   // not listed
        QVERIFY(pullBack(jp26, 3, 2, 0, false));     // the null sink, on droid (hands-free)
        QVERIFY(pullBack(jp26, 3, 40, 0, false));    // and to music mode
        QVERIFY(!nullSink(Output{ "sink.voip_rx", 6, 0, false }));
        QVERIFY(!nullSink(Output{ "sink.null", 3, 0, false }));   // a card's sink of that name is not it
        // mainline: from the null sink to the card's new sink
        const QList<Output> ucm{ Output{ "sink.null", 0, none, false }, Output{ "alsa_output.HiFi", 5, 1, false } };
        QVERIFY(pullBack(ucm, 0, 5, 1, true));
        QVERIFY(!pullBack(ucm, 5, 5, 1, true));
    }

    // Planted-bug: any stream of ours follows (a notification's sound
    // played through the call's sink). Planted-bug: a client name that is
    // not followed counts (every app's WebRTC streams would).
    void whichStreamsAreTheCalls()
    {
        const QStringList none;
        const QStringList webRtc{ QStringLiteral("WEBRTC VoiceEngine") };
        QVERIFY(callStream("phone", "Rustrx", none));
        QVERIFY(!callStream("event", "Rustrx", none));
        QVERIFY(!callStream("x-maemo", "WEBRTC VoiceEngine", none));
        QVERIFY(callStream("x-maemo", "WEBRTC VoiceEngine", webRtc));
        QVERIFY(callStream(nullptr, "WEBRTC VoiceEngine", webRtc));
        QVERIFY(!callStream(nullptr, nullptr, webRtc));
        QVERIFY(!callStream("phonebook", "Rustrx", none));
    }

    // A USB-C dongle with in-ear phones (Kiwi Ears AD1 Pro, 2026-12-06):
    // output-usb_headset and input-usb_headset available, though the plug
    // has no microphone. Planted-bug: only the wired ports known (heard on
    // the earpiece). Planted-bug: the dongle's microphone taken unasked
    // (nothing heard). Planted-bug: the speaker button not over it.
    void aUsbDongle()
    {
        Sink out = droidOut();
        Source in = droidIn();
        out.available << "output-usb_headset";
        in.available << "input-usb_headset";
        const QList<Accessory> there = accessories(out, in, {});
        QCOMPARE(there.size(), 1);
        QCOMPARE(there.first().kind, QStringLiteral("usb"));
        QVERIFY(needsMicChoice(there.first(), false));
        QVERIFY(!needsMicChoice(there.first(), true));
        QCOMPARE(route(&there.first(), false, false).port, QStringLiteral("output-usb_headset"));
        QCOMPARE(route(&there.first(), false, false).inPort, QStringLiteral("input-builtin_mic"));
        QCOMPARE(route(&there.first(), false, true).inPort, QStringLiteral("input-usb_headset"));
        QCOMPARE(route(&there.first(), true, true).port, QStringLiteral("output-speaker"));
        QCOMPARE(route(&there.first(), true, true).inPort, QStringLiteral("input-builtin_mic"));
        QCOMPARE(route(nullptr, false, false).port, QStringLiteral("output-earpiece"));
    }

    // Bluetooth: music mode only (no SIM: no hands-free) plays on the
    // device's own sink with the phone's microphone; hands-free takes both
    // and never asks. Planted-bug: music mode taken as hands-free.
    void bluetooth()
    {
        const BtCard music{ "bluez_card.40_DA", "a2dp_sink", "AirPods Pro", "headphone", { "a2dp_sink", "off" } };
        QList<Accessory> there = accessories(droidOut(), droidIn(), { music });
        QCOMPARE(there.size(), 1);
        Route r = route(&there.first(), false, false);
        QVERIFY(r.btSink);
        QCOMPARE(r.inPort, QStringLiteral("input-builtin_mic"));
        const BtCard car{ "bluez_card.0C_29", "a2dp_sink", "Car", "car", { "a2dp_sink", "handsfree_head_unit", "off" } };
        there = accessories(droidOut(), droidIn(), { car });
        QCOMPARE(there.first().kind, QStringLiteral("car"));
        QVERIFY(!needsMicChoice(there.first(), false));
        r = route(&there.first(), false, false);
        QVERIFY(!r.btSink);
        QCOMPARE(r.btProfile, QStringLiteral("handsfree_head_unit"));
        QCOMPARE(r.port, QStringLiteral("output-bluetooth_sco"));
        QCOMPARE(r.inPort, QStringLiteral("input-bluetooth_sco_headset"));
    }

    // Mainline (the Pro1-X, PulseAudio's bluez5 with oFono's backend):
    // hands-free is the device's own sink and source, no port of the
    // phone's card; music mode its own sink with the phone's microphone;
    // the speaker button over both. Planted-bug: hands-free on mainline
    // routed to droid's output-bluetooth_sco port (heard nowhere).
    // Planted-bug: the microphone left on the phone in hands-free.
    // Planted-bug: a monitor or another card's source taken for the call's.
    void bluetoothOnMainline()
    {
        const uint32_t none = uint32_t(-1);
        const BtCard buds{ "bluez_card.23_07", "a2dp_sink", "Moondrop Space Travel", "headset",
                           { "a2dp_sink", "handsfree_head_unit", "off" } };
        // mainline has no droid ports: nothing plugged is seen, Bluetooth is
        QList<Accessory> there = accessories(Sink(), Source(), { buds });
        QCOMPARE(there.size(), 1);
        Route r = route(&there.first(), false, false, true);
        QVERIFY(r.btSink);
        QVERIFY(r.btSource);
        QCOMPARE(r.btCard, QStringLiteral("bluez_card.23_07"));
        QCOMPARE(r.btProfile, QStringLiteral("handsfree_head_unit"));
        QVERIFY(r.port != QLatin1String("output-bluetooth_sco"));
        // the same device on droid keeps the card's ports
        QVERIFY(!route(&there.first(), false, false).btSink);
        QVERIFY(!route(&there.first(), false, false).btSource);
        // the loudspeaker goes over it
        r = route(&there.first(), true, false, true);
        QVERIFY(!r.btSink);
        QVERIFY(!r.btSource);
        QVERIFY(r.btCard.isEmpty());
        // music mode only: its sink, the phone's microphone
        const BtCard music{ "bluez_card.23_07", "a2dp_sink", "Moondrop Space Travel", "headset", { "a2dp_sink", "off" } };
        there = accessories(Sink(), Source(), { music });
        r = route(&there.first(), false, false, true);
        QVERIFY(r.btSink);
        QVERIFY(!r.btSource);
        // the sink: the device's own, hands-free on mainline too
        const QList<Output> outs{ Output{ "sink.null", 1, none, false },
                                  Output{ "alsa_output.Pro1X.HiFi__Earpiece__sink", 0, 0, false },
                                  Output{ "bluez_sink.23_07.handsfree_head_unit", 7, 3, false, true } };
        QCOMPARE(callSink(outs, 0, true, 3), 2);
        QCOMPARE(callSink(outs, 0, true), 1);
        QVERIFY(pullBack(outs, 7, 0, 0, true));   // back from the device to the phone
        // the source: the device's own, else the phone card's; never a monitor
        const QList<Input> ins{ Input{ "alsa_output.Pro1X.HiFi__Earpiece__sink.monitor", 0, 0, true },
                                Input{ "alsa_input.Pro1X.HiFi__Mic__source", 1, 0, false },
                                Input{ "source.null", 3, none, false },
                                Input{ "bluez_sink.23_07.handsfree_head_unit.monitor", 8, 3, true, false },
                                Input{ "bluez_source.23_07.handsfree_head_unit", 9, 3, false, true } };
        QCOMPARE(callSource(ins, 0, 3), 4);
        QCOMPARE(callSource(ins, 0), 1);
        QCOMPARE(callSource(ins, 0, 5), -1);
        QCOMPARE(callSource({ ins.at(0), ins.at(2) }, 0), -1);
        QVERIFY(bluetoothSource("bluez_source.23_07.handsfree_head_unit"));
        QVERIFY(!bluetoothSource("alsa_input.Pro1X.HiFi__Mic__source"));
        QVERIFY(!bluetoothSource(nullptr));
    }

    // Planted-bug: a device plugged in during the call does not take it;
    // the phone chosen is overruled by one already there; one that went
    // keeps the call; the start not on the first device.
    void whichDeviceTheCallIsOn()
    {
        Sink out = droidOut();
        out.available << "output-usb_headset";
        const BtCard airpods{ "bluez_card.40_DA", "a2dp_sink", "AirPods Pro", "headphone", { "a2dp_sink" } };
        const QList<Accessory> both = accessories(out, droidIn(), { airpods });
        const QList<Accessory> usb = accessories(out, droidIn(), {});
        QCOMPARE(pick(both, {}, kAuto), QStringLiteral("usb"));
        QCOMPARE(pick({}, {}, kAuto), QString());
        QCOMPARE(pick(usb, { "usb" }, QString()), QString());
        QCOMPARE(pick(both, { "usb" }, QString()), QStringLiteral("bluez_card.40_DA"));
        QCOMPARE(pick(both, { "usb", "bluez_card.40_DA" }, "usb"), QStringLiteral("usb"));
        QCOMPARE(pick(usb, { "usb", "bluez_card.40_DA" }, "bluez_card.40_DA"), QString());
    }

    // Planted-bug: a headset unplugged during the call restored.
    // Planted-bug: the loudspeaker after the call with the dongle still in.
    void unpluggedIsNotRestored()
    {
        const QStringList there{ "output-speaker", "output-earpiece" };
        QCOMPARE(restorePort("output-usb_headset", there), QStringLiteral("output-speaker"));
        QCOMPARE(restorePort("output-earpiece", there), QStringLiteral("output-earpiece"));
        QCOMPARE(restoreInPort("input-usb_headset", { "input-builtin_mic" }), QStringLiteral("input-builtin_mic"));
        // nothing playing before the call, the dongle still in: to it
        QCOMPARE(restorePort("output-parking", { "output-speaker", "output-usb_headset" }), QStringLiteral("output-usb_headset"));
        QCOMPARE(restorePort("output-parking", there), QStringLiteral("output-speaker"));
        QCOMPARE(restorePort(QString(), { "output-speaker", "output-wired_headphone" }), QStringLiteral("output-wired_headphone"));
        // droid lists the earpiece as not available; it is there all the same
        // (b4). Planted-bug: the earpiece restored as the loudspeaker.
        QCOMPARE(restorePort("output-earpiece", { "output-parking", "output-speaker" }), QStringLiteral("output-earpiece"));
    }

    // Planted-bug: no time limit (the route stays busy for good and a
    // speaker toggle never comes). Planted-bug: setActive waits for the
    // route (the GUI freezes for the time limit).
    void aHungPulseAudioHoldsNothingUp()
    {
        QTemporaryDir dir;
        QLocalServer silent;   // listens, never answers
        QVERIFY(silent.listen(dir.path() + "/native"));
        qputenv("PULSE_SERVER", ("unix:" + dir.path() + "/native").toUtf8());
        CallRoute route;
        QElapsedTimer t;
        t.start();
        route.setActive(true);
        route.setSpeaker(true);
        route.setSpeaker(false);
        QVERIFY2(t.elapsed() < 200, qPrintable(QString::number(t.elapsed())));
        QVERIFY(!route.idle());
        QTRY_VERIFY_WITH_TIMEOUT(route.idle(), Keys::kCallRouteTimeoutMs + 3000);
        QCOMPARE(logged("call route given up"), 1);
        QVERIFY(t.elapsed() >= Keys::kCallRouteTimeoutMs - 100);
        // the end of the call: nothing was switched, nothing to wait for
        t.restart();
        route.setActive(false);
        QTRY_VERIFY_WITH_TIMEOUT(route.idle(), 1000);
        QVERIFY(t.elapsed() < 1000);
        qunsetenv("PULSE_SERVER");
    }

    // Planted-bug: the destructor waits for the hung step (quitting
    // during a call hangs). Run under valgrind or ASan for the rest.
    void destroyedWhileAStepHangs()
    {
        QTemporaryDir dir;
        QLocalServer silent;
        QVERIFY(silent.listen(dir.path() + "/native"));
        qputenv("PULSE_SERVER", ("unix:" + dir.path() + "/native").toUtf8());
        QElapsedTimer t;
        {
            CallRoute route;
            route.setActive(true);
            QTest::qWait(100);
            t.start();
        }
        QVERIFY2(t.elapsed() < Keys::kCallRouteQuitWaitMs + 500, qPrintable(QString::number(t.elapsed())));
        QCOMPARE(logged("still busy on quitting"), 1);
        // and right after creating it, before PulseAudio's thread ran
        t.restart();
        {
            CallRoute route;
            route.setSpeaker(true);
            route.setActive(true);
        }
        QVERIFY2(t.elapsed() < Keys::kCallRouteQuitWaitMs + 500, qPrintable(QString::number(t.elapsed())));
        qunsetenv("PULSE_SERVER");
    }

    // Planted-bug: the cards' list never reaches its end handler (the
    // route stays busy). Skipped where no sound server runs (CI).
    void thisMachinesSoundServer()
    {
        CallRoute route;
        route.setActive(true);
        QTRY_VERIFY_WITH_TIMEOUT(route.idle(), Keys::kCallRouteTimeoutMs + 3000);
        if (logged("call route given up") && logged("at connecting"))
            QSKIP("no sound server here");
        QCOMPARE(logged("call route given up"), 0);
        QCOMPARE(logged("no communication mode") + logged("call route on"), 1);
        // the ringback may play: the first pass is over (a desktop without
        // a communication mode too). Planted-bug: never settled there.
        QTRY_VERIFY(route.settled());
        route.setActive(false);
        QTRY_VERIFY_WITH_TIMEOUT(route.idle(), Keys::kCallRouteTimeoutMs + 3000);
        QCOMPARE(logged("call route given up"), 0);
        QTRY_VERIFY(!route.settled());
    }

    // Planted-bug: a call whose route gives up never settles (its ringback
    // would never play).
    void aRouteThatGivesUpSettles()
    {
        QTemporaryDir dir;
        QLocalServer silent;
        QVERIFY(silent.listen(dir.filePath(QStringLiteral("native"))));
        qputenv("PULSE_SERVER", ("unix:" + dir.filePath(QStringLiteral("native"))).toUtf8());
        CallRoute route;
        route.setActive(true);
        QTRY_VERIFY_WITH_TIMEOUT(route.settled(), Keys::kCallRouteTimeoutMs + 3000);
        route.setActive(false);
        QTRY_VERIFY_WITH_TIMEOUT(route.idle(), Keys::kCallRouteTimeoutMs + 3000);
        qunsetenv("PULSE_SERVER");
    }
};

QTEST_GUILESS_MAIN(TestCallRoute)
#include "tst_callroute.moc"
