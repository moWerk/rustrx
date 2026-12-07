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
import Rustrx 1.0
import Sailfish.Silica 1.0
import "../components"
import "../markup.js" as Markup

// A room's members, a search on top that narrows them by name or Matrix
// ID while typing. A member's menu: a direct chat, or ignoring them. Below
// the members, in sections of their own: those asking to join, the
// invited and the banned (a tap on one opens their page: let in, revoke,
// lift the ban).
Page {
    id: page

    property string roomId
    property string roomName
    property var members: []
    // the member a direct chat was asked for from this page
    property string pendingDm
    // a member's picture full screen (the menu's Show picture): asked for
    // large (avatar_full), the page opens when it has come
    property string pictureFor
    function showPicture(userId) {
        pictureFor = userId
        rustrx.command({ cmd: "avatar_full", user_id: userId, room_id: roomId })
    }

    // back from a person's page (a kick, a ban, a new role): the list again
    onStatusChanged: if (status === PageStatus.Active && members.length) rustrx.command({ cmd: "room_members", room_id: roomId })
    Connections {
        target: rustrx
        onMembers: if (roomId === page.roomId) page.members = members
    }

    property string filter
    // the sections in their order; a member without a membership (an older
    // core) counts as joined
    readonly property var groups: ["join", "knock", "invite", "ban"]
    function groupOf(m) { return m.membership && groups.indexOf(m.membership) >= 0 ? m.membership : "join" }
    readonly property int joinedCount: members.filter(function (m) { return groupOf(m) === "join" }).length
    // the rows, by section; the first of a section after the members
    // carries its header
    readonly property var shown: {
        var f = filter.trim().toLowerCase()
        var out = []
        for (var g = 0; g < groups.length; g++) {
            var first = true
            for (var i = 0; i < members.length; i++) {
                var m = members[i]
                if (groupOf(m) !== groups[g]) continue
                if (f.length && (m.name || "").toLowerCase().indexOf(f) < 0 && m.user_id.toLowerCase().indexOf(f) < 0) continue
                out.push({ user_id: m.user_id, name: m.name, role: m.role, power: m.power, group: groups[g],
                           has_avatar: m.has_avatar === true, header: first && g > 0 })
                first = false
            }
        }
        return out
    }
    function sectionName(group) {
        //% "Asking to join"
        if (group === "knock") return qsTrId("rustrx-se-members-knock")
        //% "Invited"
        if (group === "invite") return qsTrId("rustrx-se-members-invited")
        //% "Banned"
        return qsTrId("rustrx-se-members-banned")
    }

    // the people with a role: owner, admin or moderator (by their level
    // where the server names no role); members have none
    function roleName(m) {
        if (m.role === "creator") return qsTrId("rustrx-la-role-creator")
        if (m.role === "admin" || m.power === "infinite" || m.power >= Tunables.powerAdmin) return qsTrId("rustrx-la-role-admin")
        if (m.role === "moderator" || m.power >= Tunables.powerModerator) return qsTrId("rustrx-la-role-moderator")
        return ""
    }

    Connections {
        target: rustrx
        onDmReady: {
            // a direct chat opened from a member row here replaces the room
            if (userId !== page.pendingDm) return
            page.pendingDm = ""
            var main = pageStack.find(function (p) { return p.objectName === "main" })
            pageStack.replaceAbove(main, Qt.resolvedUrl("RoomPage.qml"),
                                   { roomId: roomId, roomName: rustrx.roomInfo(roomId).name || userId })
        }
        onErrorOccurred: {
            if (cmd === "create_dm") page.pendingDm = ""
            if (cmd === "avatar_full") page.pictureFor = ""
        }
        onAvatarFull: {
            if (userId !== page.pictureFor || page.status !== PageStatus.Active) return
            page.pictureFor = ""
            pageStack.push(Qt.resolvedUrl("ImagePage.qml"), { source: path, fullLoaded: true })
        }
    }

    // the title and the search above the list, not in it: a new list with
    // every letter took the focus away from the search (a list is a focus
    // scope), and the keyboard closed after each one
    Column {
        id: top
        width: parent.width
        PageHeader {
            //: %n the room's members
            //% "%n members"
            title: qsTrId("rustrx-se-members", page.joinedCount)
            description: page.roomName
        }
        SearchField {
            width: parent.width
            //% "Search members"
            placeholderText: qsTrId("rustrx-ph-member-search")
            inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
            onTextChanged: page.filter = text
            EnterKey.iconSource: "image://theme/icon-m-enter-close"
            EnterKey.onClicked: focus = false
        }
    }

    SilicaListView {
        id: list
        anchors { top: top.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        model: page.shown
        currentIndex: -1

        delegate: Column {
            width: list.width
            SectionHeader {
                visible: modelData.header
                text: visible ? page.sectionName(modelData.group) : ""
            }
            ListItem {
                id: row
                contentHeight: Theme.itemSizeMedium
                // oneself: only Show picture (no direct chat, no ignore);
                // no menu without a picture
                menu: isSelf && modelData.has_avatar !== true ? null : memberMenu
                readonly property bool isSelf: modelData.user_id === rustrx.userId
                onClicked: pageStack.push(Qt.resolvedUrl("UserPage.qml"),
                                          { userId: modelData.user_id, roomId: page.roomId, name: modelData.name || "" })

                // online or away (rustrx.presence), as a direct chat's row
                // has it: a dot before the role, none when offline or not
                // known. Small rooms ask for it as their rows appear
                Component.onCompleted: if (page.joinedCount <= Tunables.presenceAskMembers) rustrx.askPresence(modelData.user_id)
                // we verified them (members' `verified`): the check, before
                // the presence dot and the role
                Image {
                    id: verifiedMark
                    visible: modelData.verified === true
                    anchors {
                        right: presenceDot.visible ? presenceDot.left : role.visible ? role.left : parent.right
                        rightMargin: presenceDot.visible || role.visible ? Theme.paddingMedium : Theme.horizontalPageMargin
                        verticalCenter: parent.verticalCenter
                    }
                    source: visible ? "image://theme/icon-s-accept?" + Tunables.securityComplete : ""
                    sourceSize.width: Theme.iconSizeSmall
                    sourceSize.height: Theme.iconSizeSmall
                }
                Rectangle {
                    id: presenceDot
                    readonly property string presenceState: rustrx.presence.version >= 0 ? rustrx.presence.state(modelData.user_id) : ""
                    visible: presenceState.length > 0
                    width: Math.round(Theme.iconSizeMedium / 5)
                    height: width
                    radius: width / 2
                    anchors {
                        right: role.visible ? role.left : parent.right
                        rightMargin: role.visible ? Theme.paddingMedium : Theme.horizontalPageMargin
                        verticalCenter: parent.verticalCenter
                    }
                    color: Theme.presenceColor(presenceState === "online" ? Theme.PresenceAvailable : Theme.PresenceAway)
                }
                RowTexts {
                    anchors {
                        left: parent.left
                        leftMargin: Theme.horizontalPageMargin
                        right: verifiedMark.visible ? verifiedMark.left : presenceDot.visible ? presenceDot.left : role.visible ? role.left : parent.right
                        rightMargin: verifiedMark.visible || presenceDot.visible || role.visible ? Theme.paddingMedium : Theme.horizontalPageMargin
                        verticalCenter: parent.verticalCenter
                    }
                    richText: true
                    text: rustrx.emojify(Markup.escaped(modelData.name || modelData.user_id),
                                         Math.round(Theme.fontSizeMedium * Tunables.emojiScaleList))
                    description: modelData.user_id
                    // the name in the person's colour, as in the chat
                    titleColour: app.personColour(modelData.user_id)
                    highlighted: row.highlighted
                }
                // the role at the row's end, as the room's permissions page
                // lists its staff (it was a lowercase tag after the name)
                Label {
                    id: role
                    anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                    visible: text.length > 0
                    font.pixelSize: Theme.fontSizeSmall
                    color: Theme.secondaryHighlightColor
                    text: page.roleName(modelData)
                }

                Component {
                    id: memberMenu
                    ContextMenu {
                        // their picture full screen, as a tap on it on their page
                        MenuItem {
                            visible: modelData.has_avatar === true
                            //: a member's long-press menu: their picture full screen
                            //% "Show picture"
                            text: qsTrId("rustrx-me-show-picture")
                            onClicked: page.showPicture(modelData.user_id)
                        }
                        MenuItem {
                            visible: !row.isSelf
                            //% "Direct chat"
                            text: qsTrId("rustrx-me-direct-chat")
                            onClicked: {
                                page.pendingDm = modelData.user_id
                                rustrx.command({ cmd: "create_dm", user_id: modelData.user_id })
                            }
                        }
                        MenuItem {
                            visible: !row.isSelf
                            //% "Ignore this person"
                            text: qsTrId("rustrx-me-ignore")
                            onClicked: {
                                var uid = modelData.user_id, core = rustrx
                                //% "Ignoring"
                                row.remorseAction(qsTrId("rustrx-re-ignoring"), function () {
                                    core.command({ cmd: "ignore_user", user_id: uid })
                                })
                            }
                        }
                    }
                }
            }
        }

        ViewPlaceholder {
            enabled: list.count === 0 && page.filter.trim().length > 0
            //: %1 the search text
            //% "No members match “%1”"
            text: qsTrId("rustrx-la-no-member-match").arg(page.filter.trim())
        }

        VerticalScrollDecorator { }
    }
}
