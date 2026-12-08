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

// A restricted room's list of spaces whose members may join (0.9.3 E8):
// the spaces in it, each to take out, and the user's other joined spaces,
// each to add. Every change is sent at once (set_join_rule with the whole
// list, the rule kept); entries of other kinds in the room's list stay as
// they are (the core keeps them).
Page {
    id: page

    property string roomId
    property var info: rustrx.roomInfo(roomId)
    property var settings: app.roomSettingsById[app.roomSettingsKey(roomId)] || ({})
    property var sentAllow
    readonly property var allow: sentAllow || settings.join_allow || ({ spaces: [], other: 0 })
    readonly property var ids: allow.spaces.map(function (s) { return s.room_id })
    readonly property bool canChange: info.can_join_rules === true

    function send(list) {
        rustrx.command({ cmd: "set_join_rule", room_id: roomId, rule: info.join_rule, allow: list })
    }

    Connections {
        target: rustrx
        onJoinAllow: if (allow.room_id === page.roomId) page.sentAllow = allow.allow
        onRoomSettings: if (settings.room_id === page.roomId) page.settings = settings
        onErrorOccurred: if (cmd === "set_join_rule") Notices.show(app.friendlyError(cmd, message), Notice.Short)
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width

            PageHeader {
                title: qsTrId("rustrx-la-join-allow")
                description: page.info.name || ""
            }

            Repeater {
                model: page.allow.spaces
                ListItem {
                    id: allowed
                    width: column.width
                    contentHeight: Theme.itemSizeSmall
                    // the last one stays: a restricted rule needs a space
                    menu: page.canChange && page.ids.length > 1 ? removeMenu : null
                    Label {
                        anchors { left: parent.left; leftMargin: Theme.horizontalPageMargin; right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                        truncationMode: TruncationMode.Fade
                        text: modelData.name || modelData.room_id
                        color: allowed.highlighted ? Theme.highlightColor : Theme.primaryColor
                    }
                    Component {
                        id: removeMenu
                        ContextMenu {
                            MenuItem {
                                //: join allow list: takes a space out of the list of spaces whose members may join
                                //% "Take out"
                                text: qsTrId("rustrx-me-join-allow-remove")
                                onClicked: page.send(page.ids.filter(function (id) { return id !== modelData.room_id }))
                            }
                        }
                    }
                }
            }
            Note {
                kind: "footnote"
                visible: page.allow.other > 0
                //: %n entries of the room's join list that are no space (another app wrote them)
                //% "And %n other entries, kept as they are."
                text: qsTrId("rustrx-la-join-allow-other", page.allow.other)
            }

            SectionHeader {
                visible: page.canChange
                //: join allow list: the user's other spaces, to add to the list
                //% "Add one of your spaces"
                text: qsTrId("rustrx-se-join-allow-add")
            }
            Repeater {
                model: page.canChange ? rustrx.spaces : null
                BackgroundItem {
                    id: candidate
                    // the shown account's spaces not in the list yet
                    visible: page.ids.indexOf(model.room_id) < 0 && (typeof model.account !== "number" || model.account === rustrx.accountKey)
                    width: column.width
                    height: visible ? Theme.itemSizeSmall : 0
                    onClicked: page.send(page.ids.concat([model.room_id]))
                    Label {
                        anchors { left: parent.left; leftMargin: Theme.horizontalPageMargin; right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                        truncationMode: TruncationMode.Fade
                        text: model.name || model.room_id
                        color: candidate.highlighted ? Theme.highlightColor : Theme.primaryColor
                    }
                }
            }
            Note {
                kind: "footnote"
                //% "Members of these spaces may join without an invitation. Only spaces you are in can be added here."
                text: qsTrId("rustrx-la-join-allow-hint")
            }
        }
        VerticalScrollDecorator { }
    }
}
