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
import "../servers.js" as Servers

// A new account (0.9.3 G3), from the login page. The server is asked what
// it offers: one with an account service (matrix.org, tchncs.de) makes the
// account on its own page in the browser and logs in here (login_oauth
// with signup); one that takes sign-ups from apps is asked here, step by
// step as it wants them (register_start, "register_step": a registration
// token, its terms, a captcha on its own page). Either way the login
// follows by itself.
Page {
    id: page
    objectName: "register"

    // the server, as the login page had it ("" none yet)
    property string homeserver
    property var server: ({ probed: false })
    property string probing
    // the step the server asked for last (register_step), {} before
    property var step: ({})
    property string errorText
    property bool busy

    readonly property string serverName: Servers.serverOf(homeserver.length ? homeserver : (picker.value === "other" ? otherField.text : picker.value))
    readonly property bool oauth: server.probed && server.accountService === true

    function probe() {
        server = { probed: false }
        step = {}
        errorText = ""
        if (!serverName.length) return
        probing = serverName
        rustrx.probeServer("", serverName)
    }
    Component.onCompleted: probe()
    Component.onDestruction: if (step.step) rustrx.command({ cmd: "register_cancel" })

    function start() {
        errorText = ""
        busy = true
        rustrx.command({ cmd: "register_start", homeserver: serverName, username: nameField.text, password: passwordField.text })
    }
    function next(token, accept) {
        errorText = ""
        busy = true
        rustrx.command({ cmd: "register_continue", token: token, accept: accept })
    }

    function errorOf(s) {
        //: registration: the user name is taken on this server
        //% "This user name is taken. Choose another one."
        if (s.reason === "taken") return qsTrId("rustrx-la-register-taken")
        //: registration: the user name has characters the server does not take
        //% "The server does not take this user name: use lower case letters, digits and . _ = - / only."
        if (s.reason === "username") return qsTrId("rustrx-la-register-bad-name")
        //: registration: the server finds the password too weak
        //% "The server finds this password too weak. Choose a longer one."
        if (s.reason === "password") return qsTrId("rustrx-la-register-weak")
        return s.message || ""
    }

    Connections {
        target: rustrx
        onServerInfo: {
            if (Servers.serverOf(info.server) !== page.probing) return
            page.server = { probed: true, name: info.server, accountService: info.account_service === true }
        }
        onRegisterStep: {
            page.busy = false
            if (step.step === "error") {
                page.errorText = page.errorOf(step)
                page.step = {}
                return
            }
            page.step = step
            if (step.message) page.errorText = step.message
        }
        onErrorOccurred: {
            if (cmd === "probe_server" && page.status === PageStatus.Active) page.errorText = message
            if (cmd.indexOf("register_") === 0) {
                page.busy = false
                page.errorText = app.friendlyError(cmd, message)
            }
        }
        onLoginError: {
            page.busy = false
            if (message !== "login cancelled") page.errorText = app.loginErrorText(message, detail)
        }
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingMedium

            PageHeader {
                title: qsTrId("rustrx-bt-create-account")
            }

            // the server, unless the login page brought one
            ChoiceBox {
                id: picker
                visible: !page.homeserver.length
                // not while the server's steps run
                enabled: ["token", "terms", "browser"].indexOf(page.step.step) < 0
                label: qsTrId("rustrx-la-homeserver")
                value: Servers.servers[0]
                choices: Servers.servers.map(function (s) { return { value: s, text: s } })
                         .concat([{ value: "other", text: qsTrId("rustrx-me-server-other") }])
                onChosen: {
                    picker.value = value
                    if (value !== "other") page.probe()
                    else otherField.forceActiveFocus()
                }
            }
            TextField {
                id: otherField
                visible: !page.homeserver.length && picker.value === "other"
                width: parent.width
                label: qsTrId("rustrx-la-homeserver")
                placeholderText: label
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText | Qt.ImhUrlCharactersOnly
                EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                EnterKey.onClicked: { focus = false; page.probe() }
            }
            DetailItem {
                visible: page.homeserver.length > 0
                label: qsTrId("rustrx-la-homeserver")
                value: page.serverName
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Medium
                running: (page.serverName.length > 0 && !page.server.probed && !page.errorText.length) || page.busy || rustrx.loggingIn
                visible: running
            }

            // an account service: its own page
            PageButton {
                visible: page.oauth
                //: %1 the server name
                //% "Create the account at %1"
                text: qsTrId("rustrx-bt-register-oauth").arg(page.server.name)
                enabled: !rustrx.loggingIn
                onClicked: {
                    errorText = ""
                    rustrx.loginOauth("", page.serverName, true)
                }
            }
            Note {
                visible: page.oauth
                kind: "footnote"
                //: %1 the server name
                //% "Makes the account on the page of %1 in the browser and logs you in here."
                text: qsTrId("rustrx-la-create-account-oauth").arg(page.server.name)
            }

            // the server's own steps, in the app
            Column {
                width: parent.width
                visible: page.server.probed && !page.oauth && !page.step.step
                spacing: Theme.paddingMedium
                TextField {
                    id: nameField
                    width: parent.width
                    //: registration: the user name, the part of the Matrix ID before the server
                    //% "User name"
                    label: qsTrId("rustrx-la-register-name")
                    placeholderText: label
                    //: %1 the server name: what the Matrix ID will look like
                    //% "Your Matrix ID will be @name:%1"
                    description: qsTrId("rustrx-la-register-name-hint").arg(page.server.name || "")
                    inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                    EnterKey.iconSource: "image://theme/icon-m-enter-next"
                    EnterKey.onClicked: passwordField.focus = true
                }
                PasswordField {
                    id: passwordField
                    width: parent.width
                    placeholderText: qsTrId("rustrx-ph-password")
                    label: placeholderText
                    EnterKey.enabled: text.length > 0 && nameField.text.trim().length > 0
                    EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                    EnterKey.onClicked: page.start()
                }
                PageButton {
                    text: qsTrId("rustrx-bt-create-account")
                    enabled: !page.busy && !rustrx.loggingIn && nameField.text.trim().length > 0 && passwordField.text.length > 0
                    onClicked: page.start()
                }
            }

            // a registration token
            Column {
                width: parent.width
                visible: page.step.step === "token"
                spacing: Theme.paddingMedium
                Note {
                    //% "This server needs a registration token, which its admins hand out."
                    text: qsTrId("rustrx-la-register-token-note")
                }
                TextField {
                    id: tokenField
                    width: parent.width
                    //% "Registration token"
                    label: qsTrId("rustrx-la-register-token")
                    placeholderText: label
                    inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                    EnterKey.enabled: text.trim().length > 0
                    EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                    EnterKey.onClicked: page.next(text.trim(), false)
                }
                PageButton {
                    //: registration: goes on to the server's next step
                    //% "Continue"
                    text: qsTrId("rustrx-bt-register-continue")
                    enabled: !page.busy && tokenField.text.trim().length > 0
                    onClicked: page.next(tokenField.text.trim(), false)
                }
            }

            // the server's terms
            Column {
                width: parent.width
                visible: page.step.step === "terms"
                spacing: Theme.paddingMedium
                Note {
                    //% "This server asks you to accept its terms:"
                    text: qsTrId("rustrx-la-register-terms-note")
                }
                Repeater {
                    model: page.step.policies || []
                    LinkRow {
                        text: modelData.name
                        description: modelData.url
                        onClicked: app.openExternal(modelData.url)
                    }
                }
                TextSwitch {
                    id: acceptSwitch
                    //% "I accept these terms"
                    text: qsTrId("rustrx-sw-register-accept")
                }
                PageButton {
                    text: qsTrId("rustrx-bt-register-continue")
                    enabled: !page.busy && acceptSwitch.checked
                    onClicked: page.next("", true)
                }
            }

            // a step on the server's own page (a captcha)
            Column {
                width: parent.width
                visible: page.step.step === "browser"
                spacing: Theme.paddingMedium
                Note {
                    //% "This server wants a step done on its own page, a captcha for example. Open it, finish it there, then come back and continue."
                    text: qsTrId("rustrx-la-register-browser-note")
                }
                ButtonLayout {
                    width: parent.width
                    Button {
                        //% "Open the page"
                        text: qsTrId("rustrx-bt-register-open-page")
                        onClicked: app.openExternal(page.step.url)
                    }
                    Button {
                        text: qsTrId("rustrx-bt-register-continue")
                        enabled: !page.busy
                        onClicked: page.next("", false)
                    }
                }
            }

            Note {
                visible: page.step.step === "closed"
                //: %1 the server name
                //% "%1 takes no sign-ups from apps. Sign up on its website or with another app, then log in here."
                text: qsTrId("rustrx-la-register-closed").arg(page.server.name || page.serverName)
            }
            Note {
                visible: page.step.step === "unsupported"
                //: %1 the server name
                //% "%1 needs an email address or a phone number to sign up, which Rustrx does not ask for. Sign up on its website or with another app, then log in here."
                text: qsTrId("rustrx-la-register-unsupported").arg(page.server.name || page.serverName)
            }

            Note {
                kind: "error"
                text: page.errorText
            }

            Note {
                visible: page.server.probed && !page.oauth && !page.step.step
                kind: "footnote"
                text: qsTrId("rustrx-la-password-note")
            }
        }
        VerticalScrollDecorator { }
    }
}
