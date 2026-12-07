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
import "../../components"

// Settings, Account, Devices: the account's sessions (DeviceList asks the
// core for them when it is made, so only when this page opens), and the
// account service's page for them where the server has one.
Page {
    id: page

    // the pulley's Remove all other devices (the dev hook presses it too)
    function removeOthers() { deviceList.removeOthers() }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height

        // the account service's own device list, where it keeps them (0.8 audit)
        PullDownMenu {
            visible: deviceList.accountUrl.length > 0 || deviceList.otherCount > 0
            // every other device at once (FluffyChat); an account service
            // removes them on its own page instead
            MenuItem {
                visible: deviceList.accountUrl.length === 0 && deviceList.otherCount > 0
                //% "Remove all other devices"
                text: qsTrId("rustrx-me-remove-other-devices")
                onClicked: page.removeOthers()
            }
            MenuItem {
                visible: deviceList.accountUrl.length > 0
                //% "Open the account page"
                text: qsTrId("rustrx-me-devices-account-page")
                onClicked: deviceList.awayToRemove = app.openExternal(deviceList.accountUrl)
            }
        }

        Column {
            id: column
            width: parent.width

            PageHeader { title: qsTrId("rustrx-se-devices") }

            // the way into the settings search (the author's spec, 12-01)

            DeviceList { id: deviceList; width: parent.width }
        }

        VerticalScrollDecorator { }
    }
}
