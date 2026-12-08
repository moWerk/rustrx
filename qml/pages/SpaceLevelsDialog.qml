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

// A role or a permission given in each of a space's rooms where one may
// (0.9.3 E8): the choice, then what it would do in each room (the core's
// preview, nothing sent), and Accept does it ("space_levels" with apply).
// A person's page in a space opens it for their role (userId), the space's
// Roles and permissions page for a permission (permissions: its rows).
Dialog {
    id: dialog

    property string spaceId
    // a person's role, or one of `permissions` ({ key, text, field })
    property string userId
    property string userName
    property var permissions: []
    property int level
    property int ownLevel: 100
    property int permissionIndex: 0
    // the space's own levels (room_settings' levels): a permission starts
    // at the space's value
    property var spaceValues: ({})
    function spaceValue(p) {
        if (!p) return 0
        var v = p.field ? spaceValues[p.key] : (spaceValues.events || {})[p.key]
        return typeof v === "number" ? v : (p.field ? 0 : (spaceValues.state_default || 0))
    }
    onPermissionIndexChanged: if (!userId.length && permissions.length) level = spaceValue(permissions[permissionIndex])

    readonly property string permission: userId.length || !permissions.length ? "" : permissions[permissionIndex].key
    // the preview's rooms (room_id, name, is_space, outcome), for this choice
    property var rooms: []
    property bool loading: true
    // set once built: the choices given at the push ask nothing twice
    property bool ready
    readonly property int changes: rooms.filter(function (r) { return r.outcome === "change" }).length

    function preview() {
        var c = { cmd: "space_levels", space_id: spaceId, level: level }
        if (userId.length) c.user_id = userId
        else c.permission = permission
        loading = true
        rustrx.command(c)
    }
    Component.onCompleted: {
        if (!userId.length && permissions.length) level = spaceValue(permissions[permissionIndex])
        ready = true
        preview()
    }
    onLevelChanged: if (ready) preview()
    onPermissionChanged: if (ready) preview()

    canAccept: !loading && changes > 0
    onAccepted: {
        var c = { cmd: "space_levels", space_id: spaceId, level: level, apply: true }
        if (userId.length) c.user_id = userId
        else c.permission = permission
        rustrx.command(c)
    }

    Connections {
        target: rustrx
        onSpaceLevels: {
            if (result.space_id !== dialog.spaceId || result.applied) return
            // the answer to the newest choice only
            var c = { cmd: "space_levels", space_id: dialog.spaceId, level: dialog.level }
            if (dialog.userId.length) c.user_id = dialog.userId
            else c.permission = dialog.permission
            if (result.level !== dialog.level || (result.user_id || "") !== (c.user_id || "") || (result.permission || "") !== (c.permission || "")) return
            dialog.rooms = result.rooms
            dialog.loading = false
        }
        onErrorOccurred: if (cmd === "space_levels") { dialog.loading = false; Notices.show(app.friendlyError(cmd, message), Notice.Short) }
    }

    function outcomeText(o) {
        //: space-wide roles and permissions: this room would change
        //% "Changes"
        if (o === "change") return qsTrId("rustrx-la-space-level-change")
        //: space-wide roles and permissions: this room has it already
        //% "Already so"
        if (o === "same") return qsTrId("rustrx-la-space-level-same")
        //: space-wide roles and permissions: you may not change it in this room
        //% "Not yours to change"
        if (o === "not_allowed") return qsTrId("rustrx-la-space-level-not-allowed")
        //: space-wide roles and permissions: you are not in this room
        //% "You are not in it"
        if (o === "not_joined") return qsTrId("rustrx-la-space-level-not-joined")
        return o
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width

            DialogHeader {
                //: accept button of the space-wide roles and permissions dialog
                //% "Apply"
                acceptText: qsTrId("rustrx-bt-space-levels-apply")
                title: dialog.userId.length
                       //: dialog title: one person's role given in all rooms of a space
                       //% "Their role in the space's rooms"
                       ? qsTrId("rustrx-he-space-role")
                       //: dialog title: one permission given in all rooms of a space
                       //% "A permission in the space's rooms"
                       : qsTrId("rustrx-he-space-permission")
            }
            Note {
                visible: dialog.userId.length > 0
                kind: "status"
                text: dialog.userName
            }
            ChoiceBox {
                visible: !dialog.userId.length
                label: qsTrId("rustrx-se-who-may")
                value: dialog.permissionIndex
                choices: dialog.permissions.map(function (p, i) { return { value: i, text: p.text } })
                onChosen: dialog.permissionIndex = value
            }
            LevelComboBox {
                label: dialog.userId.length ? qsTrId("rustrx-la-role")
                //: space-wide permissions dialog: the role from which on the permission is open
                //% "Open to"
                                            : qsTrId("rustrx-la-space-level-from")
                level: dialog.level
                ownLevel: dialog.ownLevel
                onChosen: dialog.level = value
            }

            SectionHeader {
                //: space-wide roles and permissions: the list of the space's rooms and what happens in each
                //% "In the space's rooms"
                text: qsTrId("rustrx-se-space-level-rooms")
            }
            Note {
                visible: !dialog.loading
                kind: "status"
                //: %n rooms of the space where the change would be made
                //% "Changes in %n rooms."
                text: qsTrId("rustrx-la-space-level-summary", dialog.changes)
            }
            Repeater {
                model: dialog.loading ? [] : dialog.rooms
                Item {
                    width: column.width
                    height: Theme.itemSizeSmall
                    Label {
                        anchors { left: parent.left; leftMargin: Theme.horizontalPageMargin; right: outcomeLabel.left; rightMargin: Theme.paddingMedium; verticalCenter: parent.verticalCenter }
                        truncationMode: TruncationMode.Fade
                        text: modelData.name || modelData.room_id
                        color: modelData.outcome === "change" ? Theme.highlightColor : Theme.secondaryColor
                    }
                    Label {
                        id: outcomeLabel
                        anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                        font.pixelSize: Theme.fontSizeSmall
                        color: Theme.secondaryHighlightColor
                        text: dialog.outcomeText(modelData.outcome)
                    }
                }
            }
            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Medium
                running: dialog.loading
                visible: running
            }
            Note {
                kind: "footnote"
                //% "The rooms the space lists, a subspace as one room. Each is checked again when you apply, and changed one after the other."
                text: qsTrId("rustrx-la-space-level-hint")
            }
        }
        VerticalScrollDecorator { }
    }
}
