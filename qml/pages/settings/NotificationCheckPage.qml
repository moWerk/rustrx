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
import Nemo.Configuration 1.0
import "../../components"

// The notification check (0.9.3 H3), Settings > Account > Notifications:
// each link of the way a message becomes a notification for the shown
// account, in order, with what is wrong and its fix where Rustrx has one.
// This phone (Notifications on this phone, Do not disturb), the server
// (the master rule, the defaults), and when Rustrx is closed: the push
// distributor, its registration, the pusher on the server (push_check
// asked again) and a push to oneself through the gateway (testPush).
Page {
    id: page

    readonly property var rules: rustrx.accountNotifications
    readonly property bool silent: {
        try { return JSON.parse(service.silentAccounts || "[]").indexOf(rustrx.userId) >= 0 } catch (e) { return false }
    }
    readonly property string closedMode: rustrx.push.available && rustrx.push.enabled ? "push" : rustrx.background ? "background" : "off"
    // the test push: "" not sent, "sending", or its result (testPushDone)
    property string testResult

    // the phone's Do not disturb (the top menu's), as lipstick keeps it
    ConfigurationValue {
        id: dnd
        key: "/lipstick/do_not_disturb"
        defaultValue: false
    }

    Component.onCompleted: if (closedMode === "push") rustrx.push.recheckPusher()
    Connections {
        target: rustrx.push
        onTestPushDone: page.testResult = result
    }

    function modeName(m) {
        return m === "all" ? qsTrId("rustrx-me-notify-all") : m === "mentions" ? qsTrId("rustrx-me-notify-mentions") : qsTrId("rustrx-me-notify-mute")
    }

    // each check: title, state ("ok", "problem", "note", "checking"), what
    // it found, and its fix: a button's text and action, or none
    readonly property var checks: {
        var out = []
        out.push({
            //: notification check: the per-account switch on this phone
            title: qsTrId("rustrx-la-notify-this-phone"),
            state: page.silent ? "problem" : "ok",
            //% "Switched off: this phone shows nothing of this account."
            text: page.silent ? qsTrId("rustrx-la-check-phone-off")
            //% "This phone shows this account's messages and calls."
                              : qsTrId("rustrx-la-check-phone-on"),
            fix: page.silent ? "phone" : ""
        })
        if (dnd.value === true)
            out.push({
                //: notification check: the phone's Do not disturb (top menu)
                //% "Do not disturb"
                title: qsTrId("rustrx-la-check-dnd"),
                state: "note",
                //% "On: notifications come without sound or vibration. Switch it off in the top menu."
                text: qsTrId("rustrx-la-check-dnd-on"),
                fix: ""
            })
        var off = page.rules.enabled === false
        out.push({
            title: qsTrId("rustrx-la-account-notifications"),
            state: page.rules.enabled === undefined ? "checking" : off ? "problem" : "ok",
            text: off ? qsTrId("rustrx-la-account-notifications-off")
            //% "Your server notifies your apps."
                      : qsTrId("rustrx-la-check-server-on"),
            fix: off ? "server" : ""
        })
        if (page.rules.dm !== undefined) {
            var muted = page.rules.dm === "mute" || page.rules.group === "mute"
            out.push({
                //: notification check: the account's defaults for direct chats and groups
                //% "Defaults"
                title: qsTrId("rustrx-la-check-defaults"),
                state: muted ? "problem" : "ok",
                //: %1 direct chats' default, %2 groups' (All messages, Mentions only, Muted)
                //% "Direct chats: %1. Groups: %2. A room's own choice goes first."
                text: qsTrId("rustrx-la-check-defaults-text").arg(page.modeName(page.rules.dm)).arg(page.modeName(page.rules.group)),
                fix: ""
            })
        }
        out.push({
            title: qsTrId("rustrx-la-closed-mode"),
            state: page.closedMode === "off" ? "note" : "ok",
            text: page.closedMode === "push" ? qsTrId("rustrx-la-push")
                : page.closedMode === "background" ? qsTrId("rustrx-la-background")
                : qsTrId("rustrx-la-closed-off-hint"),
            fix: ""
        })
        var p = rustrx.push
        // whether push could be chosen at all: a distributor installed
        out.push({
            //: notification check: the UnifiedPush distributor app (Foghorn)
            //% "Push distributor"
            title: qsTrId("rustrx-la-check-distributor"),
            state: p.available ? "ok" : "note",
            //: %1 the distributor's name
            //% "%1 is installed."
            text: p.available ? qsTrId("rustrx-la-check-distributor-ok").arg(p.distributor) : qsTrId("rustrx-la-push-none-short").trim(),
            fix: ""
        })
        if (page.closedMode !== "push")
            return out
        out.push({
            //: notification check: Rustrx's registration with the distributor
            //% "Registration"
            title: qsTrId("rustrx-la-check-registration"),
            state: p.blocked || p.refused || !p.registered ? "problem" : "ok",
            text: p.blocked ? qsTrId("rustrx-la-push-blocked")
                : p.refused ? qsTrId("rustrx-la-push-refused")
                : !p.registered ? qsTrId("rustrx-la-push-waiting")
                : p.active ? qsTrId("rustrx-la-push-active").arg(p.gatewayHost)
                : qsTrId("rustrx-la-push-setting-up").arg(p.status || "…"),
            fix: ""
        })
        out.push({
            //: notification check: whether the homeserver has the phone's push address
            //% "Push address on your server"
            title: qsTrId("rustrx-la-check-pusher"),
            state: p.pusherFound === 1 ? "ok" : p.pusherFound === 0 ? "problem" : "checking",
            //% "Your server has it and pushes to it."
            text: p.pusherFound === 1 ? qsTrId("rustrx-la-check-pusher-ok")
            //% "Your server does not have it: no message is pushed. Rustrx sets a new one; check again in a minute."
                : p.pusherFound === 0 ? qsTrId("rustrx-la-check-pusher-missing")
            //% "Asking your server…"
                : qsTrId("rustrx-la-check-asking"),
            fix: p.pusherFound === 0 ? "pusher" : ""
        })
        var r = page.testResult
        out.push({
            //: notification check: a push sent to oneself through the push gateway
            //% "Test push"
            title: qsTrId("rustrx-la-check-test"),
            state: r === "" ? "note" : r === "sending" ? "checking" : r === "ok" ? "ok" : "problem",
            //% "A push to this phone through the gateway and the distributor, your server left out. It shows nothing."
            text: r === "" ? qsTrId("rustrx-la-check-test-hint")
            //% "Sent, waiting for it…"
                : r === "sending" ? qsTrId("rustrx-la-check-test-sending")
            //% "It came back: the gateway and the distributor work."
                : r === "ok" ? qsTrId("rustrx-la-check-test-ok")
            //% "The gateway did not take it. It may be down; try again later."
                : r === "gateway" ? qsTrId("rustrx-la-check-test-gateway")
            //% "The gateway says this phone's push address is gone. Rustrx asks the distributor for a new one at its next start."
                : r === "rejected" ? qsTrId("rustrx-la-check-test-rejected")
            //% "Push is not working yet: see the lines above."
                : r === "inactive" ? qsTrId("rustrx-la-check-test-inactive")
            //% "Nothing came back within 30 seconds. Check the distributor's connection to its push server."
                : qsTrId("rustrx-la-check-test-timeout"),
            fix: r === "sending" ? "" : "test"
        })
        return out
    }

    function runFix(fix) {
        if (fix === "phone") serviceBridge.call("setAccountSilent", [rustrx.userId, false])
        else if (fix === "server") rustrx.command({ cmd: "set_account_notifications", enabled: true })
        else if (fix === "pusher") rustrx.push.recheckPusher()
        else if (fix === "test") {
            testResult = "sending"
            rustrx.push.testPush()
        }
    }
    function fixText(fix) {
        //: notification check: a fix that switches something on
        //% "Switch on"
        if (fix === "phone" || fix === "server") return qsTrId("rustrx-bt-check-switch-on")
        //% "Check again"
        if (fix === "pusher") return qsTrId("rustrx-bt-check-again")
        //% "Send a test push"
        if (fix === "test") return qsTrId("rustrx-bt-check-test")
        return ""
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingMedium

            PageHeader {
                //: page title: the notification troubleshooter
                //% "Check notifications"
                title: qsTrId("rustrx-he-check-notifications")
                description: rustrx.userId
            }

            Repeater {
                model: page.checks
                Column {
                    width: column.width
                    Label {
                        x: Theme.horizontalPageMargin
                        width: parent.width - 2 * x
                        wrapMode: Text.Wrap
                        color: Theme.highlightColor
                        text: modelData.title
                    }
                    Label {
                        x: Theme.horizontalPageMargin
                        width: parent.width - 2 * x
                        wrapMode: Text.Wrap
                        font.pixelSize: Theme.fontSizeSmall
                        color: modelData.state === "problem" ? Theme.errorColor : Theme.secondaryHighlightColor
                        text: modelData.text
                    }
                    PageButton {
                        visible: modelData.fix.length > 0
                        text: page.fixText(modelData.fix)
                        onClicked: page.runFix(modelData.fix)
                    }
                }
            }
            Note {
                kind: "footnote"
                //% "A room set to Mentions only or Muted notifies less, whatever is set here: see the room's settings."
                text: qsTrId("rustrx-la-check-footnote")
            }
        }
        VerticalScrollDecorator { }
    }
}
