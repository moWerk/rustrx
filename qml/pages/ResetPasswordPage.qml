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

// A forgotten password (0.9.3 G3), from the login page: the server's own
// way. With an account service (MAS) its recovery page opens in the
// browser; a server without one sends a mail with a link to the address
// of the account, and the new password is set here once the link was
// opened (password_reset_start, password_reset; "password_reset" steps).
Page {
    id: page

    property string user
    property string homeserver
    property string serverName
    // the server's last step (password_reset), {} while asking
    property var step: ({})
    property string errorText
    property bool busy: true

    Component.onCompleted: rustrx.command({ cmd: "password_reset_start", user: user, homeserver: homeserver })

    Connections {
        target: rustrx
        onPasswordReset: {
            page.busy = false
            page.errorText = ""
            if (step.step === "page") app.openExternal(step.url)
            if (step.step === "error") {
                //: password reset: no account of this server has the address
                //% "No account on this server has this address."
                page.errorText = step.reason === "unknown_email" ? qsTrId("rustrx-la-reset-unknown-email")
                               //: password reset: the server does not reset passwords by mail
                               //% "This server does not reset passwords by mail. Ask its admins."
                               : step.reason === "closed" ? qsTrId("rustrx-la-reset-closed") : (step.message || "")
                return
            }
            if (step.step === "not_confirmed") {
                //% "The link in the mail was not opened yet. Open it, then try again."
                page.errorText = qsTrId("rustrx-la-reset-not-confirmed")
                return
            }
            page.step = step
        }
        onErrorOccurred: {
            if (cmd !== "password_reset_start" && cmd !== "password_reset") return
            page.busy = false
            page.errorText = app.friendlyError(cmd, message)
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
                //: page title: resetting a forgotten password
                //% "Forgotten password"
                title: qsTrId("rustrx-he-reset-password")
                description: page.serverName
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Medium
                running: page.busy
                visible: running
            }

            // the account service's page
            Note {
                visible: page.step.step === "page"
                //% "Your server's page for a lost password is open in the browser. Come back and log in once the password is new."
                text: qsTrId("rustrx-la-reset-page")
            }
            PageButton {
                visible: page.step.step === "page"
                text: qsTrId("rustrx-bt-sso-open-again")
                onClicked: app.openExternal(page.step.url)
            }
            Note {
                visible: page.step.step === "no_page"
                //% "Your server has no page for a lost password that Rustrx knows. Ask its admins."
                text: qsTrId("rustrx-la-reset-no-page")
            }

            // the mail
            Column {
                width: parent.width
                visible: page.step.step === "email"
                spacing: Theme.paddingMedium
                Note {
                    //% "Your server sends a mail with a link to the address of your account."
                    text: qsTrId("rustrx-la-reset-email-note")
                }
                TextField {
                    id: emailField
                    width: parent.width
                    //% "Email address of the account"
                    label: qsTrId("rustrx-la-reset-email")
                    placeholderText: label
                    inputMethodHints: Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                    EnterKey.enabled: text.indexOf("@") > 0
                    EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                    EnterKey.onClicked: sendMail.clicked()
                }
                PageButton {
                    id: sendMail
                    //% "Send the mail"
                    text: qsTrId("rustrx-bt-reset-send-mail")
                    enabled: !page.busy && emailField.text.indexOf("@") > 0
                    onClicked: {
                        page.busy = true
                        page.errorText = ""
                        rustrx.command({ cmd: "password_reset_start", user: page.user, homeserver: page.homeserver, email: emailField.text.trim() })
                    }
                }
            }

            // the new password, once the link was opened
            Column {
                width: parent.width
                visible: page.step.step === "mail_sent"
                spacing: Theme.paddingMedium
                Note {
                    //% "The mail is on its way. Open its link, then set the new password here."
                    text: qsTrId("rustrx-la-reset-mail-sent")
                }
                PasswordField {
                    id: newPassword
                    width: parent.width
                    //% "New password"
                    label: qsTrId("rustrx-la-reset-new-password")
                    placeholderText: label
                    EnterKey.enabled: text.length > 0
                    EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                    EnterKey.onClicked: setPassword.clicked()
                }
                TextSwitch {
                    id: logoutOthers
                    checked: true
                    //% "Log out my other devices"
                    text: qsTrId("rustrx-sw-reset-logout")
                    //% "Whoever knew the old password is logged out too."
                    description: qsTrId("rustrx-la-reset-logout-hint")
                }
                PageButton {
                    id: setPassword
                    //% "Set the password"
                    text: qsTrId("rustrx-bt-reset-set")
                    enabled: !page.busy && newPassword.text.length > 0
                    onClicked: {
                        page.busy = true
                        page.errorText = ""
                        rustrx.command({ cmd: "password_reset", password: newPassword.text, logout_devices: logoutOthers.checked })
                    }
                }
            }

            Column {
                width: parent.width
                visible: page.step.step === "done"
                spacing: Theme.paddingMedium
                Note {
                    //% "The password is new. Log in with it."
                    text: qsTrId("rustrx-la-reset-done")
                }
                PageButton {
                    //% "Back to the login"
                    text: qsTrId("rustrx-bt-reset-back")
                    onClicked: pageStack.pop()
                }
            }

            Note {
                kind: "error"
                text: page.errorText
            }
        }
        VerticalScrollDecorator { }
    }
}
