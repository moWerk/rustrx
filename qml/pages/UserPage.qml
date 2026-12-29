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

// One person: their name and Matrix ID, whether we verified them (and a
// warning when their identity changed), their devices, and what can be
// done: a direct chat, verifying, ignoring, reporting; in a
// room their role, and with the power for it changing the role, muting,
// removing, banning (and lifting a ban), revoking an invitation, each
// with an optional reason. What we may comes from the room's power
// levels (user_info's can_* from the core).
Page {
    id: page

    property string userId
    property string roomId
    property string name
    property var info: ({})
    property bool loaded
    property string pendingDm
    // the joined rooms they are in too (shared_rooms)
    property var sharedRooms: []

    function load() { rustrx.command({ cmd: "user_info", user_id: userId, room_id: roomId }) }
    // their status message (rustrx.presence; asked for here, since sliding
    // sync brings no presence)
    readonly property string statusMsg: rustrx.presence.version >= 0 ? rustrx.presence.of(userId).status_msg || "" : ""
    // when they were last active, as their server says: "" when it does not
    readonly property string lastActive: {
        if (rustrx.presence.version < 0) return ""
        var p = rustrx.presence.of(userId)
        //: person's page, under their status message: their server says they are active right now
        //% "Active now"
        if (p.currently_active === true) return qsTrId("rustrx-la-active-now")
        if (p.last_active_ms === undefined || p.last_active_ms < 0) return ""
        //: person's page: %1 how long ago, as the phone says it ("5 minutes ago")
        //% "Last active %1"
        return qsTrId("rustrx-la-last-active").arg(Format.formatDate(new Date(Date.now() - p.last_active_ms), Formatter.TimeElapsed))
    }
    Component.onCompleted: {
        load()
        rustrx.command({ cmd: "get_presence", user_id: userId })
        rustrx.command({ cmd: "shared_rooms", user_id: userId })
        // what one may in the room (removing their messages): app.roomMay
        if (roomId.length) rustrx.command({ cmd: "room_settings", room_id: roomId })
    }

    Connections {
        target: rustrx
        onUserInfo: {
            if (info.user_id !== page.userId) return
            page.info = info
            page.loaded = true
            // after a removal or ban: the rooms shared now too (0.9.4 F19)
            if (page.moderated) {
                page.moderated = false
                rustrx.command({ cmd: "shared_rooms", user_id: page.userId })
            }
        }
        onAvatarFull: if (userId === page.userId && page.picturePage) page.picturePage.source = path
        onSharedRooms: if (userId === page.userId) page.sharedRooms = rooms
        onErrorOccurred: {
            if (cmd === "user_info" || cmd === "kick" || cmd === "ban" || cmd === "unban"
                    || cmd === "verify_user" || cmd === "verify_device" || cmd === "set_device_blocked" || cmd === "set_user_level"
                    || cmd === "identity_pin" || cmd === "identity_withdraw") { page.loaded = true; page.load() }
            // a refused role goes back and says why (decision 3, 0.8 audit)
            if (cmd === "set_user_level" && page.roleBox) page.roleBox.revert(app.friendlyError(cmd, message))
            if (cmd === "redact_recent") page.removing = false
        }
        //% "Reported to your server's admins"
        onReported: if (what.user_id === page.userId) Notices.show(qsTrId("rustrx-no-reported"), Notice.Short)
        // a role or permission given across the space (SpaceLevelsDialog)
        onSpaceLevels: if (result.applied && result.space_id === page.roomId && result.user_id === page.userId) app.spaceLevelsDone(result)
        onSpaceBanned: {
            if (result.user_id !== page.userId) return
            page.load()
            //: %n rooms the person was banned from (the space counts as one)
            //% "Banned in %n rooms"
            Notices.show(qsTrId("rustrx-no-space-banned", result.rooms)
                         //: %n rooms where one could not ban (no power there, or not joined)
                         //% ", not in %n"
                         + (result.skipped > 0 ? qsTrId("rustrx-no-space-banned-skipped", result.skipped) : ""), Notice.Long)
        }
        onRedactProgress: {
            if (progress.user_id !== page.userId || progress.room_id !== page.roomId) return
            page.removing = !progress.finished
            page.removed = progress.done
            page.toRemove = progress.total
            //: %n messages removed
            //% "Removed %n of their messages"
            if (progress.finished) Notices.show(qsTrId("rustrx-no-redacted-recent", progress.done), Notice.Short)
        }
        // their identity changed in the room this page is about, or the
        // warning went: how it stands now
        onIdentityWarnings: if (roomId === page.roomId && page.loaded) page.load()
        // a verification we started with them: its page (emoji to compare)
        // (the shown account's: another one's flow with them has its own, 0.9.4 F28)
        onVerification: if (data.we_started && data.other_user === page.userId && data.account === rustrx.accountKey) app.showVerification(data)
        onDmReady: {
            if (userId !== page.pendingDm) return
            page.pendingDm = ""
            var main = pageStack.find(function (p) { return p.objectName === "main" })
            pageStack.replaceAbove(main, Qt.resolvedUrl("RoomPage.qml"),
                                   { roomId: roomId, roomName: rustrx.roomInfo(roomId).name || userId })
        }
    }

    RemorsePopup { id: remorse }

    // the role as a choice, for the two places it can stand
    Component {
        id: roleChoice
        ChoiceBox {
            label: qsTrId("rustrx-la-role")
            // only roles up to our own level can be given; a level that
            // is no role's (say 75) shows as itself
            readonly property var offered: page.roleLevels.filter(function (l) { return l <= (page.info.own_level || 0) })
            value: page.info.power
            choices: offered.map(function (l) {
                return { value: l, text: page.roleName(l === 100 ? "admin" : l === 50 ? "moderator" : "member"),
                         //% "You can lower your own role, but not raise it again."
                         hint: page.info.is_self ? qsTrId("rustrx-la-role-self-hint") : "" }
            }).concat(page.roleLevels.indexOf(page.info.power) < 0 && page.info.power !== undefined ? [{
                //: a power level that is none of the named roles
                //% "Level %1"
                value: page.info.power, text: qsTrId("rustrx-la-role-level").arg(page.info.power),
                hint: page.info.is_self ? qsTrId("rustrx-la-role-self-hint") : ""
            }] : [])
            onChosen: {
                if (!page.loaded) { revert(""); return }
                if (page.info.is_self && value < page.info.power) {
                    var level = value
                    //% "Lowering your own role: no one below you can give it back"
                    remorse.execute(qsTrId("rustrx-re-self-demote"), function () { page.setLevel(level) })
                    // until the remorse runs out, the box shows the role as it is
                    revert("")
                } else {
                    page.setLevel(value)
                }
            }
        }
    }
    // the loaded role box, wherever it stands
    readonly property Item roleBox: ownRole.item || otherRole.item

    // a moderator's act with its optional reason (components/ReasonDialog)
    function confirm(props, act) {
        var d = pageStack.push(Qt.resolvedUrl("../components/ReasonDialog.qml"), props)
        d.accepted.connect(function () { act(d.reason.trim()) })
    }
    // c: the command with its name written out ({ cmd: "kick", ... })
    function moderate(c, reason) {
        c.room_id = page.roomId
        c.user_id = page.userId
        if (reason.length) c.reason = reason
        page.loaded = false
        page.moderated = true
        rustrx.command(c)
    }
    // a removal, ban or unban sent: its user_info (the core waits for the
    // member's new state) asks for the shared rooms again
    property bool moderated
    readonly property string who: page.info.name || page.name || page.userId
    readonly property bool identityChanged: page.info.identity_state === "pin_violation"
                                            || page.info.identity_state === "verification_violation"
    // a space's member: a ban there reaches its rooms too
    readonly property bool inSpace: page.roomId.length > 0 && rustrx.roomInfo(page.roomId).is_space === true
    // removing their recent messages, while it runs
    property bool removing
    property int removed
    property int toRemove
    // the level a role stands for (the core's moderation.rs)
    readonly property var roleLevels: [0, 50, 100]
    function roleName(role, level) {
        switch (role) {
        //% "Owner"
        case "creator": return qsTrId("rustrx-la-role-creator")
        //% "Admin"
        case "admin": return qsTrId("rustrx-la-role-admin")
        //% "Moderator"
        case "moderator": return qsTrId("rustrx-la-role-moderator")
        //% "Member"
        default: return qsTrId("rustrx-la-role-member")
        }
    }
    // the picture full screen: the small one at once, the large one in
    // its place when it has come
    property Item picturePage
    function showPicture() {
        if (!page.info.avatar_path) return
        picturePage = pageStack.push(Qt.resolvedUrl("ImagePage.qml"),
                                     { source: page.info.avatar_path, fullLoaded: true })
        var c = { cmd: "avatar_full", user_id: page.userId }
        if (page.roomId.length) c.room_id = page.roomId
        rustrx.command(c)
    }
    function setLevel(level) {
        page.loaded = false
        rustrx.command({ cmd: "set_user_level", room_id: page.roomId, user_id: page.userId, level: level })
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        PullDownMenu {
            visible: page.loaded && !page.info.is_self
            MenuItem {
                //% "Report to your server"
                text: qsTrId("rustrx-me-report-user")
                onClicked: page.confirm({
                    //% "Report %1"
                    title: qsTrId("rustrx-he-report-user").arg(page.who),
                    //% "Report"
                    acceptText: qsTrId("rustrx-bt-report"),
                    //% "The admins of your own server get the report, not the room's moderators."
                    text: qsTrId("rustrx-la-report-goes-to-server")
                }, function (reason) {
                    var c = { cmd: "report_user", user_id: page.userId }
                    if (reason.length) c.reason = reason
                    rustrx.command(c)
                })
            }
        }

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingMedium

            PageHeader {
                id: userHeader
                title: page.info.name || page.name || page.userId
                description: page.userId
                // the name in the person's colour, as in the chat
                Binding {
                    target: userHeader
                    property: "titleColor"
                    when: app.personColour(page.userId).length > 0
                    value: app.personColour(page.userId)
                }
            }

            // the status message they set, as written (plain text)
            Note {
                kind: "status"
                text: page.statusMsg
            }
            // and when they were last active (the server's presence)
            Note {
                kind: "status"
                visible: !page.info.is_self && text.length > 0
                text: page.lastActive
            }
            // their local time, where their profile has a time zone (MSC4175)
            Note {
                kind: "status"
                visible: !page.info.is_self && text.length > 0
                text: {
                    var unused = app.now, h = rustrx.hours24
                    var t = page.info.time_zone ? rustrx.timeIn(page.info.time_zone) : ""
                    //: person's page: %1 the time where they are now, %2 their time zone's name (Europe/Berlin)
                    //% "Local time %1 (%2)"
                    return t.length ? qsTrId("rustrx-la-their-local-time").arg(t).arg(page.info.time_zone) : ""
                }
            }

            // their picture, as large as the room's on room info; a tap
            // shows it full screen (avatar_full fetches it larger)
            BackgroundItem {
                id: pictureItem
                visible: personPicture.status === Image.Ready
                width: parent.width
                height: Theme.itemSizeHuge + Theme.paddingLarge
                onClicked: page.showPicture()
                Image {
                    id: personPicture
                    anchors.centerIn: parent
                    width: Theme.itemSizeHuge
                    height: width
                    asynchronous: true
                    fillMode: Image.PreserveAspectCrop
                    sourceSize.width: width
                    sourceSize.height: height
                    source: page.info.avatar_path ? rustrx.picture(page.info.avatar_path) : ""
                    // the same mask as the room list
                    layer.enabled: app.avatarRadius > 0
                    layer.effect: RoundMask { radius: app.avatarRadius }
                }
            }

            // how it stands; lit once verified (0.8 audit: no interactive colour)
            Note {
                kind: page.info.verified ? "paragraph" : "status"
                // a changed identity says it in its own words below
                visible: page.loaded && !page.info.is_self && !page.identityChanged
                text: page.info.verified
                      //% "Verified."
                      ? qsTrId("rustrx-la-user-verified")
                      : page.info.has_identity
                        //% "Not verified. Verify to be sure messages from them are theirs."
                        ? qsTrId("rustrx-la-user-unverified")
                        //% "They have not set up verification."
                        : qsTrId("rustrx-la-user-no-identity")
            }

            PageButton {
                visible: !page.info.is_self
                //% "Direct chat"
                text: qsTrId("rustrx-me-direct-chat")
                onClicked: {
                    page.pendingDm = page.userId
                    rustrx.command({ cmd: "create_dm", user_id: page.userId })
                }
            }
            // their identity changed (the room's warning, Element's words):
            // verify again, or take the warning away
            Note {
                kind: "error"
                visible: page.loaded && page.identityChanged
                text: page.info.identity_state === "verification_violation"
                      //: person's page: their cross-signing identity changed after you had verified them
                      //% "Their verified identity was reset. Verify them again, or withdraw the verification."
                      ? qsTrId("rustrx-la-user-identity-reset-verified")
                      //: person's page: their cross-signing identity changed since this phone first saw it
                      //% "Their identity was reset. Verify them, or dismiss the warning if you expected it."
                      : qsTrId("rustrx-la-user-identity-reset")
            }
            PageButton {
                visible: page.loaded && !page.info.is_self && page.info.has_identity && !page.info.verified
                //% "Verify"
                text: qsTrId("rustrx-bt-verify-user")
                onClicked: rustrx.command({ cmd: "verify_user", user_id: page.userId })
            }
            PageButton {
                visible: page.loaded && page.info.identity_state === "verification_violation"
                //: person's page, after their verified identity changed: they count as unverified from now on
                //% "Withdraw verification"
                text: qsTrId("rustrx-bt-withdraw-verification")
                onClicked: {
                    page.loaded = false
                    rustrx.command({ cmd: "identity_withdraw", user_id: page.userId, room_id: page.roomId })
                }
            }
            PageButton {
                visible: page.loaded && page.info.identity_state === "pin_violation"
                //: person's page, after their identity changed: accepts the new identity as theirs
                //% "Dismiss the warning"
                text: qsTrId("rustrx-bt-dismiss-identity-warning")
                onClicked: {
                    page.loaded = false
                    rustrx.command({ cmd: "identity_pin", user_id: page.userId, room_id: page.roomId })
                }
            }
            PageButton {
                visible: page.loaded && !page.info.is_self
                text: page.info.ignored
                      //% "Stop ignoring"
                      ? qsTrId("rustrx-me-unignore")
                      //% "Ignore this person"
                      : qsTrId("rustrx-me-ignore")
                // with the same undo as the members list and the Ignored
                // page: it hides their messages at once (0.8 audit)
                onClicked: {
                    var ignored = page.info.ignored === true, uid = page.userId, core = rustrx, p = page
                    remorse.execute(ignored ? qsTrId("rustrx-re-unignoring") : qsTrId("rustrx-re-ignoring"), function () {
                        core.command({ cmd: ignored ? "unignore_user" : "ignore_user", user_id: uid })
                        p.load()
                    })
                }
            }

            // their devices, each with its trust: the check for one we
            // trust, the warning for one its owner did not verify (as the
            // own list's), nothing for one only its owner vouches for.
            // The device ID always shows, the name is theirs; one we do
            // not trust yet can be verified on its own (nheko's per-device
            // verify: a request to that device, then the usual comparison)
            SectionHeader {
                visible: page.loaded && !page.info.is_self && !!page.info.devices && page.info.devices.length > 0
                text: qsTrId("rustrx-se-devices")
            }
            Repeater {
                model: page.loaded && !page.info.is_self && page.info.devices ? page.info.devices : []
                ListItem {
                    id: deviceRow
                    width: column.width
                    contentHeight: Math.max(Theme.itemSizeSmall, deviceText.height + 2 * Theme.paddingSmall)
                    menu: deviceMenu
                    // Block (the SDK's blacklist: no room keys from us) asks
                    // with the row's remorse first; Unblock goes at once
                    function setBlocked(blocked) {
                        var c = { cmd: "set_device_blocked", user_id: page.userId, device_id: modelData.device_id,
                                  blocked: blocked, room_id: page.roomId }
                        // sent first: loaded false takes the rows, this one with them
                        if (!blocked) { rustrx.command(c); page.loaded = false; return }
                        var core = rustrx, p = page
                        // restricted mode: the SDK's identity-based sharing
                        // ignores the block (matrix-sdk-crypto 0.20.1), so a
                        // device its owner verified still gets keys; said so,
                        // and blocked all the same for relaxed mode
                        if (rustrx.restrictedMode) Notices.show(qsTrId("rustrx-la-block-no-effect"))
                        //: remorse on a person's device: it gets no keys to your messages from now on
                        //% "Blocking the device"
                        remorseAction(qsTrId("rustrx-re-block-device"), function () { core.command(c); p.loaded = false })
                    }
                    Component {
                        id: deviceMenu
                        ContextMenu {
                            MenuItem {
                                visible: modelData.trust !== "verified" && modelData.blocked !== true
                                //: a menu on one of another person's devices: verifies that device by comparing emoji with it
                                //% "Verify this device"
                                text: qsTrId("rustrx-me-verify-their-device")
                                onClicked: rustrx.command({ cmd: "verify_device", user_id: page.userId, device_id: modelData.device_id })
                            }
                            MenuItem {
                                text: modelData.blocked === true
                                      //: a menu on one of another person's blocked devices: it gets keys again
                                      //% "Unblock this device"
                                      ? qsTrId("rustrx-me-unblock-device")
                                      //: a menu on one of another person's devices: it gets no keys to your messages any more
                                      //% "Block this device"
                                      : qsTrId("rustrx-me-block-device")
                                onClicked: deviceRow.setBlocked(modelData.blocked !== true)
                            }
                        }
                    }
                    StateIcon {
                        anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                        level: modelData.trust === "verified" ? "good" : ""
                    }
                    Image {
                        visible: modelData.trust === "unsigned"
                        anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                        sourceSize.width: Theme.iconSizeMedium
                        sourceSize.height: Theme.iconSizeMedium
                        source: visible ? "image://theme/icon-m-warning?" + Theme.errorColor : ""
                    }
                    Column {
                        id: deviceText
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
                            text: modelData.name || modelData.device_id
                        }
                        Label {
                            visible: !!modelData.name
                            width: parent.width
                            truncationMode: TruncationMode.Fade
                            font.pixelSize: Theme.fontSizeSmall
                            color: Theme.secondaryColor
                            text: modelData.device_id
                        }
                        Label {
                            visible: modelData.trust === "unsigned" && modelData.blocked !== true
                            width: parent.width
                            truncationMode: TruncationMode.Fade
                            font.pixelSize: Theme.fontSizeExtraSmall
                            color: Theme.errorColor
                            //: person's page, under one of their devices that they did not verify themselves
                            //% "Not verified by its owner"
                            text: qsTrId("rustrx-la-device-not-signed")
                        }
                        Label {
                            visible: modelData.blocked === true
                            width: parent.width
                            truncationMode: TruncationMode.Fade
                            font.pixelSize: Theme.fontSizeExtraSmall
                            color: Theme.errorColor
                            text: !rustrx.restrictedMode
                                  //: person's page, under one of their devices the user blocked
                                  //% "Blocked: gets no keys to your messages"
                                  ? qsTrId("rustrx-la-device-blocked")
                                  //: person's page, under a blocked device, and a notice on Block, in restricted mode: the block is ignored there (a device its owner verified still gets keys)
                                  //% "Blocking has no effect in restricted mode."
                                  : qsTrId("rustrx-la-block-no-effect")
                        }
                    }
                }
            }

            // the joined rooms they are in too, by name; a tap opens one
            SectionHeader {
                visible: !page.info.is_self && page.sharedRooms.length > 0
                //: person's page: the joined rooms and chats the person is in too
                //% "Rooms you share"
                text: qsTrId("rustrx-se-shared-rooms")
            }
            Repeater {
                model: page.info.is_self ? [] : page.sharedRooms
                BackgroundItem {
                    id: sharedRow
                    width: column.width
                    height: Theme.itemSizeMedium
                    onClicked: {
                        if (modelData.is_space)
                            pageStack.push(Qt.resolvedUrl("SpacePage.qml"), { spaceId: modelData.room_id, spaceName: modelData.name || "" })
                        else
                            pageStack.push(Qt.resolvedUrl("RoomPage.qml"), { roomId: modelData.room_id, roomName: modelData.name || "" })
                    }
                    RoomRowContent {
                        path: modelData.avatar_path || ""
                        name: modelData.name || ""
                        roomId: modelData.room_id || ""
                        text: modelData.name || modelData.room_id
                        // a space says so, as the join page's results do
                        description: modelData.is_space ? qsTrId("rustrx-la-kind-space") : ""
                        highlighted: sharedRow.highlighted
                    }
                }
            }

            SectionHeader {
                // on one's own page with the role box gone to the end, nothing
                // would stand under it
                visible: page.roomId.length > 0 && page.info.membership !== undefined
                         && !(page.info.is_self && page.info.can_set_level)
                //% "In this room"
                text: qsTrId("rustrx-se-user-room")
            }

            // the role: a line for everyone, a choice for those who may
            DetailItem {
                visible: page.roomId.length > 0 && page.info.membership !== undefined && !page.info.can_set_level
                //% "Role"
                label: qsTrId("rustrx-la-role")
                value: page.roleName(page.info.role, page.info.power)
            }
            // the role box here for others; one's own, which can only go
            // down and not back, at the end under Danger Zone (the author)
            Loader {
                id: otherRole
                width: parent.width
                active: !page.info.is_self
                visible: !!page.info.can_set_level
                sourceComponent: roleChoice
            }
            // their role in each of the space's rooms too, after a preview
            // (0.9.3 E8)
            PageButton {
                visible: page.inSpace && !page.info.is_self && !!page.info.can_set_level
                //: a person's page in a space: opens the dialog that gives their role in the space's rooms
                //% "Their role in the space's rooms"
                text: qsTrId("rustrx-he-space-role")
                onClicked: pageStack.push(Qt.resolvedUrl("SpaceLevelsDialog.qml"), {
                    spaceId: page.roomId, userId: page.userId, userName: page.who,
                    level: typeof page.info.power === "number" ? page.info.power : 0,
                    ownLevel: typeof page.info.own_level === "number" ? page.info.own_level : 100
                })
            }

            // muted: a level below the one for sending messages. Only for
            // those without a role: muting a moderator demoted them, and
            // unmuting could not give their level back (their role is
            // changed above first, on purpose)
            TextSwitch {
                visible: !!page.info.can_mute && page.info.membership === "join" && (page.info.power || 0) < 50
                readonly property int sendLevel: page.info.events_default || 0
                //% "Muted"
                text: qsTrId("rustrx-la-muted")
                //% "They can read, but not write here."
                description: qsTrId("rustrx-la-muted-hint")
                checked: (page.info.power || 0) < sendLevel || (sendLevel === 0 && (page.info.power || 0) < 0)
                automaticCheck: false
                onClicked: page.setLevel(checked ? sendLevel : sendLevel - 1)
            }

            // the moderator's acts as a group of their own, apart from the
            // everyday buttons above (0.8 audit)
            SectionHeader {
                visible: (!!page.info.can_kick && (page.info.membership === "invite" || page.info.membership === "join"))
                         || !!page.info.can_ban
                         || (!page.info.is_self && !page.inSpace && page.info.membership !== undefined
                             && app.roomMay(page.roomId).redact_other === true)
                text: qsTrId("rustrx-se-moderation")
            }
            PageButton {
                visible: !!page.info.can_kick && page.info.membership === "invite"
                //% "Revoke the invitation"
                text: qsTrId("rustrx-bt-revoke-invite")
                onClicked: page.confirm({
                    title: qsTrId("rustrx-bt-revoke-invite"),
                    //% "Revoke"
                    acceptText: qsTrId("rustrx-bt-revoke")
                }, function (reason) { page.moderate({ cmd: "kick" }, reason) })
            }
            PageButton {
                visible: !!page.info.can_kick && page.info.membership === "join"
                //% "Remove from the room"
                text: qsTrId("rustrx-bt-kick")
                onClicked: page.confirm({
                    //% "Remove %1"
                    title: qsTrId("rustrx-he-kick").arg(page.who),
                    //% "Remove"
                    acceptText: qsTrId("rustrx-bt-remove"),
                    //% "They can come back if the room lets them."
                    text: qsTrId("rustrx-la-kick-note")
                }, function (reason) { page.moderate({ cmd: "kick" }, reason) })
            }
            PageButton {
                visible: !!page.info.can_ban && page.info.membership !== "ban"
                //% "Ban from the room"
                text: qsTrId("rustrx-bt-ban")
                onClicked: page.confirm({
                    //% "Ban %1"
                    title: qsTrId("rustrx-he-ban").arg(page.who),
                    //% "Ban"
                    acceptText: qsTrId("rustrx-bt-ban-short"),
                    //% "They are removed and cannot come back until the ban is lifted."
                    text: qsTrId("rustrx-la-ban-note")
                }, function (reason) { page.moderate({ cmd: "ban" }, reason) })
            }
            PageButton {
                visible: !!page.info.can_ban && page.inSpace
                //% "Ban from the space and its rooms"
                text: qsTrId("rustrx-bt-space-ban")
                onClicked: page.confirm({
                    title: qsTrId("rustrx-bt-space-ban"),
                    acceptText: qsTrId("rustrx-bt-ban-short"),
                    //% "They are banned in the space and in each of its rooms where you may ban."
                    text: qsTrId("rustrx-la-space-ban-note")
                }, function (reason) {
                    var c = { cmd: "space_ban", space_id: page.roomId, user_id: page.userId }
                    if (reason.length) c.reason = reason
                    rustrx.command(c)
                })
            }
            // their recent messages, for moderators who may remove others' messages
            PageButton {
                visible: !page.info.is_self && !page.inSpace && page.info.membership !== undefined
                         && app.roomMay(page.roomId).redact_other === true
                enabled: !page.removing
                text: page.removing
                      //: %1 done, %2 all
                      //% "Removing their messages: %1 of %2"
                      ? qsTrId("rustrx-bt-redact-recent-running").arg(page.removed).arg(page.toRemove)
                      //% "Remove their recent messages"
                      : qsTrId("rustrx-bt-redact-recent")
                onClicked: page.confirm({
                    title: qsTrId("rustrx-bt-redact-recent"),
                    acceptText: qsTrId("rustrx-bt-remove"),
                    //% "Up to 100 of their messages among the room's last 200 are removed for everyone, one after the other."
                    text: qsTrId("rustrx-la-redact-recent-note")
                }, function (reason) {
                    var c = { cmd: "redact_recent", room_id: page.roomId, user_id: page.userId }
                    if (reason.length) c.reason = reason
                    page.removing = true
                    rustrx.command(c)
                })
            }
            PageButton {
                visible: !!page.info.can_ban && page.info.membership === "ban"
                //% "Lift the ban"
                text: qsTrId("rustrx-bt-unban")
                onClicked: page.confirm({
                    title: qsTrId("rustrx-bt-unban"),
                    //% "Lift"
                    acceptText: qsTrId("rustrx-bt-lift")
                }, function (reason) { page.moderate({ cmd: "unban" }, reason) })
            }

            // a line of space sets the Danger Zone apart (the author)
            Item { width: 1; height: Theme.itemSizeExtraSmall; visible: ownRole.active && ownRole.visible }
            // lowering one's own role cannot be undone: at the end, under
            // its own header (the author)
            SectionHeader {
                visible: ownRole.active && ownRole.visible
                text: qsTrId("rustrx-se-danger-zone")
            }
            Loader {
                id: ownRole
                width: parent.width
                active: !!page.info.is_self
                visible: !!page.info.can_set_level
                sourceComponent: roleChoice
            }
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
