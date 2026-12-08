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

// A room or space not joined yet, by its address or a link: what it is
// (the server's preview), then Join, or Ask to join where its rule wants
// that (with an optional message). A private space may not give a preview;
// joining and asking are offered all the same. Part of a name finds rooms
// and spaces while typing, in the own server's public directory and in
// matrix.org's (the biggest), or in one server's chosen under the field
// (the own, matrix.org, the last few typed or a new one); with no name the
// chosen directories' biggest rooms are listed, to look through. A tap
// takes one's address.
Page {
    id: page

    // the address (#alias:server or !id), and the servers from a link
    property string address
    property var via: []

    property var preview: ({})
    property bool loading
    property bool waiting
    property bool asked
    // the room asked to join (knocked, or the preview says so): its
    // request can be withdrawn; withdrawn, the preview's "knocked" is past
    property string knockRoom
    property bool withdrawn
    // what went wrong, in words (the server's own text is in the debug log)
    property string problem
    // the address leads nowhere: offer to search for its name (the author's wish, 0.8)
    property bool notFound
    // opened by a link from another app: looked up only at Look up, since
    // the lookup tells the room's server (audit IPC7)
    property bool lookFirst
    // opened from Add room or contact: what was typed there, searched here
    property string term

    // What only joining says: the user's own server named, the address
    // typed here, the search on this page; everything else in the app's
    // words for every page (app.friendlyError, 0.8 audit).
    function problemText(cmd, message) {
        var m = message || ""
        //: %1 the own homeserver, like tchncs.de
        //% "The moderators of this room do not let people from your server (%1) in."
        if (/server is banned/i.test(m)) return qsTrId("rustrx-la-join-server-banned").arg(ownServer)
        //% "You are banned from it."
        if (/banned/i.test(m)) return qsTrId("rustrx-la-preview-banned")
        // the core's lookup failed: the room's server cannot be reached from
        // the user's (no federation there, or a server that is down)
        //: %1 the own homeserver, %2 the room's server, like matrix.org
        //% "Your server (%1) cannot reach %2, so it cannot look up or join rooms there. Some servers do not connect to other servers at all."
        if (/could not be looked up/i.test(m) && /federation|502|bad gateway|unreachable|connect/i.test(m))
            return qsTrId("rustrx-la-join-unreachable").arg(ownServer).arg(page.address.split(":").slice(1).join(":") || "?")
        //% "No room or space has this address. Check it, or type part of its name to search."
        if (isNotFound(m)) return qsTrId("rustrx-la-join-not-found")
        //% "That is no address yet. Type part of the name to search, or the full address, like #room:server."
        if (/sigil|invalid|not a valid/i.test(m)) return qsTrId("rustrx-la-join-not-address")
        return app.friendlyError(cmd, m)
    }
    function isNotFound(m) { return /not found|unknown room|M_NOT_FOUND|no known servers|room alias/i.test(m) }
    // "Search for it": the name part of the address that led nowhere
    function searchName() {
        var name = page.address.replace(/^[#!@]/, "").split(":")[0]
        page.problem = ""
        page.notFound = false
        addressField.text = name
        searchLater.stop()
        page.search()
    }

    // found by part of a name: [{room_id, name, alias, member_count, is_space, server}]
    property var found: []
    property string searched
    // directory answers still out
    property int searching
    // the directory searched: "" the own server's and matrix.org's, else
    // one server's (the own, matrix.org, or one typed in "Other server")
    property string directory
    // a search or a look through went out since the field last changed
    property bool looked
    // the one directory chosen could not be searched (it may not share its
    // directory with other servers, or not be reached)
    property bool directoryFailed

    // the other servers typed in "Other server", newest first, for each
    // account its own, kept in Rustrx's own file (not dconf, audit SEC1):
    // a JSON list of { server, account } (the author's wish, 0.9; until
    // then they were kept for one run only)
    PrivateSettings { id: kept }
    function allServers() {
        try {
            var all = JSON.parse(kept.directoryServers || "[]")
            return Array.isArray(all) ? all : []
        } catch (e) {
            return []
        }
    }
    readonly property var otherServers: {
        var all = allServers(), mine = []
        for (var i = 0; i < all.length; i++)
            if (all[i].account === rustrx.userId && all[i].server && mine.indexOf(all[i].server) < 0
                    && all[i].server !== ownServer && all[i].server !== Tunables.bigDirectoryServer)
                mine.push(all[i].server)
        return mine
    }
    // used again: to the front; the oldest beyond directoryServersMax go
    function rememberServer(server) {
        if (!server.length || server === ownServer || server === Tunables.bigDirectoryServer) return
        var all = allServers(), out = [], count = 1
        for (var i = 0; i < all.length; i++) {
            var mine = all[i].account === rustrx.userId
            if (mine && all[i].server === server) continue
            if (mine && ++count > Tunables.directoryServersMax) continue
            out.push(all[i])
        }
        out.unshift({ server: server, account: rustrx.userId })
        kept.directoryServers = JSON.stringify(out)
    }
    // a remembered server forgotten (a long press on it in the box, 0.9);
    // the own server and matrix.org are never in the list
    function forgetServer(server) {
        var all = allServers(), out = []
        for (var i = 0; i < all.length; i++)
            if (all[i].account !== rustrx.userId || all[i].server !== server) out.push(all[i])
        kept.directoryServers = JSON.stringify(out)
        if (directory === server) chooseDirectory("")
    }
    // the servers the last search asked ("" the own one): a late answer
    // from another choice does not mix in
    property var askedServers: []
    // a server name as the directory takes it: name or IP, an optional port
    function isServerName(t) { return /^(\[[0-9A-Fa-f:.]+\]|[A-Za-z0-9.-]+)(:[0-9]{1,5})?$/.test(t) }
    readonly property string ownServer: rustrx.userId.indexOf(":") > 0 ? rustrx.userId.slice(rustrx.userId.indexOf(":") + 1) : ""
    // a full address or room ID goes to the preview; anything else is searched
    function isAddress(t) { return /^[#!][^:\s]+:\S+$/.test(t) }
    function search() {
        var term = addressField.text.trim().replace(/^#/, "")
        if (isAddress(addressField.text.trim())) return
        // no name: the directory's biggest rooms; one letter: nothing yet
        if (term.length > 0 && term.length < Tunables.minSearchChars) return
        searched = term
        found = []
        looked = true
        directoryFailed = false
        if (directory.length) {
            askedServers = [directory]
            searching = 1
            rustrx.command({ cmd: "search_rooms", term: term, server: directory })
            return
        }
        var big = ownServer !== Tunables.bigDirectoryServer
        askedServers = big ? ["", Tunables.bigDirectoryServer] : [""]
        searching = askedServers.length
        rustrx.command({ cmd: "search_rooms", term: term })
        if (big) rustrx.command({ cmd: "search_rooms", term: term, server: Tunables.bigDirectoryServer })
    }
    // another directory chosen: the search again, there (or its biggest
    // rooms, with nothing typed)
    function chooseDirectory(server) {
        directory = server
        rememberServer(server)
        searchLater.stop()
        search()
    }
    function take(room) {
        addressField.text = room.alias || room.room_id
        page.via = room.server ? [room.server] : []
        found = []
        look()
    }
    Timer { id: searchLater; interval: Tunables.typingDebounceMs; onTriggered: page.search() }

    readonly property bool known: preview.ok === true
    readonly property string rule: known ? preview.join_rule : ""
    readonly property string state_: !known ? "" : withdrawn && preview.state === "knocked" ? "" : preview.state

    function look() {
        var id = addressField.text.trim()
        if (id.length < Tunables.minJoinChars) return
        lookFirst = false
        address = id
        preview = ({})
        asked = false
        loading = true
        problem = ""
        notFound = false
        rustrx.command({ cmd: "room_preview", room_or_alias: id, via: via })
    }
    function join() {
        problem = ""
        notFound = false
        waiting = true
        rustrx.command({ cmd: "join_by_id_or_alias", room_or_alias: address, via: via })
    }
    function knock() {
        problem = ""
        notFound = false
        waiting = true
        rustrx.command({ cmd: "knock", room_or_alias: address, reason: reasonField.text.trim(), via: via })
    }
    function withdraw() {
        problem = ""
        waiting = true
        rustrx.command({ cmd: "knock_withdraw", room_id: knockRoom || preview.room_id })
    }

    Component.onCompleted: {
        if (address.length) { addressField.text = address; if (!lookFirst) look(); return }
        if (term.length && !isAddress(term)) addressField.text = term
        searchLater.stop()
        search()
    }

    Connections {
        target: rustrx
        onRoomPreview: {
            if (preview.room_or_alias !== page.address) return
            page.loading = false
            page.preview = preview
        }
        onJoined: {
            if (!page.waiting) return
            page.waiting = false
            if (rustrx.roomInfo(roomId).is_space || page.preview.is_space)
                pageStack.replace(Qt.resolvedUrl("SpacePage.qml"), { spaceId: roomId, spaceName: page.preview.name || "" })
            else
                pageStack.replace(Qt.resolvedUrl("RoomPage.qml"), { roomId: roomId, roomName: page.preview.name || "" })
        }
        onKnocked: { page.waiting = false; page.asked = true; page.withdrawn = false; page.knockRoom = roomId }
        onKnockWithdrawn: {
            if (roomId !== (page.knockRoom || page.preview.room_id)) return
            page.waiting = false
            page.asked = false
            page.withdrawn = true
        }
        onRoomSearchResults: {
            if (results.term !== page.searched || page.askedServers.indexOf(results.server || "") < 0) return
            page.searching = Math.max(0, page.searching - 1)
            var all = page.found.slice(), seen = {}
            for (var i = 0; i < all.length; i++) seen[all[i].room_id] = true
            for (var j = 0; j < results.rooms.length; j++) {
                var r = results.rooms[j]
                if (seen[r.room_id]) continue
                seen[r.room_id] = true
                r.server = results.server || ""
                all.push(r)
            }
            // the biggest first: the room one is looking for, most likely
            all.sort(function (a, b) { return (b.member_count || 0) - (a.member_count || 0) })
            page.found = all
        }
        onErrorOccurred: {
            if (cmd === "join_by_id_or_alias" || cmd === "knock" || cmd === "room_preview" || cmd === "knock_withdraw") {
                page.waiting = false
                page.loading = false
                // a private room's preview comes as ok: false, not as an error
                page.problem = page.problemText(cmd, message)
                page.notFound = page.isNotFound(message || "")
            }
            if (cmd === "search_rooms") {
                page.searching = Math.max(0, page.searching - 1)
                // the core says so only for a named server's directory
                if (page.directory.length) page.directoryFailed = true
            }
        }
    }

    Component {
        id: serverDialog
        Dialog {
            id: serverDialogPage
            readonly property string server: field.text.trim().toLowerCase()
            canAccept: page.isServerName(server)
            Column {
                width: parent.width
                // the name of the choice that opened it
                DialogHeader { title: qsTrId("rustrx-me-directory-other") }
                TextField {
                    id: field
                    width: parent.width
                    //% "Server, like example.org"
                    label: qsTrId("rustrx-la-directory-server")
                    placeholderText: label
                    inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText | Qt.ImhUrlCharactersOnly
                    focus: true
                    EnterKey.enabled: serverDialogPage.canAccept
                    EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                    EnterKey.onClicked: serverDialogPage.accept()
                }
            }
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
                //% "Join a space or room"
                title: qsTrId("rustrx-he-join")
            }

            TextField {
                id: addressField
                width: parent.width
                //% "Name or address, like #room:server"
                label: qsTrId("rustrx-la-join-name-or-address")
                placeholderText: label
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText | Qt.ImhUrlCharactersOnly
                EnterKey.iconSource: "image://theme/icon-m-search"
                EnterKey.enabled: text.trim().length >= Tunables.minSearchChars
                EnterKey.onClicked: {
                    if (page.isAddress(text.trim())) { page.via = []; page.look() }
                    else { searchLater.stop(); page.search() }
                }
                onTextChanged: {
                    if (page.isAddress(text.trim()) || text.trim() === page.address) return
                    page.preview = ({})
                    page.address = ""
                    page.problem = ""
                    page.notFound = false
                    page.looked = false
                    searchLater.restart()
                }
            }

            // where a name is searched: the own server's directory and
            // matrix.org's, either alone, another server typed before, or a
            // new one
            ChoiceBox {
                id: directoryBox
                visible: !page.known && !page.loading
                //: the public room directory a name is searched in
                //% "Directory"
                label: qsTrId("rustrx-la-join-directory")
                value: page.directory
                choices: {
                    var first = page.ownServer.length && page.ownServer !== Tunables.bigDirectoryServer
                    //: %1 the own homeserver, like tchncs.de; matrix.org's directory is searched too
                    //% "%1 and matrix.org"
                            ? qsTrId("rustrx-la-directory-own-and-big").arg(page.ownServer) : Tunables.bigDirectoryServer
                    var list = [{ value: "", text: first }]
                    if (page.ownServer.length && page.ownServer !== Tunables.bigDirectoryServer) {
                        list.push({ value: page.ownServer, text: page.ownServer })
                        list.push({ value: Tunables.bigDirectoryServer, text: Tunables.bigDirectoryServer })
                    }
                    for (var i = 0; i < page.otherServers.length; i++)
                        list.push({ value: page.otherServers[i], text: page.otherServers[i], holdable: true })
                    //: opens a field for the name of a server whose public directory is searched
                    //% "Other server"
                    list.push({ value: "*other*", text: qsTrId("rustrx-me-directory-other") })
                    return list
                }
                onChosen: {
                    if (value !== "*other*") { page.chooseDirectory(value); return }
                    var dialog = pageStack.push(serverDialog)
                    dialog.accepted.connect(function () {
                        page.chooseDirectory(dialog.server)
                        // the box off "Other server", also when the server was the one shown
                        directoryBox.revert()
                    })
                    dialog.rejected.connect(function () { directoryBox.revert() })
                }
                //: on a server typed in "Other server" before, held in the join page's directory box: forgets it, so the box no longer lists it; %1 the server, like example.org
                //% "Forget %1"
                holdAction: qsTrId("rustrx-me-directory-forget")
                onHeld: page.forgetServer(value)
            }

            // found by part of a name, until one is taken
            Repeater {
                model: page.known || page.loading ? [] : page.found
                BackgroundItem {
                    id: foundRow
                    width: column.width
                    height: Theme.itemSizeMedium
                    onClicked: page.take(modelData)
                    RowTexts {
                        x: Theme.horizontalPageMargin
                        width: parent.width - 2 * x
                        anchors.verticalCenter: parent.verticalCenter
                        highlighted: foundRow.highlighted
                        text: modelData.name || modelData.alias || modelData.room_id
                        // one "joined" for both search pages (two ids could be
                        // translated two ways, 0.8 audit)
                        description: (modelData.is_space ? qsTrId("rustrx-la-kind-space") : qsTrId("rustrx-la-kind-room"))
                                     + " · " + qsTrId("rustrx-la-n-members", modelData.member_count || 0)
                                     + (modelData.joined
                                        //% "joined"
                                        ? " · " + qsTrId("rustrx-la-joined") : "")
                                     + (modelData.alias ? " · " + modelData.alias : "")
                    }
                }
            }
            Note {
                kind: "status"
                visible: !page.known && !page.loading && page.looked && !page.directoryFailed && page.found.length === 0 && page.searching === 0
                         && !page.isAddress(addressField.text.trim())
                //% "Nothing found in the public directories. A private room needs its full address, like #room:server."
                text: qsTrId("rustrx-la-found-none")
            }
            Note {
                kind: "error"
                visible: !page.known && !page.loading && page.directoryFailed && page.found.length === 0 && page.searching === 0
                //: the public room directory of the server chosen on the join page could not be searched; %1 the server, like example.org
                //% "Could not search the directory of %1. Not every server shares its directory with other servers."
                text: qsTrId("rustrx-la-directory-failed").arg(page.directory)
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                running: page.loading || (page.searching > 0 && page.found.length === 0)
                visible: running
                size: BusyIndicatorSize.Medium
            }

            // what it is
            Row {
                visible: page.known
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                spacing: Theme.paddingLarge
                Rectangle {
                    width: Theme.iconSizeLarge
                    height: width
                    radius: width * app.avatarRadius
                    color: joinPicture.status === Image.Ready ? "transparent" : Theme.rgba(Theme.highlightBackgroundColor, Tunables.cardOpacity)
                    Image {
                        id: joinPicture
                        anchors.fill: parent
                        fillMode: Image.PreserveAspectCrop
                        // an invitation's picture only while they show (MSC4278)
                        source: page.preview.avatar_mxc && !(page.state_ === "invited" && !app.inviteAvatars) ? rustrx.emotePath(page.preview.avatar_mxc) : ""
                        // clip: true would cut a square
                        layer.enabled: app.avatarRadius > 0
                        layer.effect: RoundMask { radius: app.avatarRadius }
                    }
                }
                Column {
                    width: parent.width - Theme.iconSizeLarge - parent.spacing
                    Label {
                        width: parent.width
                        wrapMode: Text.Wrap
                        color: Theme.highlightColor
                        font.pixelSize: Theme.fontSizeLarge
                        text: page.preview.name || page.preview.alias || page.address
                    }
                    Label {
                        width: parent.width
                        wrapMode: Text.Wrap
                        font.pixelSize: Theme.fontSizeSmall
                        color: Theme.secondaryHighlightColor
                        text: (page.preview.is_space
                               //% "Space"
                               ? qsTrId("rustrx-la-kind-space")
                               //% "Room"
                               : qsTrId("rustrx-la-kind-room"))
                              //: %n members
                              //% "%n members"
                              + " · " + qsTrId("rustrx-la-n-members", page.preview.member_count || 0)
                              + " · " + app.joinRuleName(page.rule, "")
                    }
                }
            }

            Note {
                text: page.known ? (page.preview.topic || "") : ""
            }

            // the server would not tell (a private space): still try
            Note {
                kind: "status"
                visible: page.preview.ok === false
                //% "Could not load a preview. You can still try to join, or ask to join."
                text: qsTrId("rustrx-la-preview-failed")
            }

            // where we stand
            Note {
                visible: page.asked || page.state_ === "knocked" || page.state_ === "invited" || page.state_ === "joined" || page.state_ === "banned"
                text: page.asked || page.state_ === "knocked"
                      //% "You asked to join. You will get an invitation once they let you in."
                      ? qsTrId("rustrx-la-asked")
                      : page.state_ === "invited"
                      //% "You are invited: the invitation is with your rooms."
                      ? qsTrId("rustrx-la-preview-invited")
                      : page.state_ === "banned"
                      ? qsTrId("rustrx-la-preview-banned")
                      //% "You are in it already."
                      : qsTrId("rustrx-la-preview-joined")
            }

            // asking needs no more than a word, and may have one
            TextField {
                id: reasonField
                readonly property bool show: !page.asked && page.state_ !== "knocked" && page.state_ !== "joined"
                                             && page.state_ !== "invited" && page.state_ !== "banned"
                                             && (page.rule === "knock" || page.rule === "knock_restricted" || page.preview.ok === false)
                visible: show
                width: parent.width
                //% "Message (optional)"
                label: qsTrId("rustrx-la-knock-reason")
                placeholderText: label
            }

            // side by side while they fit, stacked when a translation is
            // too long (a Row ran off the page; 0.8 audit, one button rule).
            // Shown by the buttons' own wishes: a child's `visible` is false
            // while this row is hidden, so the row read from them never came
            // back once all were hidden (an address typed in, then a room
            // that only lets one ask)
            Item {
                visible: joinButton.wanted || knockButton.wanted || lookButton.wanted || withdrawButton.wanted
                width: parent.width
                height: buttons.height + 2 * Theme.paddingMedium
                ButtonLayout {
                    id: buttons
                    y: Theme.paddingMedium
                    width: parent.width
                    Button {
                        id: lookButton
                        readonly property bool wanted: page.lookFirst && page.address.length > 0
                        visible: wanted
                        //: join page opened by a link from another app: looks the room up at its server
                        //% "Look up"
                        text: qsTrId("rustrx-bt-look-up")
                        onClicked: page.look()
                    }
                    Button {
                        id: joinButton
                        readonly property bool wanted: page.address.length > 0 && !page.loading && !page.asked && page.state_ !== "banned"
                                 && page.state_ !== "knocked" && page.rule !== "knock" && page.rule !== "invite"
                                 && (page.known || page.preview.ok === false)
                        visible: wanted
                        enabled: !page.waiting
                        text: page.state_ === "joined" || page.state_ === "invited"
                              //% "Open"
                              ? qsTrId("rustrx-bt-open")
                              //% "Join"
                              : qsTrId("rustrx-bt-join")
                        onClicked: page.join()
                    }
                    Button {
                        id: knockButton
                        readonly property bool wanted: reasonField.show
                        visible: wanted
                        enabled: !page.waiting
                        //% "Ask to join"
                        text: qsTrId("rustrx-bt-knock")
                        onClicked: page.knock()
                    }
                    // one's own request to join, taken back
                    Button {
                        id: withdrawButton
                        readonly property bool wanted: (page.asked || page.state_ === "knocked") && (page.knockRoom.length > 0 || !!page.preview.room_id)
                        visible: wanted
                        enabled: !page.waiting
                        //: join page, after asking to join: takes the request back
                        //% "Withdraw request"
                        text: qsTrId("rustrx-bt-knock-withdraw")
                        onClicked: page.withdraw()
                    }
                }
            }

            Note {
                kind: "status"
                visible: page.known && page.rule === "invite" && page.state_ !== "joined" && page.state_ !== "invited"
                //% "Only invited people can join. Ask someone inside for an invitation."
                text: qsTrId("rustrx-la-preview-invite-only")
            }

            Note {
                kind: "error"
                text: page.problem
            }

            // no room has the address: its name may still find one
            PageButton {
                visible: page.notFound && page.address.replace(/^[#!@]/, "").split(":")[0].length >= Tunables.minSearchChars
                //% "Search for it"
                text: qsTrId("rustrx-bt-search-for-it")
                onClicked: page.searchName()
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                running: page.waiting
                visible: running
                size: BusyIndicatorSize.Small
            }
        }
    }
}
