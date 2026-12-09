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

// The rooms and spaces this account left (Settings, Account), as the
// store knows them: the latest left first; a space says so. A tap shows the room's history read only
// (RoomPage.readOnly); the menu rejoins where the room lets anyone in
// (through the join page) or forgets it on the server, after a countdown;
// the pulley forgets all of them at once (the archive cleared).
Page {
    id: page

    property var rooms: []
    property bool loaded

    // again on every return: a room rejoined from here is gone from the list
    onStatusChanged: if (status === PageStatus.Active) rustrx.command({ cmd: "left_rooms" })

    Connections {
        target: rustrx
        onLeftRooms: { page.rooms = rooms; page.loaded = true }
        onErrorOccurred: if (cmd === "left_rooms" || cmd === "forget_room" || cmd === "forget_rooms") page.loaded = true
    }

    RemorsePopup { id: remorse }

    // rooms anyone may join, or members of a space it belongs to; a ban
    // keeps one out whatever the rule
    function mayRejoin(r) {
        return !r.banned && (r.join_rule === "public" || r.join_rule === "restricted" || r.join_rule === "knock_restricted")
    }

    function leftText(r) {
        if (!r.left_ts) return ""
        var day = rustrx.formatDate(r.left_ts)
        //: a left room's line, %1 the date
        //% "Banned on %1"
        if (r.banned) return qsTrId("rustrx-la-left-banned").arg(day)
        //: a left room's line, %1 the date (someone else made us leave)
        //% "Removed on %1"
        if (r.removed) return qsTrId("rustrx-la-left-removed").arg(day)
        //: a left room's line, %1 the date
        //% "Left on %1"
        return qsTrId("rustrx-la-left-on").arg(day)
    }

    SilicaListView {
        id: list
        anchors.fill: parent
        model: page.rooms

        header: PageHeader {
            title: qsTrId("rustrx-he-left-rooms")
        }

        // the rooms listed now, no others: those left meanwhile wait
        PullDownMenu {
            visible: page.rooms.length > 1
            MenuItem {
                //: left rooms page: the server forgets every room in the list, and the list empties
                //% "Forget all"
                text: qsTrId("rustrx-me-forget-all")
                onClicked: {
                    var ids = page.rooms.map(function (r) { return r.room_id }), core = rustrx
                    //: remorse timer before every left room is forgotten
                    //% "Forgetting all"
                    remorse.execute(qsTrId("rustrx-re-forgetting-all"), function () {
                        core.command({ cmd: "forget_rooms", room_ids: ids })
                    })
                }
            }
        }

        delegate: ListItem {
            id: row
            contentHeight: Theme.itemSizeMedium
            onClicked: pageStack.push(Qt.resolvedUrl("RoomPage.qml"),
                                      { roomId: modelData.room_id, roomName: modelData.name || "", readOnly: true })
            menu: ContextMenu {
                MenuItem {
                    visible: page.mayRejoin(modelData)
                    //: a left room's menu: join it again (through the join page)
                    //% "Rejoin"
                    text: qsTrId("rustrx-me-rejoin")
                    onClicked: pageStack.push(Qt.resolvedUrl("JoinPage.qml"),
                                              { address: modelData.alias || modelData.room_id, via: modelData.via || [] })
                }
                MenuItem {
                    //: a left room's menu: the server forgets it, and it goes from this list
                    //% "Forget"
                    text: qsTrId("rustrx-me-forget")
                    onClicked: {
                        var id = modelData.room_id, core = rustrx
                        //% "Forgetting"
                        row.remorseAction(qsTrId("rustrx-re-forgetting"), function () {
                            core.command({ cmd: "forget_room", room_id: id })
                        })
                    }
                }
            }

            OwnAvatar {
                id: avatar
                x: Theme.horizontalPageMargin
                anchors.verticalCenter: parent.verticalCenter
                width: Theme.iconSizeMedium
                height: width
                letterSize: Theme.fontSizeMedium
                path: modelData.avatar_path || ""
                name: modelData.name || ""
                userId: modelData.room_id || ""
            }
            RowTexts {
                anchors {
                    left: avatar.right
                    leftMargin: Theme.paddingLarge
                    right: parent.right
                    rightMargin: Theme.horizontalPageMargin
                    verticalCenter: parent.verticalCenter
                }
                text: modelData.name || modelData.room_id
                // a left space says so, as "Rooms you share" and the join page's results do
                description: [modelData.is_space ? qsTrId("rustrx-la-kind-space") : "", page.leftText(modelData)]
                             .filter(function (t) { return t.length > 0 }).join(" · ")
                highlighted: row.highlighted
            }
        }

        ViewPlaceholder {
            enabled: page.loaded && page.rooms.length === 0
            //% "No left rooms"
            text: qsTrId("rustrx-la-left-rooms-none")
            //% "Rooms you leave on this phone show up here."
            hintText: qsTrId("rustrx-la-left-rooms-hint")
        }

        BusyIndicator {
            anchors.centerIn: parent
            size: BusyIndicatorSize.Large
            running: !page.loaded
            visible: running
        }

        VerticalScrollDecorator { }
    }
}
