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

// One's own Matrix ID as a QR code (FluffyChat's), for someone beside you
// to scan: in Rustrx under Add room or contact, Scan a QR code; in other
// apps with their own scanner or the phone's camera, as a matrix.to link.
// The link under it copies with a tap. The core makes the code (own_qr).
Page {
    id: page

    property string link
    property int modulesWide
    property string modules

    Component.onCompleted: rustrx.command({ cmd: "own_qr" })
    Connections {
        target: rustrx
        onOwnQr: {
            page.link = qr.link
            page.modulesWide = qr.width
            page.modules = qr.modules
        }
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingLarge

            PageHeader {
                //: the page with one's own QR code
                //% "My QR code"
                title: qsTrId("rustrx-he-own-qr")
                description: rustrx.userId
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Large
                running: page.modulesWide === 0
                visible: running
            }

            // as wide as the page allows, upright or turned
            QrCode {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width - 2 * Theme.horizontalPageMargin, page.height - Theme.itemSizeLarge * 2)
                modulesWide: page.modulesWide
                modules: page.modules
            }

            Note {
                visible: page.modulesWide > 0
                //% "Someone who scans this can start a chat with you. It shows only your Matrix ID."
                text: qsTrId("rustrx-la-own-qr-hint")
            }

            BackgroundItem {
                visible: page.link.length > 0
                width: parent.width
                height: linkLabel.height + 2 * Theme.paddingMedium
                onClicked: {
                    Clipboard.text = page.link
                    Notices.show(qsTrId("rustrx-no-link-copied"), Notice.Short)
                }
                Label {
                    id: linkLabel
                    x: Theme.horizontalPageMargin
                    width: parent.width - 2 * x
                    anchors.verticalCenter: parent.verticalCenter
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WrapAnywhere
                    font.pixelSize: Theme.fontSizeSmall
                    color: parent.highlighted ? Theme.highlightColor : Theme.secondaryHighlightColor
                    text: page.link
                }
            }
        }

        VerticalScrollDecorator { }
    }
}
