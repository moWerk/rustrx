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
import QtQuick 2.6
import QtMultimedia 5.6
import Sailfish.Silica 1.0

// Where a sound or a video is, as Sailfish's own Slider (the author's ask,
// 12-22, after Element X): its dot follows the playback, a tap on the
// groove jumps there, a drag of the dot too. player: an Audio, MediaPlayer
// or Video, null until the first play; length: the duration known before
// it loads (ms). seekTo(ms) on a tap or at a drag's end.
Slider {
    id: seek
    property var player: null
    property real length: 0
    signal seekTo(real ms)

    readonly property real duration: player && player.duration > 0 ? player.duration : length
    readonly property bool playing: player !== null && player.playbackState === MediaPlayer.PlayingState
    minimumValue: 0
    maximumValue: Math.max(1, duration)
    // the timer moves it every frame: the Slider's own 300 ms easing would trail
    animateValue: false
    leftMargin: Theme.paddingLarge
    rightMargin: Theme.paddingLarge

    // Qt reports the position now and then (positionChanged): between two
    // reports the dot goes on from the last one by the time since it, at
    // the playback's speed, 60 times a second
    property real basePos
    property real baseAt
    function rebase() {
        if (!player) return
        basePos = player.position
        baseAt = Date.now()
        if (!down) value = basePos
    }
    Connections {
        target: seek.player
        onPositionChanged: seek.rebase()
    }
    onPlayingChanged: rebase()
    onPlayerChanged: rebase()
    Timer {
        interval: 16
        repeat: true
        running: seek.playing && !seek.down && Qt.application.state === Qt.ApplicationActive
        onTriggered: seek.value = Math.min(seek.maximumValue,
                                           seek.basePos + (Date.now() - seek.baseAt) * (seek.player.playbackRate || 1))
    }
    onReleased: {
        basePos = value
        baseAt = Date.now()
        seekTo(value)
    }
}
