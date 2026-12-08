// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick 2.6
import Sailfish.Silica 1.0

// One chat effect over the room page (RoomPage's loader makes it while it
// plays and drops it after: nothing is left when idle). Plain items moved
// by animators (they run on the render thread where the scene graph has
// one), no images but the Twemoji the app draws its emoji with, no
// shaders. It takes no touch: the chat stays usable under it. The looks
// are the author's (2026-12-02); the numbers are listed in the 0.8.8
// report for his yes.
Item {
    id: effect

    // a name from effects.js
    property string name
    signal done()

    // stopped before it is unloaded: render-thread animators whose items
    // were destroyed mid-run are a known crash in Qt 5.6 (Paludan's crashes
    // on gestures, 0.8.8.x); halt() stops them and hides it, the page
    // unloads it a little later (RoomPage.stopFx)
    property bool playing: true
    function halt() {
        playing = false
        visible = false
    }

    enabled: false

    // The falling and rising effects are a stream (the author, 12-02: the
    // whole screen filled before it runs out): `count` particles set off
    // one by one over `emit` ms, each crossing the screen in `fast` to
    // `slow` ms, so from `slow` ms until `emit` ms every height has some.
    // Confetti: each flies up in 1000 to 1400 ms to a peak anywhere from
    // near the top to near the bottom, and falls back in 1400 to 1800 ms.
    readonly property var stream: ({
        "snowfall": { count: 50, emit: 4000, fast: 2500, slow: 3500 },
        "rainfall": { count: 70, emit: 3500, fast: 1000, slow: 1500 },
        "hearts": { count: 30, emit: 4000, fast: 2500, slow: 3500 },
        "spaceinvaders": { count: 24, emit: 4000, fast: 2500, slow: 3500 },
        "confetti": { count: 80, emit: 2500, fast: 2400, slow: 3200 }
    })
    readonly property var flow: stream[name] || ({ count: 0, emit: 0, fast: 0, slow: 0 })
    // the last particle's end, then done (fireworks: its last burst's)
    readonly property int duration: name === "fireworks" ? 3300 : flow.emit + flow.slow + 100

    Timer {
        running: true
        interval: effect.duration
        onTriggered: effect.done()
    }

    readonly property real unit: Theme.paddingSmall
    readonly property var confettiColours: ["#1e90ff", "#6b8e23", "#ffd700", "#ffc0cb", "#6a5acd", "#add8e6",
                                            "#ee82ee", "#98fb98", "#4682b4", "#f4a460", "#d2691e", "#dc143c"]
    readonly property var rainColours: ["#5dadec", "#3f8fd8", "#8cc8f5"]
    readonly property var fireworkColours: ["#ff5a5a", "#ffd23f", "#5ad1ff", "#9dff6a", "#ff7ae0", "#ffffff"]

    function pick(list) { return list[Math.floor(Math.random() * list.length)] }
    // when a particle sets off, and how long it takes across
    function setOff() { return Math.random() * flow.emit }
    function crossing() { return flow.fast + Math.random() * (flow.slow - flow.fast) }

    Loader {
        anchors.fill: parent
        sourceComponent: effect.name === "snowfall" || effect.name === "rainfall" ? fall
                       : effect.name === "confetti" ? confetti
                       : effect.name === "hearts" || effect.name === "spaceinvaders" ? emojiFall
                       : effect.name === "fireworks" ? fireworks
                       : null
    }

    // Snow: circles of random size, falling (the author's words); rain:
    // the snow in blue, faster (the author)
    Component {
        id: fall
        Item {
            readonly property bool rain: effect.name === "rainfall"
            Repeater {
                model: effect.flow.count
                Rectangle {
                    id: flake
                    readonly property real size: effect.unit * (1 + 2 * Math.random())
                    width: size; height: size; radius: size / 2
                    color: parent.rain ? effect.pick(effect.rainColours) : "#eaeaea"
                    x: Math.random() * (effect.width - size)
                    y: -size
                    SequentialAnimation {
                        running: effect.playing
                        PauseAnimation { duration: effect.setOff() }
                        YAnimator { target: flake; from: -flake.size; to: effect.height; duration: effect.crossing() }
                    }
                }
            }
        }
    }

    // Confetti: rectangles taller than wide, in random colours from a
    // fixed palette (Element's twelve), spraying up from the bottom
    Component {
        id: confetti
        Item {
            Repeater {
                model: effect.flow.count
                Rectangle {
                    id: bit
                    readonly property real peak: effect.height * (0.03 + 0.82 * Math.random())
                    readonly property int start: effect.setOff()
                    readonly property int up: 1000 + Math.random() * 400
                    readonly property int down: 1400 + Math.random() * 400
                    readonly property real startX: Math.random() * effect.width
                    // twice the first size (the author, 12-02: 6x12 px read small on the C2)
                    width: 2 * effect.unit; height: 4 * effect.unit
                    color: effect.pick(effect.confettiColours)
                    x: startX
                    y: effect.height
                    SequentialAnimation {
                        running: effect.playing
                        PauseAnimation { duration: bit.start }
                        YAnimator { target: bit; from: effect.height; to: bit.peak; duration: bit.up; easing.type: Easing.OutQuad }
                        YAnimator { target: bit; from: bit.peak; to: effect.height; duration: bit.down; easing.type: Easing.InQuad }
                    }
                    SequentialAnimation {
                        running: effect.playing
                        PauseAnimation { duration: bit.start }
                        XAnimator {
                            target: bit
                            from: bit.startX
                            to: bit.startX + (Math.random() - 0.5) * effect.width * 0.3
                            duration: bit.up + bit.down
                        }
                    }
                }
            }
        }
    }

    // Hearts and space invaders: the emoji themselves (the author; hearts
    // the plain red heart ❤️, 12-02), drawn as everywhere in the app
    // (Twemoji), hearts rising, invaders falling
    Component {
        id: emojiFall
        Item {
            id: emojiFlow
            readonly property bool rising: effect.name === "hearts"
            readonly property string glyph: rising ? "❤️" : "👾"
            // Twemoji's art even with Twemoji off (a picture, not text)
            readonly property url picture: rustrx.twemojiPicture(glyph)
            readonly property int full: Theme.iconSizeMedium
            Repeater {
                model: effect.flow.count
                Image {
                    id: bit
                    readonly property real size: emojiFlow.full * (0.6 + 0.4 * Math.random())
                    readonly property real from: emojiFlow.rising ? effect.height : -size
                    readonly property real to: emojiFlow.rising ? -size : effect.height
                    width: size; height: size
                    // one picture for all of them, scaled
                    sourceSize { width: emojiFlow.full; height: emojiFlow.full }
                    source: emojiFlow.picture
                    smooth: true
                    x: Math.random() * (effect.width - size)
                    y: from
                    SequentialAnimation {
                        running: effect.playing
                        PauseAnimation { duration: effect.setOff() }
                        YAnimator { target: bit; from: bit.from; to: bit.to; duration: effect.crossing() }
                    }
                    // no Twemoji picture for it: the glyph as text
                    Label {
                        visible: emojiFlow.picture.toString().length === 0
                        anchors.centerIn: parent
                        text: emojiFlow.glyph
                        font.pixelSize: bit.size * 0.8
                    }
                }
            }
        }
    }

    // Fireworks (the author: a hidden easter egg that pops, frugal): a
    // tiny rocket with a short trail flies up from the bottom to a point
    // around the middle and bursts into lines from there outwards that
    // dim out, drooping a little; three in a row
    Component {
        id: fireworks
        Item {
            Repeater {
                model: 3
                Item {
                    id: rocket
                    readonly property color colour: effect.pick(effect.fireworkColours)
                    readonly property real startX: effect.width * (0.25 + 0.5 * Math.random())
                    readonly property real burstX: effect.width * (0.3 + 0.4 * Math.random())
                    readonly property real burstY: effect.height * (0.25 + 0.25 * Math.random())
                    readonly property int start: index * 600
                    readonly property int flight: 700
                    readonly property real reach: Math.min(effect.width, effect.height) * 0.22
                    anchors.fill: parent

                    // the rocket and its trail, fading to nothing below it
                    Rectangle {
                        id: body
                        width: effect.unit / 2
                        height: effect.unit * 5
                        radius: width / 2
                        opacity: 0
                        x: rocket.startX
                        y: effect.height
                        gradient: Gradient {
                            GradientStop { position: 0; color: rocket.colour }
                            GradientStop { position: 1; color: "transparent" }
                        }
                        SequentialAnimation {
                            running: effect.playing
                            PauseAnimation { duration: rocket.start }
                            ParallelAnimation {
                                PropertyAction { target: body; property: "opacity"; value: 1 }
                                XAnimator { target: body; from: rocket.startX; to: rocket.burstX; duration: rocket.flight; easing.type: Easing.OutQuad }
                                YAnimator { target: body; from: effect.height; to: rocket.burstY; duration: rocket.flight; easing.type: Easing.OutQuad }
                            }
                            OpacityAnimator { target: body; from: 1; to: 0; duration: 80 }
                        }
                    }

                    // the burst: lines from the centre outwards, dimming
                    // out, the whole of it sinking a little
                    Item {
                        id: burst
                        x: rocket.burstX
                        y: rocket.burstY
                        opacity: 0
                        SequentialAnimation {
                            running: effect.playing
                            PauseAnimation { duration: rocket.start + rocket.flight }
                            ParallelAnimation {
                                OpacityAnimator { target: burst; from: 1; to: 0; duration: 1300; easing.type: Easing.InQuad }
                                YAnimator { target: burst; from: rocket.burstY; to: rocket.burstY + effect.unit * 6; duration: 1300; easing.type: Easing.InQuad }
                            }
                        }
                        Repeater {
                            model: 16
                            Item {
                                rotation: index * 360 / 16
                                Rectangle {
                                    id: line
                                    width: rocket.reach * 0.45
                                    height: Math.max(2, effect.unit / 3)
                                    y: -height / 2
                                    color: rocket.colour
                                    transformOrigin: Item.Left
                                    scale: 0
                                    SequentialAnimation {
                                        running: effect.playing
                                        PauseAnimation { duration: rocket.start + rocket.flight }
                                        ParallelAnimation {
                                            XAnimator { target: line; from: 0; to: rocket.reach * 0.55; duration: 900; easing.type: Easing.OutCubic }
                                            ScaleAnimator { target: line; from: 0.2; to: 1; duration: 500; easing.type: Easing.OutCubic }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
