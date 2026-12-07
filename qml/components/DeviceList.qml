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

// The account's sessions, listed in place (Settings). Removing one asks
// for the password, as the server requires; a server whose logins an
// account service keeps (matrix.org) takes none, and its own page for the
// device opens in the browser instead (0.8 audit: the prompt was a dead end).
// A server with single sign-on and no account service confirms a removal
// on its own sign-in page in the browser; back in Rustrx, the removal is
// sent again and finishes (the core's device_confirm_page).
Column {
    id: devicesColumn

    property bool loading: true
    property string loadError
    // the account service's device list, "" without one
    property string accountUrl
    // back from the account service's page: the list again, without the removed one
    property bool awayToRemove
    // no account service and a login without password: the server's page confirms
    property bool removeInBrowser
    // a removal waiting for the server's sign-in page: { deviceId, session }
    // (deviceId "": every other device)
    property var confirming: null
    // the devices besides this phone, for "Remove all other devices"
    readonly property int otherCount: deviceModel.count > 0 ? deviceModel.count - currentCount : 0
    property int currentCount

    // every device but this phone logged out, confirmed as one is (Devices
    // page's pulley; not with an account service, whose page removes them)
    function removeOthers() {
        if (devicesColumn.accountUrl.length || devicesColumn.otherCount < 1) return
        if (devicesColumn.removeInBrowser)
            pageStack.push(browserDialog, { others: true })
        else
            pageStack.push(passwordDialog, { others: true })
    }

    Component.onCompleted: rustrx.command({ cmd: "devices" })
    Connections {
        target: Qt.application
        onStateChanged: {
            if (Qt.application.state !== Qt.ApplicationActive) return
            if (devicesColumn.awayToRemove) {
                devicesColumn.awayToRemove = false
                rustrx.command({ cmd: "devices" })
            }
            // back from the sign-in page: the removal again, once
            var c = devicesColumn.confirming
            if (c) {
                devicesColumn.confirming = null
                if (c.deviceId.length)
                    rustrx.command({ cmd: "delete_device", device_id: c.deviceId, password: "", session: c.session })
                else
                    rustrx.command({ cmd: "delete_other_devices", password: "", session: c.session })
            }
        }
    }

    ListModel { id: deviceModel }

    BusyIndicator {
        anchors.horizontalCenter: parent.horizontalCenter
        size: BusyIndicatorSize.Medium
        running: devicesColumn.loading
        visible: running
    }

    Note {
        kind: "error"
        visible: !devicesColumn.loading && deviceModel.count === 0
        //% "The devices could not be loaded"
        text: qsTrId("rustrx-la-devices-failed") + (devicesColumn.loadError.length ? ": " + devicesColumn.loadError : ".")
    }
    Note {
        kind: "footnote"
        visible: devicesColumn.accountUrl.length > 0 && deviceModel.count > 0
        //% "Your account's devices are removed on your server's account page, which opens in the browser."
        text: qsTrId("rustrx-la-devices-account-page")
    }

    Repeater {
        model: deviceModel
        ListItem {
            id: item
            width: devicesColumn.width
            // more lines for an unverified device and the last address
            contentHeight: Math.max(Theme.itemSizeMedium, info.height + 2 * Theme.paddingSmall)
            // this phone can be renamed, not removed here
            menu: deviceMenu

            // verified or not at a glance; a login without encryption keys
            // has nothing to verify and gets no icon. Not verified is a
            // warning, not StateIcon's cross: a cross at a row's right edge
            // read as a delete button (0.8 audit)
            StateIcon {
                id: verifiedIcon
                anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                level: model.keys === true && model.verified === true ? "good" : ""
            }
            Image {
                visible: model.unverified === true
                anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                sourceSize.width: Theme.iconSizeMedium
                sourceSize.height: Theme.iconSizeMedium
                source: visible ? "image://theme/icon-m-warning?" + Theme.errorColor : ""
            }

            Column {
                id: info
                anchors {
                    left: parent.left
                    right: parent.right
                    leftMargin: Theme.horizontalPageMargin
                    rightMargin: Theme.horizontalPageMargin + Theme.iconSizeMedium + Theme.paddingMedium
                    verticalCenter: parent.verticalCenter
                }
                Label {
                    width: parent.width
                    truncationMode: TruncationMode.Fade
                    text: model.name || model.device_id
                    color: item.highlighted ? Theme.highlightColor : Theme.primaryColor
                }
                // the user's own phone is "this phone" everywhere (0.8 audit),
                // on a line of its own so a long name cannot fade it out (the author)
                Label {
                    visible: !!model.current
                    width: parent.width
                    truncationMode: TruncationMode.Fade
                    font.pixelSize: Theme.fontSizeSmall
                    color: item.highlighted ? Theme.highlightColor : Theme.primaryColor
                    //: under the own device's name in the device list
                    //% "This phone"
                    text: qsTrId("rustrx-la-this-phone")
                }
                Label {
                    width: parent.width
                    truncationMode: TruncationMode.Fade
                    font.pixelSize: Theme.fontSizeSmall
                    color: item.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                    text: model.device_id + (model.last_seen_ts ? "  " + app.dayLabel(model.last_seen_ts) + " " + rustrx.formatTime(model.last_seen_ts) : "")
                }
                // the address it was last seen from, as Fractal and nheko show
                // it, on a line of its own (the author, 12-07: the long date
                // cut it off)
                Label {
                    visible: model.last_seen_ip.length > 0
                    width: parent.width
                    truncationMode: TruncationMode.Fade
                    font.pixelSize: Theme.fontSizeSmall
                    color: item.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                    text: model.last_seen_ip
                }
                Label {
                    visible: model.unverified
                    width: parent.width
                    truncationMode: TruncationMode.Fade
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: Theme.errorColor
                    //% "Not verified"
                    text: qsTrId("rustrx-la-device-not-verified")
                }
            }

            Component {
                id: deviceMenu
                ContextMenu {
                    MenuItem {
                        //% "Rename"
                        text: qsTrId("rustrx-me-rename")
                        // the dialog sends it: this menu is destroyed once it
                        // closes, and a handler made here died with it (0.8.6)
                        onClicked: pageStack.push(renameDialog, { deviceId: model.device_id, name: model.name || "" })
                    }
                    MenuItem {
                        visible: !model.current
                        //% "Remove"
                        text: qsTrId("rustrx-me-remove")
                        onClicked: {
                            // the account service removes it on its own page
                            if (model.manage_url) {
                                devicesColumn.awayToRemove = app.openExternal(model.manage_url)
                                return
                            }
                            if (devicesColumn.removeInBrowser) {
                                pageStack.push(browserDialog, { deviceId: model.device_id, deviceName: model.name || model.device_id })
                                return
                            }
                            pageStack.push(passwordDialog, { deviceId: model.device_id, deviceName: model.name || model.device_id })
                        }
                    }
                }
            }
        }
    }

    Component {
        id: renameDialog
        Dialog {
            id: renameDialogPage
            property string deviceId
            property alias name: nameField.text
            canAccept: nameField.text.trim().length > 0
            onAccepted: rustrx.command({ cmd: "rename_device", device_id: deviceId, name: name.trim() })
            Column {
                width: parent.width
                DialogHeader {
                    //% "Rename device"
                    title: qsTrId("rustrx-he-rename-device")
                }
                TextField {
                    id: nameField
                    width: parent.width
                    //% "Device name"
                    placeholderText: qsTrId("rustrx-ph-device-name")
                    label: placeholderText
                    focus: true
                    EnterKey.enabled: renameDialogPage.canAccept
                    EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                    EnterKey.onClicked: renameDialogPage.accept()
                }
            }
        }
    }

    Component {
        id: passwordDialog
        Dialog {
            property string deviceId
            property string deviceName
            // every device but this phone (removeOthers)
            property bool others
            property alias password: field.text
            canAccept: field.text.length > 0
            onAccepted: rustrx.command(others ? { cmd: "delete_other_devices", password: password }
                                              : { cmd: "delete_device", device_id: deviceId, password: password })
            Column {
                width: parent.width
                DialogHeader {
                    title: others
                           //% "Remove all other devices"
                           ? qsTrId("rustrx-me-remove-other-devices")
                           //% "Remove device"
                           : qsTrId("rustrx-he-remove-device")
                }
                Label {
                    x: Theme.horizontalPageMargin
                    width: parent.width - 2 * x
                    wrapMode: Text.Wrap
                    color: Theme.highlightColor
                    text: others
                          //: %n the devices that will be logged out
                          //% "The server asks for your password before %n devices are logged out. This phone stays logged in."
                          ? qsTrId("rustrx-la-remove-other-devices-note", devicesColumn.otherCount)
                          //: %1 device name
                          //% "The server asks for your password before %1 is logged out."
                          : qsTrId("rustrx-la-remove-device-note").arg(deviceName)
                }
                PasswordField {
                    id: field
                    width: parent.width
                    //% "Password"
                    placeholderText: qsTrId("rustrx-ph-password")
                    label: placeholderText
                    focus: true
                }
            }
        }
    }

    // the removal on a single sign-on server: Accept asks the server,
    // which answers with its sign-in page (onDeviceConfirmPage)
    Component {
        id: browserDialog
        Dialog {
            property string deviceId
            property string deviceName
            property bool others
            onAccepted: rustrx.command(others ? { cmd: "delete_other_devices", password: "" }
                                              : { cmd: "delete_device", device_id: deviceId, password: "" })
            Column {
                width: parent.width
                DialogHeader {
                    title: others ? qsTrId("rustrx-me-remove-other-devices")
                                  : qsTrId("rustrx-he-remove-device")
                }
                Label {
                    x: Theme.horizontalPageMargin
                    width: parent.width - 2 * x
                    wrapMode: Text.Wrap
                    color: Theme.highlightColor
                    text: others
                          //: %n the devices that will be logged out
                          //% "Your server confirms this on its sign-in page, which opens in the browser. Come back to Rustrx when you are done there, and %n devices are logged out. This phone stays logged in."
                          ? qsTrId("rustrx-la-remove-other-devices-browser", devicesColumn.otherCount)
                          //: %1 device name
                          //% "Your server confirms this on its sign-in page, which opens in the browser. Come back to Rustrx when you are done there, and %1 is logged out."
                          : qsTrId("rustrx-la-remove-device-browser").arg(deviceName)
                }
            }
        }
    }

    Connections {
        target: rustrx
        onDevices: {
            devicesColumn.loading = false
            devicesColumn.accountUrl = accountUrl
            devicesColumn.removeInBrowser = removeInBrowser
            deviceModel.clear()
            var current = 0
            for (var i = 0; i < devices.length; i++) {
                // only a device with encryption keys can be verified
                var d = devices[i]
                d.unverified = d.keys === true && d.verified === false
                // a ListModel role keeps its first type: no nulls
                d.manage_url = d.manage_url || ""
                d.last_seen_ip = d.last_seen_ip || ""
                if (d.current === true) current++
                deviceModel.append(d)
            }
            devicesColumn.currentCount = current
        }
        onDeviceDeleted: rustrx.command({ cmd: "devices" })
        onDeviceConfirmPage: if (app.openExternal(url)) devicesColumn.confirming = { deviceId: deviceId, session: session }
        onErrorOccurred: if (cmd === "devices") { devicesColumn.loading = false; devicesColumn.loadError = message }
    }
}
