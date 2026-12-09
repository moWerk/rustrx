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
import Sailfish.WebView 1.0
import Sailfish.WebEngine 1.0
import Sailfish.WebView.Controls 1.0
import "../call-gate.js" as CallGate

// A call: Element Call (a web app) in a WebView, its Matrix requests
// answered by the SDK's widget driver in the core (call-bridge.js carries
// the messages). Started through app.startElementCall, ends when the page
// closes or Element Call hangs up. The room's chat is attached to the
// page: a swipe to the left shows it while the call goes on, a swipe back
// returns to the call (Element X's minimise; Element Call's own minimise
// button, which asks the host for it, does the same where it can be
// reached: Silica's back indicator covers that corner).
WebViewPage {
    id: page

    property string roomId
    property string url
    // the call is joined only once this page is in front: as the call
    // notice's accept destination it is built when the notice opens, and
    // loading then joined the call (and rang the other side) before Call
    // was tapped
    property bool viewReady
    // Element Call's origin, as the frame script's ORIGIN (call-bridge.js)
    readonly property string callOrigin: "https://call.element.io"
    property bool started
    function startCall() {
        if (started || !viewReady || status !== PageStatus.Active) return
        started = true
        // joined from the room while its ring was up: the ring is answered
        if (serviceBridge.call("isRinging", [roomId])) serviceBridge.call("stopRinging", [roomId, false])
        web.url = page.url
    }
    onStatusChanged: {
        if (status !== PageStatus.Active) return
        // the call ended while the chat was above it
        if (ended) { popEnded.start(); return }
        startCall()
        if (!chatAttached) attachChat.start()
    }
    property bool chatAttached
    // once the transition is over (inside it the stack reports a binding loop)
    Timer {
        id: attachChat
        interval: 0
        onTriggered: {
            if (page.chatAttached || page.status !== PageStatus.Active) return
            page.chatAttached = true
            pageStack.pushAttached(Qt.resolvedUrl("RoomPage.qml"), { roomId: page.roomId, roomName: rustrx.roomInfo(page.roomId).name || "" })
        }
    }

    // someone else is in the call (call-gate.js memberJoinedIn, from the
    // driver's messages): until then the web view is hidden under the
    // page's own background and a busy indicator (the author, 12-05: the
    // add-on draws white, then garbage or nothing while it rings). Element
    // Call has no "connected" message of its own; with nobody joining the
    // cover stays until the user leaves (back, which hangs up) or Element
    // Call shows its error screen (fatalError)
    property bool peerJoined
    // Element Call stopped on its own error screen before anyone joined
    // (CallGate.fatalError): the cover lifts so that screen shows
    property bool fatalError
    // a call room (MSC3417): its call is always there, and the first one
    // in waits in it alone; the cover goes once our own membership is
    // sent (CallGate.ownJoinedIn), so Element Call's own view shows while
    // waiting (the author, 12-09). Other calls wait for someone else
    readonly property bool callRoom: !!(rustrx.roomInfo(roomId) || {}).call_room
    property bool ownJoined
    readonly property bool coverLifted: peerJoined || fatalError || (callRoom && ownJoined)
    // ended (Element Call hung up, the driver stopped) while the chat was
    // above: the page goes when it is shown again
    property bool ended
    // Element Call's own errors: the first logged, the rest counted
    property int pageErrors
    // after the transition (a pop inside it is refused)
    Timer { id: popEnded; interval: 0; onTriggered: if (page.status === PageStatus.Active) pageStack.pop() }
    function close() {
        if (status === PageStatus.Active) pageStack.pop()
        else ended = true
    }
    // the attached chat, from Element Call's minimise button (call-bridge.js)
    function showChat() {
        if (status !== PageStatus.Active || !chatAttached) return
        console.log("call page: chat shown from the minimise button")
        pageStack.navigateForward()
    }

    allowedOrientations: Orientation.Portrait

    Component.onCompleted: {
        // other players pause from here to the page's end (harbour-rustrx.qml holdMusic)
        app.elementCallPages++
        app.elementCallPage = page
        // per-participant encryption needs RTCRtpScriptTransform; Gecko 115 has it behind a pref
        WebEngineSettings.setPreference("media.peerconnection.scripttransform.enabled", true)
        // a call plays the others' audio without a tap first
        WebEngineSettings.setPreference("media.autoplay.default", 0)
        WebEngineSettings.setPreference("media.autoplay.blocking_policy", 0)
        // the call page's document is a frame of the engine's own window, and
        // the engine took it for an in-process frame out of view: one
        // animation frame a second, and on the Gecko 153 add-on frames shown
        // undrawn (garbage on the C2, nothing on the jp26) while it rang.
        // Rustrx's own engine profile only; nothing else of Rustrx shows web
        // pages in frames (12-05, measured: 1 to 60 frames a second)
        WebEngineSettings.setPreference("layout.throttle_in_process_iframes", false)
    }
    Component.onDestruction: {
        if (pageErrors > 1) console.log("call page:", pageErrors, "errors from Element Call")
        app.elementCallPages--
        if (app.elementCallPage === page) app.elementCallPage = null
        rustrx.command({ cmd: "call_end" })
    }

    // Element Call's requests for the client itself rather than the Matrix
    // side (Element X answers them in its UI): answered here, the SDK's
    // driver does not know them and answered with an error
    readonly property var clientActions: ["io.element.join", "io.element.device_mute", "set_always_on_screen",
        "io.element.tile_layout", "io.element.spotlight", "io.element.close", "im.vector.hangup"]
    function answerLocally(json) {
        var m
        try { m = JSON.parse(json) } catch (e) { return false }
        if (m.api !== "fromWidget" || m.response !== undefined || clientActions.indexOf(m.action) < 0)
            return false
        m.response = {}
        web.sendAsyncMessage("rustrx:toWidget", { data: JSON.stringify(m) })
        return true
    }

    // the widget API's flow for the debug log, in dev mode only (dozens of
    // lines a call): who sent which action, a request or an answer; never
    // the contents (keys and tokens travel there)
    function trace(from, json) {
        if (!rustrx.devMode) return
        try {
            var m = JSON.parse(json)
            console.log("call widget", from + ":", m.api, m.action, m.response !== undefined ? "answer" : "request",
                        m.response && m.response.error ? "error" : "")
        } catch (e) {
            console.log("call widget", from + ": unreadable message")
        }
    }

    BusyIndicator {
        id: joining
        anchors.centerIn: parent
        size: BusyIndicatorSize.Large
        running: !page.coverLifted
        visible: running
    }
    // above the spinner while the cover is up (the author, 12-05: a
    // reassuring line); Silica's InfoLabel, as other waiting pages use
    InfoLabel {
        anchors { bottom: joining.top; bottomMargin: Theme.paddingLarge }
        visible: joining.visible
        //% "Call is being established"
        text: qsTrId("rustrx-la-call-establishing")
    }

    Timer {
        id: devicesShown
        interval: 0
        onTriggered: { if (page.status === PageStatus.Active) { web.active = false; devicesBack.start() } }
    }
    Timer {
        id: devicesBack
        interval: 300
        // back to the view's own binding (WebView.qml: the page in front, the app active)
        onTriggered: web.active = Qt.binding(function () {
            return Qt.application.state === Qt.ApplicationActive
                    && (page.status === PageStatus.Active || page.status === PageStatus.Deactivating)
        })
    }

    WebView {
        id: web
        anchors.fill: parent
        // still rendering underneath, only not shown
        opacity: page.coverLifted ? 1 : 0
        onLoadingChanged: if (rustrx.devMode) console.log("call page loading", loading, "progress", loadProgress, url.toString().split("?")[0])
        onViewInitialized: {
            // camera and microphone for Element Call without the engine's
            // prompt, as Element X gives them to its call view: the call was
            // started here, and Rustrx has both from its sandbox. The prompt
            // came once per request (microphone twice, then the camera, each
            // over the call page, which stopped the view while it was up) and
            // was not kept unless "Remember" was set; Element Call's own
            // buttons stay off until a first grant (C2, 12-05). The engine
            // takes it only from here (before, the add was lost).
            PermissionManager.add(page.callOrigin, "camera", PermissionManager.Allow, PermissionManager.Never)
            PermissionManager.add(page.callOrigin, "microphone", PermissionManager.Allow, PermissionManager.Never)
            web.loadFrameScript(Qt.resolvedUrl("../call-bridge.js"))
            web.addMessageListener("rustrx:fromWidget")
            web.addMessageListener("rustrx:close")
            web.addMessageListener("rustrx:console")
            web.addMessageListener("rustrx:minimise")
            web.addMessageListener("rustrx:probed")
            // only now: the frame script puts its polyfill into the page
            // before Element Call's scripts run
            page.viewReady = true
            page.startCall()
        }
        onRecvAsyncMessage: {
            if (message === "rustrx:fromWidget") {
                page.trace("page", data.data)
                if (!page.answerLocally(data.data))
                    rustrx.command({ cmd: "call_message", data: data.data })
            }
            // the call page's own console: its text is the web page's,
            // names among it, and stays out of the log; an error is noted
            else if (message === "rustrx:console") {
                if (!page.fatalError && CallGate.fatalError(data.level, data.text)) {
                    page.fatalError = true
                    console.log("call page: Element Call stopped with an error, its screen shows")
                }
                if (data.level === "error" && page.pageErrors++ === 0) console.log("call page: an error from Element Call")
                else if (data.level === "bridge") console.log("call page: the bridge's polyfill failed")
            }
            else if (message === "rustrx:close")
                page.close()
            else if (message === "rustrx:minimise")
                page.showChat()
            // the devices are named now (call-bridge.js): out of view and back,
            // after which the engine tells Element Call and it turns them on
            else if (message === "rustrx:probed")
                devicesShown.start()
        }
    }

    Connections {
        target: rustrx
        onCallMessage: {
            page.trace("driver", data)
            if (!page.peerJoined && CallGate.memberJoinedIn(data, rustrx.userId, Date.now())) {
                page.peerJoined = true
                console.log("call page: someone else joined, the call shows")
            }
            if (page.callRoom && !page.ownJoined && CallGate.ownJoinedIn(data)) {
                page.ownJoined = true
                console.log("call page: joined the call room's call, the call shows")
            }
            web.sendAsyncMessage("rustrx:toWidget", { data: data })
        }
        onCallEnded: if (roomId === page.roomId) page.close()
    }
}
