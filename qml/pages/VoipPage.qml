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
import Rustrx 1.0
import Sailfish.Silica 1.0
import Nemo.KeepAlive 1.2
import Nemo.Policy 1.0
import "../components"

// A classic one-to-one call (rustrx.voip): who, how far it got, and the
// buttons for it. It follows the call's state and goes when the call ends.
// Or an Element Call ring (`ring`): only its ringing, Answer and Decline,
// as the classic call's; Answer opens the room and its call. Or a native
// call (rustrx.rtc, NativeCall.h), which has the classic call's face; Answer
// on a ring starts one where Element Call runs natively (app.nativeIn).
Page {
    id: page
    objectName: "voipPage"

    // the classic call, or a native one (NativeCall.h, the same face),
    // given by app.showVoip
    property var call: rustrx.voip
    // where the call is heard (CallRoute.h): what is connected besides the
    // phone, the one the call is on, and a USB device's microphone question
    readonly property var route: rustrx.callRoute
    readonly property bool accessories: route.routes.length > 0
    readonly property var onDevice: deviceOf(route.current, route.routes)
    // the route button's list is open
    property bool picking: false
    // the dial pad is open (a classic call whose far end takes keys)
    property bool dialing: false
    onAccessoriesChanged: if (!accessories) picking = false
    // an Element Call ring: { account, roomId, eventId, name }; null for the classic call
    property var ring: null
    // in the call window over the lock screen (CallWindow.qml): it closes
    // the window instead of leaving the page
    property bool inCallWindow
    signal closeRequested()
    readonly property string callState: ring ? "incoming" : call.state
    readonly property string peerName: ring ? ring.name : call.peerName
    function leave() {
        if (inCallWindow) closeRequested()
        else if (pageStack.currentPage === page) pageStack.pop()
    }
    allowedOrientations: Orientation.Portrait
    // back leads to the chat and the call goes on: the page only shows the
    // call, which lives in rustrx.voip, and app.showVoip() brings it back
    // (0.8 audit: the chat could not be reached during a call). Not while
    // it rings, where the swipe answers, nor dark at the ear.
    backNavigation: page.callState !== "incoming" && !rustrx.callDark
    // when the screen last came back from dark at the ear (ms; the hang up's
    // guard)
    property real litAt: 0
    Connections {
        target: rustrx
        onCallDarkChanged: if (!rustrx.callDark) page.litAt = Date.now()
    }

    // the call's length, while it runs
    property int seconds
    Timer {
        running: page.call.state === "connected"
        interval: 1000
        repeat: true
        triggeredOnStart: true
        onTriggered: page.seconds = Math.max(0, Math.round((Date.now() - page.call.connectedAt) / 1000))
    }
    function clock(s) {
        var m = Math.floor(s / 60), r = s % 60
        return m + ":" + (r < 10 ? "0" : "") + r
    }

    Connections {
        target: page.call
        // a new call that rings within the moment keeps the page
        onChanged: if (page.ring) return; else if (page.call.state === "idle") closer.restart(); else closer.stop()
    }
    // the reason shows a moment, then the page goes (only if no new call
    // started meanwhile; one under another page goes when it comes back)
    Timer {
        id: closer
        interval: Tunables.voipEndShownMs
        onTriggered: if (page.callState === "idle" && (page.inCallWindow || page.status === PageStatus.Active) && !page.failed) page.leave()
    }
    // a call placed here that did not get through stays with "Call again"
    // and "Close" (0.8 audit: the page went and the call had to be found
    // again); a ring nobody took goes as any ended call (it left a missed
    // call), and over the lock screen nothing may place a call
    // (a plain value: set once at the start, then by the state's changes;
    // a binding would turn false at "connecting")
    property bool placedHere: false
    Component.onCompleted: placedHere = callState === "outgoing"
    onCallStateChanged: {
        if (callState === "outgoing") placedHere = true
        else if (callState === "incoming") placedHere = false
        // the volume keys while it rings (silenceRing)
        if (callState === "incoming") forceActiveFocus()
    }
    readonly property bool failed: callState === "idle" && placedHere && !inCallWindow
        && ["invite_timeout", "ice_failed", "send_failed", "user_media_failed"].indexOf(call.endReason) >= 0
    // "Call again" keeps the last state of the call's video switch
    property bool lastCamera: false
    // a classic video call: the far end's picture and our camera's
    readonly property bool videoCall: !ring && call.video
    readonly property bool farVideo: videoCall && running && call.remoteVideo.active && !call.remoteVideoMuted
    // the page the user sees holds the pictures: VideoFrames has one surface
    // each, and over the lock screen a second call page (CallWindow) lives
    // beside the main window's
    readonly property bool holdsVideo: inCallWindow || (status === PageStatus.Active && !app.callWindow)
    // answering a video call with our camera on, unless turned off here first
    property bool answerCamera: true
    // the screen stays on through a video call, as while a video plays
    DisplayBlanking { preventBlanking: page.call.videoActive && page.running && Qt.application.active }
    // whom to call again: the direct chat's other person
    property string lastRoomId
    property string lastPeerName
    Connections {
        target: page.call
        onChanged: {
            if (page.call.roomId.length) { page.lastRoomId = page.call.roomId; page.lastPeerName = page.call.peerName }
            if (page.running) page.lastCamera = page.call.camera
        }
    }
    onStatusChanged: {
        if (status === PageStatus.Active && callState === "idle" && !closer.running) closer.restart()
        // the volume keys while it rings (silenceRing)
        if (status === PageStatus.Active && callState === "incoming") forceActiveFocus()
    }
    // the Element Call ring is over (declined, expired, answered elsewhere):
    // the page goes; Answer has opened the room already
    Connections {
        target: page.ring ? service : null
        onRingingChanged: if (page.ring && !serviceBridge.call("isRinging", [page.ring.roomId])) page.leave()
    }

    // the far end's picture over the whole page, behind the rest
    VideoOutput {
        anchors.fill: parent
        visible: page.farVideo
        source: page.holdsVideo ? page.call.remoteVideo : null
        fillMode: VideoOutput.PreserveAspectCrop
    }

    // ringing: a volume key silences the ring, as in the phone app (its
    // IncomingCallView): the keys are ours while it rings (the policy's
    // ScaleButton), else lipstick's volume
    Permissions {
        autoRelease: true
        applicationClass: "call"
        enabled: page.callState === "incoming"
        Resource {
            id: volumeKeys
            type: Resource.ScaleButton
            optional: true
        }
    }
    function silenceRing() {
        if (page.callState !== "incoming" || !volumeKeys.acquired) return
        serviceBridge.call("silenceRing", [page.ring ? page.ring.roomId : page.call.roomId])
    }
    focus: true
    Keys.onVolumeDownPressed: silenceRing()
    Keys.onVolumeUpPressed: silenceRing()

    // ringing: the lower half answers or declines by a swipe, as in the phone app
    IncomingCallSwipe {
        id: swipe
        visible: page.callState === "incoming"
        // each ring starts with the handset in the middle (and the camera on)
        onVisibleChanged: if (visible) { reset(); page.answerCamera = true }
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: parent.height * 0.55
        onAnswered: {
            if (!page.ring) { page.call.answer(page.videoCall && page.answerCamera); return }
            var r = page.ring
            // answered natively in a direct chat, without the WebView
            // (app.nativeIn)
            var nativeAnswer = app.nativeIn(r.roomId) && r.account === rustrx.accountKey
            // over the lock screen a native call stays in this window, this
            // page showing it (review 6: the window went and the call page
            // opened behind the lock)
            if (nativeAnswer && page.inCallWindow) {
                // the ring off the page first: its end would close the
                // window (onRingingChanged)
                page.ring = null
                page.call = rustrx.rtc
                serviceBridge.call("stopRinging", [r.roomId, false])
                rustrx.startNativeCall(r.roomId, r.name, true)
                return
            }
            // the room's call page takes its place (over the lock screen
            // the window goes: Element Call's page runs in the app, unlocked)
            if (page.inCallWindow) page.closeRequested()
            else pageStack.pop(undefined, PageStackAction.Immediate)
            if (nativeAnswer) {
                serviceBridge.call("stopRinging", [r.roomId, false])
                app.startNativeCall(r.roomId, r.name, true)
                return
            }
            rustrx.answerRing(r.account, r.roomId)
        }
        onDeclined: page.ring ? rustrx.declineRing(page.ring.account, page.ring.roomId, page.ring.eventId) : page.call.reject()
    }

    readonly property bool running: callState === "outgoing" || callState === "connecting" || callState === "connected"

    // a video call rings: whether the answer takes our camera along, as
    // the call page's camera button (lit while on)
    IconButton {
        visible: page.callState === "incoming" && page.videoCall
        anchors { horizontalCenter: parent.horizontalCenter; bottom: swipe.top }
        width: Theme.itemSizeLarge
        height: width
        icon.source: "image://theme/icon-m-video"
        highlighted: page.answerCamera
        onClicked: page.answerCamera = !page.answerCamera
    }

    // who and how far, in the room above the swipe or the buttons; at the
    // top while the far end's picture fills the page
    Column {
        anchors.centerIn: parent
        anchors.verticalCenterOffset: page.callState === "incoming" ? -parent.height * 0.28
                                      : page.farVideo ? -(parent.height - height) / 2 + Theme.paddingLarge * 2
                                      : page.running ? -(controls.height + controls.anchors.bottomMargin) / 2 : 0
        width: parent.width - 2 * Theme.horizontalPageMargin
        spacing: Theme.paddingLarge

        // the handset, the one mark for a call in Rustrx (the room's call
        // line, the room list; the swipe's large one)
        Icon {
            anchors.horizontalCenter: parent.horizontalCenter
            visible: page.callState !== "incoming" && !page.farVideo
            source: "image://theme/icon-l-dialer"
        }
        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            font.pixelSize: Theme.fontSizeExtraLarge
            color: Theme.highlightColor
            text: page.peerName
        }
        // which protocol the call speaks (review 16), from the call this
        // page shows; an Element Call ring says nothing yet
        Label {
            visible: !page.ring
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: Theme.fontSizeExtraSmall
            color: Theme.secondaryColor
            text: page.call.native
                  //: the call page's line under the name: the protocol of a native call
                  //% "MatrixRTC"
                  ? qsTrId("rustrx-la-voip-protocol-rtc")
                  //: the call page's line under the name: the protocol of a classic call
                  //% "Matrix VoIP"
                  : qsTrId("rustrx-la-voip-protocol-voip")
        }
        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            color: Theme.secondaryHighlightColor
            text: {
                switch (page.callState) {
                //% "Calling…"
                case "outgoing": return qsTrId("rustrx-la-voip-calling")
                case "incoming": return page.videoCall
                                        //: the ringing call page's line under the caller's name: a classic call with video
                                        //% "Video call"
                                        ? qsTrId("rustrx-la-voip-video-incoming")
                                        //% "Is calling you"
                                        : qsTrId("rustrx-la-voip-incoming")
                //% "Connecting…"
                case "connecting": return qsTrId("rustrx-la-voip-connecting")
                // a native call's dropout (NativeCall.h): back to the time once
                // the media connection is up again
                //: the call page while a native call's media connection comes back
                //% "Reconnecting…"
                case "connected":
                    if (page.call.reconnecting === true) return qsTrId("rustrx-la-voip-reconnecting")
                    // on hold, as the phone app says it; the far end's hold names who
                    //: the call page's line under the name while we hold the call (the phone app's word)
                    //% "On hold"
                    if (page.call.held === true) return qsTrId("rustrx-la-voip-on-hold")
                    //: the call page's line under the name while the other person holds the call; %1 their name
                    //% "On hold by %1"
                    if (page.call.heldByPeer === true) return qsTrId("rustrx-la-voip-held-by").arg(page.peerName)
                    return page.clock(page.seconds)
                }
                switch (page.call.endReason) {
                //% "Declined"
                case "rejected": return qsTrId("rustrx-la-voip-rejected")
                //% "Answered on another device"
                case "answered_elsewhere": return qsTrId("rustrx-la-voip-elsewhere")
                case "invite_timeout": return page.placedHere
                                              //% "No answer"
                                              ? qsTrId("rustrx-la-voip-no-answer")
                                              : qsTrId("rustrx-la-missed-call")
                //% "The connection failed"
                case "ice_failed": return qsTrId("rustrx-la-voip-ice-failed")
                //% "The microphone or speaker could not be used"
                case "user_media_failed": return qsTrId("rustrx-la-voip-media-failed")
                //% "The call could not be set up: no connection to the server"
                case "send_failed": return qsTrId("rustrx-la-voip-send-failed")
                //% "Calls go only through a relay (Settings > Privacy), and your server offers none"
                case "no_relay": return qsTrId("rustrx-la-voip-no-relay")
                }
                //% "Call ended"
                return qsTrId("rustrx-la-voip-ended")
            }
        }
        // only where it is true: in an unencrypted room the call's keys
        // (the DTLS fingerprints in the SDP) pass the server in the clear
        Label {
            visible: page.callState === "connected" && rustrx.roomInfo(page.call.roomId).encrypted === true
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: Theme.fontSizeExtraSmall
            color: Theme.secondaryColor
            //% "End-to-end encrypted"
            text: qsTrId("rustrx-la-voip-encrypted")
        }
    }

    // our camera's picture, small, at the right above the buttons; mirrored
    // from the front camera, as the camera page shows it
    VideoOutput {
        visible: page.videoCall && page.running && page.call.camera && page.call.localVideo.active
        anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin
                  bottom: controls.top; bottomMargin: Theme.paddingLarge * 2 }
        width: parent.width / 4
        height: width * 4 / 3
        source: page.holdsVideo ? page.call.localVideo : null
        fillMode: VideoOutput.PreserveAspectCrop
        transform: Scale { origin.x: page.width / 8; xScale: page.call.frontCamera ? -1 : 1 }
    }

    function deviceOf(id, routes) {
        for (var i = 0; i < routes.length; ++i)
            if (routes[i].id === id) return routes[i]
        return null
    }
    // a device's own name, else what it is
    function deviceName(d) {
        if (d.name) return d.name
        //: Call page, sound list: a Bluetooth device that has no name of its own
        //% "Bluetooth device"
        if (d.kind === "bluetooth") return qsTrId("rustrx-la-voip-route-bluetooth")
        //: Call page, sound list: a car's Bluetooth with no name of its own
        //% "Car"
        if (d.kind === "car") return qsTrId("rustrx-la-voip-route-car")
        //: Call page, sound list: a plugged-in headset (USB-C or wired) with no name of its own
        //% "Headset"
        return qsTrId("rustrx-la-voip-route-headset")
    }
    function deviceIcon(d) {
        return d.kind === "bluetooth" ? "image://theme/icon-m-bluetooth-device"
             : d.kind === "car" ? "image://theme/icon-m-car" : "image://theme/icon-m-headphone"
    }
    // "speaker", "phone" or a device's id: what the route button shows
    readonly property string heardOn: call.speaker ? "speaker" : (onDevice ? onDevice.id : "phone")

    // the buttons low, where the thumb is and where the swipe was while it
    // rang; large, and hang up the largest, apart from the two toggles
    // (0.8 audit: they sat mid-screen, hang up no bigger than mute); a
    // video call adds the camera and the switch between front and back
    Column {
        id: controls
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: Theme.itemSizeLarge }
        spacing: Theme.paddingLarge * 2
        visible: page.running

        // A USB device's first call: which microphone, once (a USB-C
        // dongle reports one whether or not its plug has one); the phone's
        // until answered, and the call goes on meanwhile
        Rectangle {
            visible: page.route.micAsk !== "" && !!page.onDevice && !page.picking
            anchors.horizontalCenter: parent.horizontalCenter
            width: page.width - 2 * Theme.horizontalPageMargin
            height: micAsk.height + 2 * Theme.paddingLarge
            radius: Theme.paddingMedium
            color: Theme.rgba(Theme.highlightBackgroundColor, Theme.highlightBackgroundOpacity)
            Column {
                id: micAsk
                x: Theme.paddingLarge
                y: Theme.paddingLarge
                width: parent.width - 2 * Theme.paddingLarge
                spacing: Theme.paddingMedium
                Label {
                    width: parent.width
                    wrapMode: Text.Wrap
                    //: Call page, the first call with a USB headset; %1 is the device's name
                    //% "First call with %1"
                    text: page.onDevice ? qsTrId("rustrx-he-voip-mic-first").arg(page.deviceName(page.onDevice)) : ""
                }
                Label {
                    width: parent.width
                    wrapMode: Text.Wrap
                    font.pixelSize: Theme.fontSizeSmall
                    color: Theme.secondaryColor
                    //: Call page, under "First call with %1": the question, and what happens until it is answered
                    //% "Which microphone should calls use with it? Until you choose, the phone's microphone is on."
                    text: qsTrId("rustrx-la-voip-mic-first")
                }
                CallMicChoice { width: parent.width; device: page.onDevice; route: page.route }
            }
        }

        // the route button's list: the devices, the phone, the loudspeaker,
        // and the microphone with a USB device
        Rectangle {
            visible: page.picking && page.accessories
            anchors.horizontalCenter: parent.horizontalCenter
            width: page.width - 2 * Theme.horizontalPageMargin
            height: picker.height + 2 * Theme.paddingMedium
            radius: Theme.paddingMedium
            color: Theme.rgba(Theme.highlightDimmerColor, 0.9)
            Column {
                id: picker
                y: Theme.paddingMedium
                width: parent.width
                SectionHeader {
                    //: Call page, the heading of the list of where the call is heard
                    //% "Sound"
                    text: qsTrId("rustrx-he-voip-route-sound")
                }
                Repeater {
                    model: page.route.routes
                    CallRouteRow {
                        icon: page.deviceIcon(modelData)
                        text: page.deviceName(modelData)
                        on: page.heardOn === modelData.id
                        onClicked: { page.route.choose(modelData.id); page.call.speaker = false; page.picking = false }
                    }
                }
                CallRouteRow {
                    icon: "image://theme/icon-m-phone"
                    //: Call page, sound list: the phone itself (its earpiece)
                    //% "Phone"
                    text: qsTrId("rustrx-la-voip-route-phone")
                    on: page.heardOn === "phone"
                    onClicked: { page.route.choose(""); page.call.speaker = false; page.picking = false }
                }
                CallRouteRow {
                    icon: "image://theme/icon-m-speaker-on"
                    //: Call page, sound list: the phone's loudspeaker
                    //% "Loudspeaker"
                    text: qsTrId("rustrx-la-voip-route-speaker")
                    on: page.heardOn === "speaker"
                    onClicked: { page.call.speaker = true; page.picking = false }
                }
                SectionHeader {
                    visible: !!page.onDevice && page.onDevice.mic
                    //: Call page, sound list: the heading of the microphone choice; %1 is the device's name
                    //% "Microphone with %1"
                    text: page.onDevice ? qsTrId("rustrx-he-voip-route-mic").arg(page.deviceName(page.onDevice)) : ""
                }
                CallMicChoice {
                    visible: !!page.onDevice && page.onDevice.mic
                    device: page.onDevice
                    route: page.route
                    x: Theme.horizontalPageMargin
                    width: parent.width - 2 * Theme.horizontalPageMargin
                }
                // room above and below the note
                Item {
                    visible: !!page.onDevice && page.onDevice.mic
                    width: 1
                    height: Theme.paddingMedium
                }
                Label {
                    visible: !!page.onDevice && page.onDevice.mic
                    x: Theme.horizontalPageMargin
                    width: parent.width - 2 * Theme.horizontalPageMargin
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: Theme.secondaryColor
                    //: Call page, sound list: under the microphone choice
                    //% "Remembered for this device."
                    text: qsTrId("rustrx-la-voip-route-remembered")
                }
                Item {
                    visible: !!page.onDevice && page.onDevice.mic
                    width: 1
                    height: Theme.paddingSmall
                }
            }
        }

        // the dial pad, Silica's own (the phone app's in-call keypad): each
        // key goes to the far end as a telephone-event (Voip::dial)
        Keypad {
            visible: page.dialing && page.call.canDial === true && page.callState === "connected"
            width: page.width
            vanityDialNumbersVisible: false
            onClicked: page.call.dial(number)
        }

        Row {
            id: toggles
            anchors.horizontalCenter: parent.horizontalCenter
            // up to six buttons (mute, route, loudspeaker, video, hold, dial pad;
            // the camera switch in place of hold): as wide apart as the width allows (the
            // video ones not in a native call, voice only so far)
            readonly property int count: 1 + (routeButton.visible ? 1 : 0) + (speakerButton.visible ? 1 : 0)
                                         + (videoButton.visible ? 1 : 0) + (switchButton.visible ? 1 : 0)
                                         + (holdButton.visible ? 1 : 0) + (dialButton.visible ? 1 : 0)
            spacing: Math.min(Theme.paddingLarge * 3,
                              (page.width - 2 * Theme.horizontalPageMargin - count * Theme.itemSizeLarge) / Math.max(1, count - 1))
            // both toggles light while on, so "muted?" reads from across
            // the table (0.8 audit: only the loudspeaker did)
            IconButton {
                width: Theme.itemSizeLarge
                height: width
                icon.source: page.call.muted ? "image://theme/icon-m-mic-mute" : "image://theme/icon-m-mic"
                highlighted: page.call.muted
                onClicked: page.call.muted = !page.call.muted
            }
            // with something connected besides the phone, where the call
            // is heard: its list (picker above), the icon the route now
            IconButton {
                id: routeButton
                visible: page.accessories
                width: Theme.itemSizeLarge
                height: width
                // on the phone the speaker toggle beside it shows the
                // loudspeaker (2026-12-06: two loudspeaker icons side by side)
                icon.source: !page.onDevice ? "image://theme/icon-m-phone"
                           : page.call.speaker ? "image://theme/icon-m-speaker-on" : page.deviceIcon(page.onDevice)
                highlighted: page.picking
                onClicked: page.picking = !page.picking
            }
            // the earpiece unless this is on; with a device connected, only
            // while the call is on the phone
            IconButton {
                id: speakerButton
                visible: !page.accessories || !page.onDevice
                width: Theme.itemSizeLarge
                height: width
                icon.source: page.call.speaker ? "image://theme/icon-m-speaker-on" : "image://theme/icon-m-speaker"
                highlighted: page.call.speaker
                onClicked: page.call.speaker = !page.call.speaker
            }
            // voice or video, the call's switch as the camera page's photo
            // or video switch: it shows the mode the call is in (the call's
            // mark, or the camera page's video mode). Every direct call
            // starts as one call; video joins once it is answered (a
            // renegotiation), and the switch waits while ours is out.
            // (not in a native call: voice only so far, NativeCall.h)
            IconButton {
                id: videoButton
                visible: !page.ring && !page.call.native
                enabled: !page.call.negotiating && page.call.held !== true && (page.call.video || page.callState === "connected")
                width: Theme.itemSizeLarge
                height: width
                icon.source: page.call.camera ? "image://theme/icon-camera-video" : "image://theme/icon-m-call"
                onClicked: page.call.camera = !page.call.camera
            }
            // hold, the phone app's "Hold call": lit while held; a classic
            // call holds by a renegotiation (the far end sees it), a native
            // one mutes both ways here. Not in a video call (the camera's
            // part of a hold is not built), and waits while a
            // renegotiation of ours is out
            IconButton {
                id: holdButton
                // shown on while held, also once video came meanwhile, so a
                // hold can always be taken back
                visible: !page.ring && page.callState === "connected" && (!page.videoCall || page.call.held === true)
                enabled: !page.call.negotiating
                width: Theme.itemSizeLarge
                height: width
                icon.source: "image://theme/icon-m-pause"
                highlighted: page.call.held === true
                onClicked: page.call.held = !page.call.held
            }
            // the dial pad's switch, the phone app's: where the far end takes
            // keys (telephone-event in both descriptions), lit while open
            IconButton {
                id: dialButton
                visible: page.call.canDial === true && page.callState === "connected"
                width: Theme.itemSizeLarge
                height: width
                icon.source: "image://theme/icon-m-dialpad"
                highlighted: page.dialing
                onClicked: page.dialing = !page.dialing
            }
            // front or back, the camera page's button
            IconButton {
                id: switchButton
                visible: page.videoCall && page.call.camera && page.call.canSwitchCamera
                width: Theme.itemSizeLarge
                height: width
                icon.source: "image://theme/icon-camera-switch"
                onClicked: page.call.switchCamera()
            }
        }

        // the handset put down, on red as in the phone app (the incoming
        // swipe's red, kept in one place)
        BackgroundItem {
            id: hangup
            anchors.horizontalCenter: parent.horizontalCenter
            width: Theme.itemSizeExtraLarge
            height: width
            _showPress: false
            // not in the moment the screen comes back from the ear: a cheek
            // or a finger lowering the phone is not a hang up (2026-12-05,
            // a call ended 0.7 s after the screen lit up again)
            onClicked: if (Date.now() - page.litAt >= Tunables.hangupAfterEarMs) page.call.hangup()
            Rectangle {
                anchors.fill: parent
                radius: width / 2
                color: swipe.declineColor
                opacity: hangup.pressed ? Theme.opacityHigh : 1
            }
            Icon {
                anchors.centerIn: parent
                rotation: 135
                source: "image://theme/icon-l-dialer?white"
            }
        }
    }

    Column {
        visible: page.failed
        anchors { bottom: parent.bottom; bottomMargin: Theme.itemSizeLarge }
        width: parent.width
        spacing: Theme.itemSizeSmall
        PageButton {
            //% "Call again"
            text: qsTrId("rustrx-bt-voip-again")
            // the same kind of call again: a native one stays native
            // (2026-12-06: it went out as a classic call, which the native
            // side never saw)
            onClicked: {
                if (page.call.native) {
                    app.startNativeCall(page.lastRoomId, page.lastPeerName, false)
                    return
                }
                var info = rustrx.roomInfo(page.lastRoomId)
                if (info.dm_user) rustrx.placeCall(page.lastRoomId, info.dm_user, page.lastPeerName || info.dm_user, page.lastCamera)
            }
        }
        PageButton {
            //% "Close"
            text: qsTrId("rustrx-bt-voip-close")
            onClicked: page.leave()
        }
    }

    // at the ear: black over everything, and no touch gets through (a
    // cheek would mute or hang up); uncovered, the call is back at once
    Rectangle {
        anchors.fill: parent
        z: 1000
        color: "black"
        visible: rustrx.callDark
        MouseArea {
            anchors.fill: parent
            preventStealing: true
        }
    }
}
