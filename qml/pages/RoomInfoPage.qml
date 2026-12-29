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
import "../history-share.js" as HistoryShare
import "../hidden-kinds.js" as HiddenKinds
import "../servers.js" as Servers

// The room behind the conversation, attached to the right of RoomPage:
// name and topic, alias, encryption, the members, and in the pulley an
// invitation, a report and the way out. What can be changed here is what
// the room's power levels allow (the core's room_settings, its `may`):
// the same page for everyone, a control in place of a line where one may;
// the rooms's roles, addresses, server access and upgrade on pages of
// their own, for those who may.
Page {
    id: page

    property string roomId
    property var info: rustrx.roomInfo(roomId)
    property var memberList: []
    property bool membersLoaded
    // the room's permissions and settings, from the core (room_settings)
    property var settings: ({})
    readonly property var may: settings.may || ({})
    // a space's settings: no chat things (notifications, calls, encryption)
    readonly property bool isSpace: info.is_space === true
    // who may join, as the core names it; the choices offered here (members
    // of its spaces only where it is in one)
    readonly property var rules: info.parents && info.parents.length
                                 ? ["invite", "knock", "restricted", "knock_restricted", "public"]
                                 : ["invite", "knock", "public"]
    readonly property int knocks: app.knockCount(roomId)
    // a restricted rule's spaces: as just sent (join_allow), else as the
    // room's state has them (room_settings)
    property var sentAllow
    readonly property var allow: sentAllow || settings.join_allow || ({ spaces: [], other: 0 })
    readonly property bool restricted: info.join_rule === "restricted" || info.join_rule === "knock_restricted"
    // outside the qsTrId: a function inside its arguments made lupdate drop
    // the //% text, and the row showed its raw id (0.8 audit)
    readonly property int joinedCount: memberList.filter(function (m) { return !m.membership || m.membership === "join" }).length

    function refresh() {
        info = rustrx.roomInfo(roomId)
    }

    property string notifyMode: ""
    // whether one's own messages here are deleted after a while ("off",
    // "day", "week", "month"; the core's auto_delete), "" until known
    property string autoDelete: ""
    // this room's choice for saving received media ("default", "save",
    // "never"; the core's auto_save), "" until known
    property string autoSave: ""
    // one's own name and picture in this room (own_room_profile), until
    // known undefined
    property var ownRoom
    // "Ring me in this room", kept on this device (the core's room_ring);
    // undefined until it is known
    property var ring
    // Attached to every room page as it opens, so nothing is asked before
    // the page is first swiped to: a big room's whole member list stayed off
    // every room open (audit MI1/T1). The settings the room page asked for
    // already show meanwhile.
    property bool asked
    // how the other members' devices stand (room_trust): "unsigned",
    // "verified" or "" (nothing to say), and how many have such a device
    property string trust
    property int unsignedMembers
    Component.onCompleted: if (app.roomSettingsById[app.roomSettingsKey(roomId)]) settings = app.roomSettingsById[app.roomSettingsKey(roomId)]
    onStatusChanged: if (status === PageStatus.Activating && !asked) {
        asked = true
        rustrx.command({ cmd: "room_members", room_id: roomId })
        rustrx.command({ cmd: "get_notification_mode", room_id: roomId })
        if (!isSpace) rustrx.command({ cmd: "get_room_ring", room_id: roomId })
        if (!isSpace) rustrx.command({ cmd: "get_auto_delete", room_id: roomId })
        if (!isSpace) rustrx.command({ cmd: "get_auto_save", room_id: roomId })
        if (!isSpace) rustrx.command({ cmd: "own_room_profile", room_id: roomId })
        if (!isSpace) rustrx.command({ cmd: "room_trust", room_id: roomId })
        rustrx.command({ cmd: "room_settings", room_id: roomId })
    }

    Connections {
        target: rustrx
        // only the list this page asked for (the composer asks for its own)
        onMembers: {
            if (roomId !== page.roomId || !page.asked) return
            memberList = members
            membersLoaded = true
        }
        onRoomSettings: if (settings.room_id === page.roomId) page.settings = settings
        onJoinAllow: if (allow.room_id === page.roomId) page.sentAllow = allow.allow
        onRoomTrust: if (roomId === page.roomId) { page.trust = trust; page.unsignedMembers = unsignedMembers }
        //: after Room info's "New room key": the room's key was dropped
        //% "Your next message here goes with a new key"
        onRoomKeyDiscarded: if (roomId === page.roomId) Notices.show(qsTrId("rustrx-no-room-key-discarded"), Notice.Short)
        // someone's identity changed or was accepted: their devices may too
        onIdentityWarnings: if (roomId === page.roomId && page.asked) rustrx.command({ cmd: "room_trust", room_id: page.roomId })
        // a page below (a space's) asked for its own link: only on top
        onRoomLink: {
            if (roomId !== page.roomId || pageStack.currentPage !== page) return
            Clipboard.text = link
            Notices.show(qsTrId("rustrx-no-link-copied"), Notice.Short)
        }
        onErrorOccurred: {
            if (cmd === "set_room_name" || cmd === "set_room_topic") refresh()
            // a refused change: show the settings as they are
            if (["set_history_visibility", "set_guest_access", "enable_encryption", "set_directory_visibility"].indexOf(cmd) >= 0)
                rustrx.command({ cmd: "room_settings", room_id: page.roomId })
            // a refused choice goes back and says why (decision 3, 0.8 audit)
            if (cmd === "set_join_rule") joinBox.revert(app.friendlyError(cmd, message))
            else if (cmd === "set_history_visibility") historyBox.revert(app.friendlyError(cmd, message))
            else if (cmd === "set_notification_mode") notifyBox.revert(app.friendlyError(cmd, message))
            else if (cmd === "set_room_ring") rustrx.command({ cmd: "get_room_ring", room_id: page.roomId })
            else if (cmd === "set_auto_delete") autoDeleteBox.revert("")
            else if (cmd === "set_auto_save") autoSaveBox.revert("")
            else if (cmd === "set_own_room_name") rustrx.command({ cmd: "own_room_profile", room_id: page.roomId })
        }
        //% "Reported to your server's admins"
        onReported: if (what.room_id === page.roomId) Notices.show(qsTrId("rustrx-no-reported"), Notice.Short)
        onRoomUpgraded: {
            if (roomId !== page.roomId) return
            //% "Upgraded: the room's members are asked to follow to the new one"
            Notices.show(qsTrId("rustrx-no-room-upgraded"), Notice.Long)
        }
        onNotificationMode: if (roomId === page.roomId) page.notifyMode = mode
        onRoomRing: if (roomId === page.roomId) page.ring = ring
        onAutoDelete: if (roomId === page.roomId) page.autoDelete = after
        onAutoSaveMode: if (roomId === page.roomId) page.autoSave = mode
        onOwnRoomProfile: if (profile.room_id === page.roomId) page.ownRoom = profile
    }

    // the room list carries the name and topic; pick changes up. The
    // settings again only when this room's entry changed (a new event in it,
    // which a change of its levels or rules is), not for every other room's
    // message (audit R1)
    Connections {
        target: rustrx.rooms
        onDataChanged: {
            var before = JSON.stringify(page.info)
            refresh()
            if (JSON.stringify(page.info) !== before)
                settingsLater.restart()
        }
    }
    // someone changed the room's settings or levels: read them again, once
    Timer { id: settingsLater; interval: Tunables.typingDebounceMs; onTriggered: rustrx.command({ cmd: "room_settings", room_id: page.roomId }) }
    Connections { target: rustrx.spaces; onDataChanged: refresh() }
    Connections { target: rustrx.people; onDataChanged: refresh() }

    // a flickable, not a list: a list without rows scrolls back to its top
    // whenever its header changes size, as when a combo box opens
    // (Luna-Terra-CG's report)
    SilicaFlickable {
        id: flick
        anchors.fill: parent
        contentHeight: column.height

        // the entry nearest the finger first (Direct Matrix call in a direct chat,
        // then Group call), Invite farthest; leaving is a button at the page's end, since
        // as the nearest entry it was taken in error (dodoradio)
        PullDownMenu {
            MenuItem {
                // shown before the settings arrive too: the server decides then
                visible: page.may.invite !== false
                //% "Invite someone"
                text: qsTrId("rustrx-me-invite")
                onClicked: pageStack.push(inviteDialog)
            }
            MenuItem {
                visible: !info.is_dm
                //% "Report this room"
                text: qsTrId("rustrx-me-report-room")
                onClicked: {
                    var d = pageStack.push(Qt.resolvedUrl("../components/ReasonDialog.qml"), {
                        //% "Report this room"
                        title: qsTrId("rustrx-he-report-room"),
                        acceptText: qsTrId("rustrx-bt-report"),
                        text: qsTrId("rustrx-la-report-goes-to-server")
                    })
                    d.accepted.connect(function () {
                        var c = { cmd: "report_room", room_id: page.roomId }
                        if (d.reason.trim().length) c.reason = d.reason.trim()
                        rustrx.command(c)
                    })
                }
            }
            MenuItem {
                visible: page.may.avatar === true && !info.is_dm
                //% "Change the room's picture"
                text: qsTrId("rustrx-me-room-picture")
                // the gallery, as before; a tap on the picture also offers a photo
                onClicked: roomPictureChoice.pickPicture()
            }
            // every room: a call through Element Call (the author's name, 0.8.9)
            // not in restricted mode where the room is or may be encrypted:
            // the widget driver gives the call's keys to every device
            // (call-gate.js; the core refuses too)
            MenuItem {
                visible: !page.isSpace && app.call.state === "idle" && !(rustrx.restrictedMode && info.encrypted !== false)
                //: a call with everyone in the room through Element Call (in an encrypted room it needs the Gecko 153 add-on)
                //% "Element group call"
                text: qsTrId("rustrx-me-call-element")
                onClicked: app.startElementCall(roomId)
            }
            // a direct chat: a call with the other person in what they speak
            // (the author's ask, 2026-12-04: no button per protocol): native
            // unless the other person used classic calls here lately and
            // never MatrixRTC (the core picks, docs/CALLS.md "Which call");
            // end-to-end encrypted like its messages either way; the last
            // entry, nearest the finger
            MenuItem {
                visible: !page.isSpace && info.is_dm === true && !!info.dm_user && app.call.state === "idle"
                //: a call with the one other person of a direct chat, in whatever their app speaks
                //% "Direct Matrix call"
                text: qsTrId("rustrx-me-voip-call")
                onClicked: rustrx.directCall(roomId, info.dm_user, info.name || info.dm_user)
            }
        }

        RemorsePopup { id: leaveRemorse }

        Column {
            id: column
            width: flick.width
            // the settings tabs' room between rows, so buttons and switches
            // stand as far apart here as there (0.8 audit)
            spacing: Theme.paddingMedium

            PageHeader {
                title: info.name || ""
                description: info.is_dm ? "" : page.isSpace
                             //% "Space"
                             ? qsTrId("rustrx-he-space")
                             //% "Room"
                             : qsTrId("rustrx-he-room")
            }

            // the room's threads and members, close to the top where they are
            // found, each on a page of its own; lines that open a page, as
            // everywhere (0.8 audit)
            Column {
                width: parent.width
                LinkRow {
                    visible: !page.isSpace
                    height: Theme.itemSizeMedium
                    icon: "image://theme/icon-m-chat"
                    iconSize: Theme.iconSizeMedium
                    //% "Threads"
                    text: qsTrId("rustrx-bt-threads")
                    onClicked: pageStack.push(Qt.resolvedUrl("ThreadsPage.qml"), { roomId: roomId, roomName: info.name || "" })
                }
                LinkRow {
                    height: Theme.itemSizeMedium
                    icon: "image://theme/icon-m-people"
                    iconSize: Theme.iconSizeMedium
                    enabled: page.membersLoaded
                    //: %n the room's members
                    //% "Members (%n)"
                    text: qsTrId("rustrx-bt-members", page.joinedCount)
                    onClicked: pageStack.push(Qt.resolvedUrl("MembersPage.qml"), { roomId: roomId, roomName: info.name || "", members: page.memberList })
                    // where the arrow goes once they are there
                    BusyIndicator {
                        anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                        size: BusyIndicatorSize.ExtraSmall
                        running: !page.membersLoaded
                        visible: running
                    }
                }
                // the loaded messages filtered, older ones paged in on request
                LinkRow {
                    visible: !page.isSpace
                    height: Theme.itemSizeMedium
                    icon: "image://theme/icon-m-search"
                    iconSize: Theme.iconSizeMedium
                    //: room page line: opens the search in this room's loaded messages
                    //% "Search in this room"
                    text: qsTrId("rustrx-bt-room-search")
                    onClicked: pageStack.push(Qt.resolvedUrl("RoomSearchPage.qml"), { roomId: roomId, roomName: info.name || "" })
                }
                // the chat at a day: Silica's date picker, as the calendar
                // asks for one; the room's page jumps there (RoomPage.jumpToDate)
                LinkRow {
                    visible: !page.isSpace
                    height: Theme.itemSizeMedium
                    icon: "image://theme/icon-m-date"
                    iconSize: Theme.iconSizeMedium
                    enabled: rustrx.openRoomId === roomId
                    //: room page line: asks for a date, then the chat shows that day's first message
                    //% "Jump to a date"
                    text: qsTrId("rustrx-bt-jump-to-date")
                    onClicked: {
                        var r = app.roomPageOf(page.roomId)
                        if (!r) return
                        var obj = pageStack.animatorPush("Sailfish.Silica.DatePickerDialog",
                                                         { date: new Date(), acceptDestination: r,
                                                           acceptDestinationAction: PageStackAction.Pop })
                        obj.pageCompleted.connect(function (dialog) {
                            dialog.accepted.connect(function () {
                                r.dateJump = new Date(dialog.year, dialog.month - 1, dialog.day).getTime()
                            })
                        })
                    }
                }
                // the room's pictures and videos in a grid, its files in a
                // list (MediaPage; the author's ask, 0.8.7)
                LinkRow {
                    visible: !page.isSpace
                    height: Theme.itemSizeMedium
                    icon: "image://theme/icon-m-image"
                    iconSize: Theme.iconSizeMedium
                    //: room page line: opens the room's pictures, videos and files
                    //% "Media and files"
                    text: qsTrId("rustrx-bt-media-files")
                    onClicked: pageStack.push(Qt.resolvedUrl("MediaPage.qml"), { roomId: roomId, roomName: info.name || "" })
                }
                // the whole chat into a folder in Documents (ExportChatPage)
                LinkRow {
                    visible: !page.isSpace
                    height: Theme.itemSizeMedium
                    icon: "image://theme/icon-m-document"
                    iconSize: Theme.iconSizeMedium
                    //: room page line: exports the whole chat into a folder
                    //% "Export chat"
                    text: qsTrId("rustrx-bt-export-chat")
                    onClicked: pageStack.push(Qt.resolvedUrl("ExportChatPage.qml"), { roomId: roomId, roomName: info.name || "" })
                }
                // the room's polls, open and ended, with their votes
                // (PollHistoryPage, polls.rs)
                LinkRow {
                    visible: !page.isSpace
                    height: Theme.itemSizeMedium
                    icon: "image://theme/icon-m-history"
                    iconSize: Theme.iconSizeMedium
                    text: qsTrId("rustrx-he-polls")
                    onClicked: pageStack.push(Qt.resolvedUrl("PollHistoryPage.qml"), { roomId: roomId, roomName: info.name || "" })
                }
                // the composer's push-up menu holds its four entries
                LinkRow {
                    visible: !page.isSpace
                    height: Theme.itemSizeMedium
                    icon: "image://theme/icon-m-levels"
                    iconSize: Theme.iconSizeMedium
                    //: room page line: opens the page that makes a new poll in this room
                    //% "Create a poll"
                    text: qsTrId("rustrx-bt-create-poll")
                    onClicked: pageStack.push(Qt.resolvedUrl("PollPage.qml"), { roomId: roomId, roomName: info.name || "" })
                }
            }

            // name and topic: fields for moderators, labels for everyone else.
            // Nothing is sent on its own: the name on Enter, the topic by its
            // Save button, which only appears once the text differs.
            TextField {
                id: nameField
                visible: page.may.name === true && !info.is_dm
                width: parent.width
                label: page.isSpace ? qsTrId("rustrx-la-space-name")
                                    : qsTrId("rustrx-la-room-name")
                placeholderText: label
                text: info.name || ""
                EnterKey.enabled: text.trim().length > 0 && text.trim() !== (info.name || "")
                EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                EnterKey.onClicked: {
                    rustrx.command({ cmd: "set_room_name", room_id: roomId, name: text.trim() })
                    focus = false
                }
            }

            TextArea {
                id: topicField
                visible: page.may.topic === true && !info.is_dm
                width: parent.width
                //% "Topic"
                label: qsTrId("rustrx-la-topic")
                placeholderText: label
                text: info.topic || ""
            }

            // a button, as on the server access page: a text area has no
            // Enter to give (0.8 audit)
            PageButton {
                visible: page.may.topic === true && !info.is_dm && topicField.text !== (info.topic || "")
                //% "Save topic"
                text: qsTrId("rustrx-bt-save-topic")
                onClicked: {
                    rustrx.command({ cmd: "set_room_topic", room_id: roomId, topic: topicField.text })
                    topicField.focus = false
                }
            }

            Note {
                visible: page.may.topic !== true && text.length > 0
                text: info.topic || ""
            }

            // the room's picture, large, well below the name and topic (the
            // author's wish); for moderators a tap changes it, with a photo
            // taken now (back camera first) or one from the gallery (0.8)
            Item { width: 1; height: Theme.paddingLarge }
            PictureChoice {
                id: roomPictureChoice
                visible: !info.is_dm
                width: parent.width
                enabled: page.may.avatar === true
                //% "Room picture"
                title: qsTrId("rustrx-he-room-picture")
                onPicked: {
                    rustrx.setRoomAvatar(page.roomId, path)
                    //% "Setting the room's picture"
                    Notices.show(qsTrId("rustrx-no-room-picture"), Notice.Short)
                }
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Theme.itemSizeHuge
                    height: width
                    radius: width * app.avatarRadius
                    visible: !roomPicture.visible
                    color: Theme.rgba(Theme.primaryColor, Theme.opacityFaint)
                    Label {
                        anchors.centerIn: parent
                        text: info.name ? info.name.charAt(0).toUpperCase() : "?"
                        font.pixelSize: Theme.fontSizeHuge
                        color: Theme.primaryColor
                    }
                }
                Image {
                    id: roomPicture
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Theme.itemSizeHuge
                    height: width
                    visible: status === Image.Ready
                    asynchronous: true
                    fillMode: Image.PreserveAspectCrop
                    sourceSize.width: width
                    sourceSize.height: height
                    // the version makes a changed picture load past Qt's image cache
                    source: info.avatar_path ? rustrx.picture(info.avatar_path) + "?v=" + (info.avatar_v || 0) : ""
                    // the same mask as the room list
                    layer.enabled: app.avatarRadius > 0
                    layer.effect: RoundMask { radius: app.avatarRadius }
                }
            }

            // the address, or the room's ID where it has none (the author
            // looked for something to post and found nothing); a tap copies
            // a matrix.to link, which opens in any client (onRoomLink)
            BackgroundItem {
                id: addressItem
                readonly property bool hasAlias: !!(info.alias && info.alias.length)
                visible: hasAlias || !info.is_dm
                width: parent.width
                height: aliasItem.height
                // the core's link names the servers that know the room
                onClicked: rustrx.command({ cmd: "room_link", room_id: page.roomId })
                // at the page's left edge, the label above the address (a
                // DetailItem centred it on the label's column)
                Column {
                    id: aliasItem
                    x: Theme.horizontalPageMargin
                    width: parent.width - 2 * x
                    topPadding: Theme.paddingSmall
                    bottomPadding: Theme.paddingSmall
                    Label {
                        width: parent.width
                        text: addressItem.hasAlias
                              //% "Address"
                              ? qsTrId("rustrx-la-alias")
                              //: a room without an address: its ID stands in
                              //% "Room ID"
                              : qsTrId("rustrx-la-room-id")
                        font.pixelSize: Theme.fontSizeExtraSmall
                        color: Theme.secondaryHighlightColor
                    }
                    Label {
                        width: parent.width
                        text: addressItem.hasAlias ? info.alias : page.roomId
                        wrapMode: Text.WrapAnywhere
                        color: addressItem.highlighted ? Theme.highlightColor : Theme.primaryColor
                    }
                }
            }
            // who may join: anyone, people who ask, members of its spaces,
            // or invited people only
            ChoiceBox {
                id: joinBox
                visible: !info.is_dm
                enabled: info.can_join_rules === true
                label: qsTrId("rustrx-la-who-can-join")
                value: info.join_rule || "invite"
                choices: page.rules.map(function (r) {
                    return { value: r, text: app.joinRuleName(r, ""),
                             //% "Only admins can change it."
                             hint: info.can_join_rules === true ? "" : qsTrId("rustrx-la-rule-admins-only") }
                })
                onChosen: {
                    if (info.join_rule && info.can_join_rules === true)
                        rustrx.command({ cmd: "set_join_rule", room_id: roomId, rule: value })
                }
            }
            // a restricted rule's spaces, to see and change (0.9.3 E8)
            LinkRow {
                objectName: "join-allow"
                visible: !info.is_dm && page.restricted
                enabled: info.can_join_rules === true || page.allow.spaces.length > 0
                //: room settings: opens the list of spaces whose members may join this room
                //% "Spaces whose members may join"
                text: qsTrId("rustrx-la-join-allow")
                description: page.allow.spaces.map(function (s) { return s.name || s.room_id }).join(", ")
                onClicked: pageStack.push(Qt.resolvedUrl("JoinAllowPage.qml"), { roomId: page.roomId })
            }
            // people asking to join it
            BannerItem {
                visible: page.knocks > 0
                onClicked: pageStack.push(Qt.resolvedUrl("KnockPage.qml"))
                //: %n open requests to join rooms or spaces
                //% "%n requests to join. Tap to answer."
                text: qsTrId("rustrx-la-banner-knocks", page.knocks)
            }
            // who reads what was said before they came; a line for everyone,
            // a choice for those who may
            ChoiceBox {
                id: historyBox
                visible: !info.is_dm && page.settings.history_visibility !== undefined
                enabled: page.may.history === true
                //% "Who can read the history"
                label: qsTrId("rustrx-la-history")
                value: page.settings.history_visibility || "shared"
                readonly property string hint: page.may.history === true
                                               //% "Changes apply to what is said from now on."
                                               ? qsTrId("rustrx-la-history-hint") : qsTrId("rustrx-la-rule-admins-only")
                choices: [
                    //% "Members, all of it"
                    { value: "shared", text: qsTrId("rustrx-me-history-shared"), hint: historyBox.hint },
                    //% "Members, since they were invited"
                    { value: "invited", text: qsTrId("rustrx-me-history-invited"), hint: historyBox.hint },
                    //% "Members, since they joined"
                    { value: "joined", text: qsTrId("rustrx-me-history-joined"), hint: historyBox.hint },
                    //% "Anyone, without joining"
                    { value: "world_readable", text: qsTrId("rustrx-me-history-anyone"), hint: historyBox.hint }
                ]
                onChosen: {
                    if (page.may.history === true && page.settings.history_visibility)
                        rustrx.command({ cmd: "set_history_visibility", room_id: roomId, value: value })
                }
            }
            // guests: only where anyone may join anyway
            TextSwitch {
                visible: page.may.guest === true && info.join_rule === "public"
                //% "Guests may join"
                text: qsTrId("rustrx-la-guests")
                //% "People without an account, through servers that allow guests."
                description: qsTrId("rustrx-la-guests-hint")
                checked: page.settings.guests === true
                automaticCheck: false
                onClicked: rustrx.command({ cmd: "set_guest_access", room_id: roomId, allowed: !checked })
            }
            // the server's public room list (where search finds it); not
            // for a direct chat (0.9.4 F30, the author's D18), unless one is
            // listed, so it can be taken off (the address row's way)
            TextSwitch {
                visible: page.may.aliases === true && page.settings.directory_public !== null && page.settings.directory_public !== undefined
                         && (!info.is_dm || page.settings.directory_public === true)
                //% "Listed in the room directory"
                text: qsTrId("rustrx-la-directory")
                //% "Your server's public list of rooms, where search finds it."
                description: qsTrId("rustrx-la-directory-hint")
                checked: page.settings.directory_public === true
                automaticCheck: false
                onClicked: rustrx.command({ cmd: "set_directory_visibility", room_id: roomId, listed: !checked })
            }
            DetailItem {
                visible: !page.isSpace
                //% "Encryption"
                label: qsTrId("rustrx-la-encryption")
                //% "On"
                value: info.encrypted ? qsTrId("rustrx-la-on")
                //% "Off"
                                      : qsTrId("rustrx-la-off")
            }
            // the members' devices, nheko's shield kept calm: one small
            // mark and a line, only when there is something to say (the
            // message rows' mark for an unverified device, the check)
            Item {
                visible: !page.isSpace && info.encrypted && page.trust.length > 0
                width: parent.width
                height: visible ? Math.max(trustMark.height, trustLabel.height) : 0
                Icon {
                    id: trustMark
                    x: Theme.horizontalPageMargin
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.iconSizeSmall
                    height: width
                    sourceSize.width: width
                    sourceSize.height: height
                    source: page.trust === "unsigned" ? "image://theme/icon-s-high-importance" : "image://theme/icon-m-acknowledge"
                    color: page.trust === "unsigned" ? Theme.errorColor : app.okColour
                }
                Label {
                    id: trustLabel
                    anchors {
                        left: trustMark.right
                        leftMargin: Theme.paddingMedium
                        right: parent.right
                        rightMargin: Theme.horizontalPageMargin
                        verticalCenter: parent.verticalCenter
                    }
                    wrapMode: Text.Wrap
                    font.pixelSize: Theme.fontSizeSmall
                    color: Theme.secondaryHighlightColor
                    text: page.trust === "unsigned"
                          //: %n members with at least one device they did not verify themselves
                          //% "%n members have a device they did not verify."
                          ? qsTrId("rustrx-la-room-trust-unsigned", page.unsignedMembers)
                          //: room details, under Encryption: every other member is verified
                          //% "You verified everyone here."
                          : qsTrId("rustrx-la-room-trust-verified")
                }
            }
            // the room's key dropped (nheko's /discardsession): the next
            // message shares a new one with the devices as they are then
            PageButton {
                objectName: "new-room-key"
                visible: !page.isSpace && info.encrypted === true
                //: Room info, encrypted room: replaces the key the room's messages are encrypted with
                //% "New room key"
                text: qsTrId("rustrx-bt-discard-room-key")
                //% "Your next message goes with a new key, shared with the members' devices as they are now. Use it after removing a device or a member you no longer trust. Older messages keep their key."
                hint: qsTrId("rustrx-la-discard-room-key-hint")
                onClicked: rustrx.command({ cmd: "discard_room_key", room_id: roomId })
            }
            // one way: a room cannot be unencrypted again
            PageButton {
                visible: !page.isSpace && !info.encrypted && page.may.encryption === true
                //% "Turn on encryption"
                text: qsTrId("rustrx-bt-encrypt-room")
                //% "It cannot be turned off again. Bridges, bots and newcomers may not read what was said before."
                hint: qsTrId("rustrx-la-encrypt-room-hint")
                onClicked: {
                    //% "Turning on encryption, for good"
                    encryptRemorse.execute(qsTrId("rustrx-re-encrypt-room"), function () {
                        rustrx.command({ cmd: "enable_encryption", room_id: roomId })
                    })
                }
            }
            RemorsePopup { id: encryptRemorse }
            // the room's ID, which every room has; a tap copies it too
            BackgroundItem {
                id: idRow
                width: parent.width
                height: idLabel.height + 2 * Theme.paddingSmall
                onClicked: {
                    Clipboard.text = roomId
                    //% "Room ID copied"
                    Notices.show(qsTrId("rustrx-no-room-id-copied"), Notice.Short)
                }
                Label {
                    id: idLabel
                    x: Theme.horizontalPageMargin
                    width: parent.width - 2 * x
                    anchors.verticalCenter: parent.verticalCenter
                    text: roomId
                    wrapMode: Text.WrapAnywhere
                    horizontalAlignment: Text.AlignRight
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: idRow.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                }
            }

            ChoiceBox {
                id: notifyBox
                visible: !page.isSpace
                //% "Notifications"
                label: qsTrId("rustrx-la-notifications")
                enabled: page.notifyMode.length > 0
                value: page.notifyMode
                choices: [
                    //% "Default"
                    { value: "default", text: qsTrId("rustrx-me-notify-default") },
                    //% "All messages"
                    { value: "all", text: qsTrId("rustrx-me-notify-all") },
                    //% "Mentions only"
                    { value: "mentions", text: qsTrId("rustrx-me-notify-mentions") },
                    //% "Muted"
                    { value: "mute", text: qsTrId("rustrx-me-notify-mute") }
                ]
                onChosen: {
                    if (page.notifyMode.length)
                        rustrx.command({ cmd: "set_notification_mode", room_id: roomId, mode: value })
                }
            }

            TextSwitch {
                visible: !page.isSpace
                // Favs, the one name (decision 1, 0.8 audit)
                //: Favs is a name in Rustrx: keep it untranslated (the main tab bar's width depends on it).
                //% "In Favs"
                text: qsTrId("rustrx-sw-favourite")
                checked: info.is_fav === true
                automaticCheck: false
                onClicked: rustrx.command({ cmd: "set_favourite", room_id: roomId, value: !checked })
            }
            TextSwitch {
                visible: !info.is_dm && !page.isSpace
                //% "Low priority"
                text: qsTrId("rustrx-sw-low-priority")
                //% "Sorted below the other rooms."
                description: qsTrId("rustrx-la-low-priority-desc")
                checked: info.is_low === true
                automaticCheck: false
                onClicked: rustrx.command({ cmd: "set_low_priority", room_id: roomId, value: !checked })
            }
            // a direct chat (the account's m.direct) or a room: it moves
            // between People and Rooms. Marking needs exactly one other
            // member (the core's set_is_direct; with nobody else it would
            // do nothing, so the switch hides, the author 12-07);
            // unmarking any time
            TextSwitch {
                visible: !page.isSpace && (info.is_dm === true || (info.joined_members || 0) === 2)
                //: room settings: whether the room counts as a direct chat (listed under People)
                //% "Direct chat"
                text: qsTrId("rustrx-sw-direct-chat")
                //% "Listed with your people, not with the rooms."
                description: qsTrId("rustrx-la-direct-chat-desc")
                checked: info.is_dm === true
                automaticCheck: false
                onClicked: rustrx.command({ cmd: "set_is_direct", room_id: roomId, value: !checked })
            }
            // a space's place in the lists, kept on this phone (0.9.3 E7):
            // its rooms in Rooms, People, Favs and All, and the space itself
            // in the Spaces tab
            TextSwitch {
                objectName: "space-rooms-shown"
                visible: page.isSpace
                //: space settings: whether the rooms of this space show in the room lists
                //% "Show its rooms in the lists"
                text: qsTrId("rustrx-sw-space-rooms-shown")
                //% "Off: its rooms and those of its subspaces leave the lists, but for invitations. Filtering by this space shows them. On this phone only."
                description: qsTrId("rustrx-la-space-rooms-shown-hint")
                checked: (rustrx.hiddenLists.space_rooms || []).indexOf(page.roomId) < 0
                automaticCheck: false
                onClicked: rustrx.setSpaceRoomsShown(page.roomId, !checked)
            }
            TextSwitch {
                objectName: "space-shown"
                visible: page.isSpace
                //: space settings: whether this space shows in the Spaces tab
                //% "Show in the Spaces tab"
                text: qsTrId("rustrx-sw-space-shown")
                //% "Off: the space leaves the Spaces tab and the space filter, and its rooms leave the lists. Settings, App, Hidden spaces and tags brings it back."
                description: qsTrId("rustrx-la-space-shown-hint")
                checked: (rustrx.hiddenLists.spaces || []).indexOf(page.roomId) < 0
                automaticCheck: false
                onClicked: rustrx.setSpaceHidden(page.roomId, checked)
            }
            // the room's own tags, to filter the room list by (0.9)
            LinkRow {
                visible: !page.isSpace
                //: room settings: opens the room's own tags; the room list's filter menu filters by them
                //% "Tags"
                text: qsTrId("rustrx-la-room-tags")
                description: (info.tags || []).join(", ")
                onClicked: pageStack.push(Qt.resolvedUrl("RoomTagsPage.qml"), { roomId: page.roomId })
            }
            // whether a call here rings or comes as a quiet notification
            TextSwitch {
                visible: !page.isSpace
                enabled: page.ring !== undefined
                //: switch on a room's page: whether calls in this room ring the phone
                //% "Ring me in this room"
                text: qsTrId("rustrx-sw-ring-room")
                checked: page.ring === true
                automaticCheck: false
                onClicked: rustrx.command({ cmd: "set_room_ring", room_id: roomId, value: !checked })
            }
            // this room's own sounds, kept on this phone (Service.toneFor):
            // the ringtone where calls ring here
            ToneButton {
                visible: !page.isSpace && page.ring === true
                //: room page: the sound of a call that rings in this room
                //% "Ringtone"
                label: qsTrId("rustrx-la-room-ringtone")
                //: room page, Ringtone and Message sound: the sound chosen in Settings > App applies
                //% "As in the settings"
                defaultText: qsTrId("rustrx-la-tone-settings")
                file: (app.settings.roomTones, String(serviceBridge.call("roomTone", [rustrx.userId, roomId, "ring"]) || ""))
                onChosen: serviceBridge.call("setRoomTone", [rustrx.userId, roomId, "ring", file])
            }
            ToneButton {
                visible: !page.isSpace
                //: room page: the sound of a new message's notification from this room
                //% "Message sound"
                label: qsTrId("rustrx-la-room-message-tone")
                defaultText: qsTrId("rustrx-la-tone-settings")
                file: (app.settings.roomTones, String(serviceBridge.call("roomTone", [rustrx.userId, roomId, "message"]) || ""))
                onChosen: serviceBridge.call("setRoomTone", [rustrx.userId, roomId, "message", file])
            }
            // one's own messages here deleted once they are that old, as
            // nheko does: the earlier ones too, so a choice waits a moment
            // before it goes to the core
            ChoiceBox {
                id: autoDeleteBox
                visible: !page.isSpace
                enabled: page.autoDelete.length > 0
                //: room page: choice of when one's own messages in the room are deleted
                //% "Delete my messages"
                label: qsTrId("rustrx-la-auto-delete")
                value: page.autoDelete
                //: under the choice; it also deletes older messages, and Rustrx must be running for it
                //% "Your own messages here are deleted once they are that old, the earlier ones too. It only happens while Rustrx runs."
                readonly property string hint: qsTrId("rustrx-la-auto-delete-hint")
                choices: [
                    { value: "off", text: qsTrId("rustrx-la-off"), hint: autoDeleteBox.hint },
                    //: choice of Delete my messages
                    //% "After 1 day"
                    { value: "day", text: qsTrId("rustrx-me-auto-delete-day"), hint: autoDeleteBox.hint },
                    //: choice of Delete my messages
                    //% "After 1 week"
                    { value: "week", text: qsTrId("rustrx-me-auto-delete-week"), hint: autoDeleteBox.hint },
                    //: choice of Delete my messages (30 days)
                    //% "After 1 month"
                    { value: "month", text: qsTrId("rustrx-me-auto-delete-month"), hint: autoDeleteBox.hint }
                ]
                onChosen: {
                    if (!page.autoDelete.length) return
                    // the choice now: the remorse's callback runs later
                    var id = roomId, core = rustrx, after = value
                    if (after === "off") {
                        core.command({ cmd: "set_auto_delete", room_id: id, after: after })
                        return
                    }
                    //: remorse timer before a Delete my messages choice takes effect
                    //% "Deleting your older messages"
                    autoDeleteRemorse.execute(qsTrId("rustrx-re-auto-delete"), function () {
                        core.command({ cmd: "set_auto_delete", room_id: id, after: after })
                    })
                }
            }
            // undone: the box shows the choice in force again
            RemorsePopup {
                id: autoDeleteRemorse
                onCanceled: autoDeleteBox.revert("")
            }
            // received media saved by itself here, over Settings > App's
            // "Save received media" (doctorflynt's wish, 0.8.7); a direct
            // chat's covers the person
            ChoiceBox {
                id: autoSaveBox
                visible: !page.isSpace
                // restricted mode: nothing is saved, greyed and saying so
                enabled: page.autoSave.length > 0 && !rustrx.restrictedMode
                //: room page: choice of whether what others send here is saved on the phone by itself
                //% "Save received media"
                label: qsTrId("rustrx-la-room-auto-save")
                value: page.autoSave
                //: under the choice Save received media on a room's page
                //% "Pictures, videos, sounds and files from others here, from now on. Default does what Save received media in the app settings says."
                readonly property string hint: !rustrx.restrictedMode ? qsTrId("rustrx-la-room-auto-save-hint") : qsTrId("rustrx-la-not-in-restricted")
                choices: [
                    //: choice of Save received media on a room's page: as the app settings say
                    //% "Default"
                    { value: "default", text: qsTrId("rustrx-me-auto-save-default"), hint: autoSaveBox.hint },
                    //: choice of Save received media on a room's page
                    //% "Save"
                    { value: "save", text: qsTrId("rustrx-me-auto-save-save"), hint: autoSaveBox.hint },
                    //: choice of Save received media on a room's page
                    //% "Do not save"
                    { value: "never", text: qsTrId("rustrx-me-auto-save-never"), hint: autoSaveBox.hint }
                ]
                onChosen: if (page.autoSave.length) rustrx.command({ cmd: "set_auto_save", room_id: roomId, mode: value })
            }

            // joins, leaves and changes here, over Settings > App's "Hide
            // joins, leaves and changes" (the author, 12-07); kept on this
            // phone (hidden-kinds.js, app.hiddenKinds)
            ChoiceBox {
                id: hideChangesBox
                visible: !page.isSpace
                //: room page: choice of whether joins, leaves and changes show in this room's chat
                //% "Joins, leaves and changes"
                label: qsTrId("rustrx-la-room-hide-changes")
                value: HiddenKinds.roomChoice(app.settings.roomHideChanges, page.roomId) || "default"
                //: under the choice Joins, leaves and changes on a room's page
                //% "Default does what Hide joins, leaves and changes in the app settings says. From the next time the room opens."
                readonly property string hint: qsTrId("rustrx-la-room-hide-changes-hint")
                choices: [
                    //: choice of Joins, leaves and changes on a room's page: as the app settings say
                    //% "Default"
                    { value: "default", text: qsTrId("rustrx-me-room-hide-default"), hint: hideChangesBox.hint },
                    //: choice of Joins, leaves and changes on a room's page: all of them show
                    //% "Show"
                    { value: "show", text: qsTrId("rustrx-me-room-hide-show"), hint: hideChangesBox.hint },
                    //: choice of Joins, leaves and changes on a room's page: the kinds chosen in the app settings stay out
                    //% "Hide"
                    { value: "hide", text: qsTrId("rustrx-me-room-hide-hide"), hint: hideChangesBox.hint }
                ]
                onChosen: app.settings.roomHideChanges = HiddenKinds.withRoomChoice(app.settings.roomHideChanges, page.roomId, value)
            }

            // one's own name and picture in this room only (the member
            // event): a blank name is the profile's again
            TextField {
                id: ownNameField
                visible: !page.isSpace && page.ownRoom !== undefined
                width: parent.width
                //: room page: one's display name in this room only; empty means the usual name
                //% "My name in this room"
                label: qsTrId("rustrx-la-own-room-name")
                placeholderText: page.ownRoom && page.ownRoom.global_name ? page.ownRoom.global_name : label
                text: page.ownRoom && page.ownRoom.own_name ? (page.ownRoom.name || "") : ""
                EnterKey.enabled: page.ownRoom !== undefined && text.trim() !== (page.ownRoom.own_name ? (page.ownRoom.name || "") : "")
                EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                EnterKey.onClicked: {
                    rustrx.command({ cmd: "set_own_room_name", room_id: roomId, name: text.trim() })
                    focus = false
                }
            }
            PictureChoice {
                visible: !page.isSpace && page.ownRoom !== undefined
                width: parent.width
                contentHeight: Theme.itemSizeMedium
                //: room page: one's picture in this room only
                //% "My picture in this room"
                title: qsTrId("rustrx-la-own-room-picture")
                front: true
                //: menu of My picture in this room: back to the profile's picture
                //% "Use my usual picture"
                resetText: page.ownRoom && page.ownRoom.own_avatar ? qsTrId("rustrx-me-own-room-picture-reset") : ""
                onPicked: {
                    rustrx.setOwnRoomAvatar(page.roomId, path)
                    //: notice while one's picture for this room is uploaded
                    //% "Setting your picture in this room"
                    Notices.show(qsTrId("rustrx-no-own-room-picture"), Notice.Short)
                }
                onReset: rustrx.command({ cmd: "set_own_room_avatar", room_id: roomId, path: null })
                OwnAvatar {
                    id: ownRoomPicture
                    x: Theme.horizontalPageMargin
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.iconSizeMedium
                    height: width
                    path: page.ownRoom && page.ownRoom.avatar_path ? page.ownRoom.avatar_path : ""
                    name: page.ownRoom ? (page.ownRoom.name || page.ownRoom.global_name || "") : ""
                    letterSize: Theme.fontSizeMedium
                }
                Label {
                    anchors { left: ownRoomPicture.right; leftMargin: Theme.paddingLarge; right: parent.right
                              rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                    text: qsTrId("rustrx-la-own-room-picture")
                    truncationMode: TruncationMode.Fade
                }
            }

            // for those who may: pages of their own
            SectionHeader {
                visible: page.may.power_levels === true || page.may.aliases === true || page.may.server_acl === true || page.may.upgrade === true
                //% "Moderation"
                text: qsTrId("rustrx-se-moderation")
            }
            Column {
                width: parent.width
                LinkRow {
                    visible: page.may.power_levels === true
                    //% "Roles and permissions"
                    text: qsTrId("rustrx-bt-permissions")
                    onClicked: pageStack.push(Qt.resolvedUrl("RoomPermissionsPage.qml"), { roomId: roomId, settings: page.settings, members: page.memberList })
                }
                LinkRow {
                    visible: page.may.aliases === true
                    //% "Addresses"
                    text: qsTrId("rustrx-bt-addresses")
                    onClicked: pageStack.push(Qt.resolvedUrl("AddressesPage.qml"), { roomId: roomId, settings: page.settings })
                }
                LinkRow {
                    visible: page.may.server_acl === true
                    //% "Server access"
                    text: qsTrId("rustrx-bt-server-acl")
                    onClicked: pageStack.push(Qt.resolvedUrl("ServerAclPage.qml"), { roomId: roomId, settings: page.settings })
                }
                LinkRow {
                    visible: page.may.upgrade === true && page.settings.versions !== undefined && page.settings.versions.length > 0
                    //% "Upgrade the room"
                    text: qsTrId("rustrx-bt-upgrade")
                    //: %1 the room's version
                    //% "Version %1"
                    description: qsTrId("rustrx-la-room-version").arg(page.settings.version || "?")
                    onClicked: pageStack.push(Qt.resolvedUrl("UpgradeRoomPage.qml"), { roomId: roomId, settings: page.settings })
                }
            }
            // a line of space sets the Danger Zone apart (the author)
            Item { width: 1; height: Theme.itemSizeExtraSmall }
            // leaving, here at the end instead of in the pulley (dodoradio),
            // under the header for what cannot be undone (the author)
            SectionHeader { text: qsTrId("rustrx-se-danger-zone") }
            PageButton {
                visible: page.isSpace
                //% "Leave the space and its rooms"
                text: qsTrId("rustrx-me-leave-space-rooms")
                onClicked: {
                    var id = roomId, core = rustrx, nav = app
                    leaveRemorse.execute(qsTrId("rustrx-re-leaving"), function () {
                        core.command({ cmd: "space_leave", space_id: id, with_rooms: true })
                        // the list, also when the remorse ran out early
                        // because the page was swiped away (the app waits;
                        // captured: the page may be gone by then)
                        nav.backToList()
                    })
                }
            }
            PageButton {
                text: page.isSpace
                      //% "Leave space"
                      ? qsTrId("rustrx-me-leave-space")
                      //% "Leave room"
                      : qsTrId("rustrx-me-leave-room")
                onClicked: {
                    var id = roomId, core = rustrx, nav = app
                    leaveRemorse.execute(qsTrId("rustrx-re-leaving"), function () {
                        core.command({ cmd: "leave_room", room_id: id })
                        // the list, also when the remorse ran out early
                        // because the page was swiped away (the app waits;
                        // captured: the page may be gone by then)
                        nav.backToList()
                    })
                }
            }
            Item { width: 1; height: Theme.paddingMedium }
        }

        VerticalScrollDecorator { }
    }

    // invite: a Matrix ID, or someone found while typing: the people of
    // the direct chats first (at once), then the server's user directory
    Component {
        id: inviteDialog
        Dialog {
            id: dialog
            property string term: userField.text.trim().replace(/^@/, "").toLowerCase()
            property var found: []
            property string asked
            // someone from the lists, known to exist; a typed ID is
            // looked up first (InviteUnknownDialog)
            property bool picked
            // a reason goes only with an invitation that hands over no
            // keys (the SDK's invite takes none; the core's invite)
            readonly property string shares: HistoryShare.inviteShares(info.encrypted, page.settings.history_visibility)
            canAccept: userField.text.trim().indexOf("@") === 0 && userField.text.indexOf(":") > 1
            onAccepted: {
                var c = { cmd: "invite", room_id: roomId, user_id: userField.text.trim(), check: !picked }
                if (shares !== "keys" && reasonField.text.trim().length) c.reason = reasonField.text.trim()
                rustrx.command(c)
            }
            function invite(userId) {
                userField.text = userId
                picked = true
                accept()
            }
            // a bare name as an ID on the own server (0.9.4 F9, the
            // author's D10): many servers' directories find no one outside
            // shared rooms. A guess, so looked up first like a typed ID
            readonly property string guess: term.length >= Tunables.minSearchChars ? Servers.idOnOwnServer(term, rustrx.userId) : ""
            function inviteGuess() {
                userField.text = guess
                picked = false
                accept()
            }
            // already in the room or invited: not offered again
            function inRoom(userId) {
                for (var i = 0; i < page.memberList.length; i++) {
                    var m = page.memberList[i]
                    if (m.user_id === userId && (!m.membership || m.membership === "join" || m.membership === "invite")) return true
                }
                return false
            }
            // one's other accounts on this phone, as quick choices before
            // anything is typed (the author's ask, 0.8)
            readonly property var ownAccounts: {
                var out = [], all = rustrx.accounts
                for (var i = 0; i < all.length; i++) {
                    var a = all[i]
                    if (a.shown || !a.user_id || a.user_id === rustrx.userId || inRoom(a.user_id)) continue
                    if (term.length && (a.name || "").toLowerCase().indexOf(term) < 0 && a.user_id.toLowerCase().indexOf(term) < 0) continue
                    out.push({ user_id: a.user_id, name: a.name || "" })
                }
                return out
            }
            // the direct chats' people that match, then the directory's
            function contacts() {
                var out = [], seen = {}
                if (term.length === 0) return out
                for (var k = 0; k < ownAccounts.length; k++) seen[ownAccounts[k].user_id] = true
                for (var i = 0; i < rustrx.people.count && out.length < Tunables.inviteContactsMax; i++) {
                    var r = rustrx.people.get(i)
                    if (!r.dm_user || seen[r.dm_user]) continue
                    if ((r.name || "").toLowerCase().indexOf(term) < 0 && r.dm_user.toLowerCase().indexOf(term) < 0) continue
                    seen[r.dm_user] = true
                    out.push({ user_id: r.dm_user, name: r.name || "" })
                }
                for (var j = 0; j < found.length && out.length < Tunables.inviteContactsMax; j++) {
                    if (seen[found[j].user_id]) continue
                    seen[found[j].user_id] = true
                    out.push({ user_id: found[j].user_id, name: found[j].name || "" })
                }
                // the guess last, unless found already, in the room, or oneself
                if (guess.length && !seen[guess] && guess !== rustrx.userId && !inRoom(guess))
                    out.push({ user_id: guess, name: "", guess: true })
                return out
            }
            Timer {
                id: searchLater
                interval: Tunables.typingDebounceMs
                onTriggered: {
                    if (dialog.term.length < Tunables.minSearchChars) return
                    dialog.asked = dialog.term
                    rustrx.command({ cmd: "search", term: dialog.term })
                }
            }
            Connections {
                target: rustrx
                onSearchResults: if (results.term === dialog.asked) dialog.found = results.users
            }

            SilicaFlickable {
                anchors.fill: parent
                contentHeight: column.height
                Column {
                    id: column
                    width: parent.width
                    DialogHeader {
                        //% "Invite"
                        acceptText: qsTrId("rustrx-dh-invite")
                    }
                    TextField {
                        id: userField
                        width: parent.width
                        //% "Name or Matrix ID, like @name:server"
                        label: qsTrId("rustrx-la-invite-search")
                        placeholderText: label
                        inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                        // the @ is there already, see the login page
                        text: "@"
                        onTextChanged: {
                            if (text.indexOf("@@") === 0) text = text.slice(1)
                            dialog.found = []
                            searchLater.restart()
                        }
                        focus: true
                        EnterKey.enabled: dialog.canAccept
                        EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                        EnterKey.onClicked: dialog.accept()
                    }
                    // shown with the invitation (the room list, the inbox)
                    TextField {
                        id: reasonField
                        visible: dialog.shares !== "keys"
                        width: parent.width
                        label: qsTrId("rustrx-la-reason-optional")
                        placeholderText: label
                        EnterKey.enabled: dialog.canAccept
                        EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                        EnterKey.onClicked: dialog.accept()
                    }
                    // what the invitation hands over of an encrypted room's
                    // earlier messages (MSC4268, history-share.js)
                    Note {
                        kind: "footnote"
                        readonly property string shares: dialog.shares
                        text: shares === "keys"
                              //: invitation dialog, encrypted room whose history is for members: the keys to earlier messages go with the invitation
                              //% "They can read the earlier messages too: the keys go with the invitation."
                              ? qsTrId("rustrx-la-invite-history-keys")
                              : shares === "none"
                              //: invitation dialog, encrypted room whose history members see only from their invitation or join on
                              //% "They cannot read the earlier messages."
                              ? qsTrId("rustrx-la-invite-history-none") : ""
                    }
                    SectionHeader {
                        visible: dialog.ownAccounts.length > 0
                        //% "Your other accounts"
                        text: qsTrId("rustrx-se-invite-own-accounts")
                    }
                    Repeater {
                        model: dialog.ownAccounts
                        BackgroundItem {
                            id: ownRow
                            width: column.width
                            height: Theme.itemSizeMedium
                            onClicked: dialog.invite(modelData.user_id)
                            RowTexts {
                                x: Theme.horizontalPageMargin
                                width: parent.width - 2 * x
                                anchors.verticalCenter: parent.verticalCenter
                                highlighted: ownRow.highlighted
                                text: modelData.name || modelData.user_id
                                description: modelData.name ? modelData.user_id : ""
                            }
                        }
                    }
                    SectionHeader {
                        visible: dialog.ownAccounts.length > 0 && foundList.count > 0
                        //% "People"
                        text: qsTrId("rustrx-se-people")
                    }
                    Repeater {
                        id: foundList
                        model: dialog.contacts()
                        BackgroundItem {
                            id: foundRow
                            width: column.width
                            height: Theme.itemSizeMedium
                            onClicked: modelData.guess ? dialog.inviteGuess() : dialog.invite(modelData.user_id)
                            RowTexts {
                                x: Theme.horizontalPageMargin
                                width: parent.width - 2 * x
                                anchors.verticalCenter: parent.verticalCenter
                                highlighted: foundRow.highlighted
                                text: modelData.name || modelData.user_id
                                description: modelData.name ? modelData.user_id : ""
                            }
                        }
                    }
                }
                VerticalScrollDecorator { }
            }
        }
    }
}
