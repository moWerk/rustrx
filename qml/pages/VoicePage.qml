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
import Sailfish.Silica 1.0
import "../components"

// A voice message: recording from the moment the page opens; Pause (and
// Resume), Discard and Send right under it (Tealk). Leaving the page
// without sending throws it away.
Page {
    id: page

    property string roomId
    // the room's composer: a drafted message goes along as the caption
    property var takeCaption
    // the room's composer: the message being replied to, if any, taken as
    // the voice message goes (it answers it)
    property var takeReply
    property bool sent
    // Send pressed: the recorder closes the file, then it goes
    property bool sending
    property bool started
    readonly property bool live: voice.recording && !voice.paused && !sending

    // once the page is in place: GStreamer's set-up stalled the push
    onStatusChanged: {
        if (status === PageStatus.Active && !started) {
            started = true
            voice.start()
        }
    }

    function togglePause() {
        if (voice.paused)
            voice.resume()
        else
            voice.pause()
    }

    function send() {
        sending = true
        voice.finish()
    }

    Connections {
        target: voice
        onFinished: {
            if (!page.sending)
                return
            rustrx.sendVoice(page.roomId, path, durationMs, page.takeCaption ? page.takeCaption() : "",
                             page.takeReply ? page.takeReply() : "")
            page.sent = true
            pageStack.pop()
        }
        // a failure while the file was being closed: the buttons back
        onStateChanged: if (page.sending && voice.error.length) page.sending = false
    }

    // a back swipe leaves and throws the recording away, as on any page
    // (the author, 12-02: it must be leavable; the 0.8 audit had locked
    // it while recording), saying so once it held something; not while
    // a send closes the file
    backNavigation: !sending

    Component.onDestruction: {
        if (sent) return
        //: a notice after leaving the voice recorder with a recording in it
        //% "Voice message discarded"
        if (voice.duration > 0) Notices.show(qsTrId("rustrx-no-voice-discarded"), Notice.Short)
        voice.discard()
    }

    // debug: pause after 1.5 s and resume a second later (unattended tests)
    DebugValue { id: debugRecord; name: "debugRecord"; defaultValue: false }
    Timer { running: debugRecord.value === true && page.started; interval: 1500; onTriggered: { voice.pause(); debugResume.start() } }
    Timer { id: debugResume; interval: 1000; onTriggered: voice.resume() }

    // what this page is, as on every other page (the author, 12-02); the
    // pulley entry's words
    PageHeader {
        id: header
        title: qsTrId("rustrx-me-record-voice")
    }

    Column {
        anchors.centerIn: parent
        width: parent.width
        spacing: Theme.paddingLarge

        Label {
            anchors.horizontalCenter: parent.horizontalCenter
            // what was heard, the pauses not counted (the recorder counts it)
            text: Format.formatDuration(voice.duration / 1000, Formatter.DurationShort)
            font.pixelSize: Theme.fontSizeHuge
            color: page.live ? Theme.highlightColor : Theme.primaryColor
        }

        // the record button, with the tuning fork's ripple from Beatfork:
        // two rings grow out of it and fade, every 1.2 s while recording;
        // a tap pauses and resumes, as the Pause button does
        Item {
            id: button
            anchors.horizontalCenter: parent.horizontalCenter
            width: Theme.itemSizeHuge
            height: width

            property int rippleCount: 0
            Timer {
                interval: 1200
                repeat: true
                running: page.live
                triggeredOnStart: true
                onTriggered: button.rippleCount++
            }

            Rectangle {
                id: ripple1
                anchors.centerIn: parent
                width: parent.width * 0.8
                height: width
                radius: width / 2
                color: "transparent"
                border.color: Theme.highlightColor
                border.width: Theme.paddingSmall / 2
                opacity: 0.0
                ParallelAnimation {
                    id: ripple1Anim
                    NumberAnimation { target: ripple1; property: "scale"; from: 1.0; to: 2.0; duration: 700; easing.type: Easing.OutQuad }
                    NumberAnimation { target: ripple1; property: "opacity"; from: 0.7; to: 0.0; duration: 700; easing.type: Easing.InQuad }
                }
            }
            Rectangle {
                id: ripple2
                anchors.centerIn: parent
                width: parent.width * 0.8
                height: width
                radius: width / 2
                color: "transparent"
                border.color: Theme.highlightColor
                border.width: Theme.paddingSmall / 3
                opacity: 0.0
                SequentialAnimation {
                    id: ripple2Anim
                    PauseAnimation { duration: 200 }
                    ParallelAnimation {
                        NumberAnimation { target: ripple2; property: "scale"; from: 1.0; to: 1.7; duration: 600; easing.type: Easing.OutQuad }
                        NumberAnimation { target: ripple2; property: "opacity"; from: 0.45; to: 0.0; duration: 600; easing.type: Easing.InQuad }
                    }
                }
            }
            onRippleCountChanged: if (page.live) { ripple1Anim.restart(); ripple2Anim.restart() }

            BackgroundItem {
                anchors.centerIn: parent
                width: parent.width * 0.8
                height: width
                _showPress: false
                enabled: voice.recording && !page.sending
                onClicked: page.togglePause()
                Rectangle {
                    anchors.fill: parent
                    radius: width / 2
                    color: page.live || parent.pressed ? Theme.highlightColor : Theme.rgba(Theme.highlightColor, Theme.opacityLow)
                }
            }
        }

        Label {
            anchors.horizontalCenter: parent.horizontalCenter
            // a static hint in the ambience colour, as on the camera page;
            // an error in the error colour (0.8 audit)
            color: voice.error.length ? Theme.errorColor : Theme.secondaryHighlightColor
            font.pixelSize: Theme.fontSizeSmall
            text: voice.error.length ? voice.error
                  //: the voice message recorder's state, its recording paused
                  //% "Paused"
                  : voice.paused ? qsTrId("rustrx-la-voice-paused")
                  //: the voice message recorder's state, while it records
                  //% "Recording"
                  : qsTrId("rustrx-la-voice-recording")
        }

        // as Sailfish's media player lays out its controls: three icon
        // buttons a third of the width each, the toggle in the middle;
        // the opposite answers at the two ends (0.8 audit)
        Row {
            width: parent.width
            enabled: !page.sending
            IconButton {
                width: parent.width / 3
                icon.source: "image://theme/icon-m-delete"
                onClicked: {
                    voice.discard()
                    pageStack.pop()
                }
            }
            IconButton {
                width: parent.width / 3
                enabled: voice.recording
                icon.source: voice.paused ? "image://theme/icon-m-play" : "image://theme/icon-m-pause"
                onClicked: page.togglePause()
            }
            IconButton {
                width: parent.width / 3
                enabled: voice.recording
                icon.source: "image://theme/icon-m-send"
                onClicked: page.send()
            }
        }
    }
}
