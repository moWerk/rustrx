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
import Sailfish.Silica.private 1.0
import "../components"
import "../inbox.js" as Inbox

// Three panels, Rooms, People and Favs, in the tab view Jolla uses for Settings.
// Each panel is a list with its own pulley menu holding the one item,
// Settings. Invitations sit on top, without a section header: the inbox
// above the lists names them (0.9, the author's ask).
Page {
    id: page
    objectName: "main"

    function tabTitle(kind) {
        //% "Chats"
        if (kind === "all") return qsTrId("rustrx-he-chats")
        //% "Rooms"
        if (kind === "rooms") return qsTrId("rustrx-he-rooms")
        //% "People"
        if (kind === "people") return qsTrId("rustrx-he-people")
        //% "Spaces"
        if (kind === "spaces") return qsTrId("rustrx-he-spaces")
        //% "Favs"
        return qsTrId("rustrx-he-favs")
    }

    // debug: open this room when the page first becomes active, and go on to
    // its attached page when debugNavigate is "info" (unattended screenshots)
    DebugValue { id: debugOpenRoom; name: "debugOpenRoom"; defaultValue: "" }
    DebugValue { id: debugNavigate; name: "debugNavigate"; defaultValue: "" }
    DebugValue { id: debugMarkRead; name: "debugMarkRead"; defaultValue: "" }
    // the filter menu opened and closed from a shell, for looking at it
    // typing in the menu's search: the orders and switches fold away so the
    // field is the menu's top line and the keyboard leaves room for the
    // results (the author's wish); they come back when the field lets go
    property bool searching
    DebugValue { id: debugSortOpen; name: "debugSortOpen"; defaultValue: false; onValueChanged: page.sortOpen = value === true }
    DebugValue { id: debugAccountsOpen; name: "debugAccountsOpen"; defaultValue: false; onValueChanged: page.accountsOpen = value === true }
    DebugValue { id: debugInboxOpen; name: "debugInboxOpen"; defaultValue: false; onValueChanged: page.inboxOpen = value === true }
    property bool debugDone
    // the room list's picture rounding (Tunables.avatarRounding) for A/B
    // runs: "layer", "texture", "provider" or "off"
    DebugValue { id: debugAvatarRounding; name: "debugAvatarRounding"; defaultValue: "" }
    readonly property string avatarRounding: debugAvatarRounding.value.length ? debugAvatarRounding.value : Tunables.avatarRounding

    // measured once for every room row: the height of a preview line (to
    // centre the state icons on it)
    // (the font of a Label as the preview has it, family and all)
    Label { id: previewFont; visible: false; font.pixelSize: Theme.fontSizeSmall * Tunables.metaTextScale }
    FontMetrics { id: previewMetrics; font: previewFont.font }
    // what the models render the names with, one size for every list: the
    // emoji as high as RoomDelegate's name (its nameSize, through a Label's
    // font as the name has it). Set here once instead of from every row.
    Label { id: nameFont; visible: false; font.pixelSize: Theme.fontSizeMedium * Tunables.roomNameScale }
    Binding {
        target: rustrx.rooms
        property: "nameEmojiSize"
        value: Math.round(nameFont.font.pixelSize * Tunables.emojiScaleList)
    }
    // the delegates' preview lines (RoomDelegate's maximumLineCount)
    readonly property int previewLineCount: Math.max(1, Math.min(Tunables.previewLinesMax, app.previewLines))
    // the key may hold a room id or a room name; names are looked up in the list
    Instantiator {
        id: debugRooms
        model: debugOpenRoom.value.length || debugMarkRead.value.length ? rustrx.rooms : null
        delegate: QtObject { property string rid: model.room_id; property string rname: model.name }
    }
    function debugResolve(key) {
        if (key.charAt(0) === "!") return key
        for (var i = 0; i < debugRooms.count; i++)
            if (debugRooms.objectAt(i).rname === key) return debugRooms.objectAt(i).rid
        return ""
    }
    onStatusChanged: {
        // back on the lists: no chat to reopen at the next start
        if (status === PageStatus.Active) app.lastRoom = ""
        // a room (or another page) opened: the menu closes, and a search
        // that was not kept goes with it
        if (status === PageStatus.Deactivating) {
            dropLooseFilter()
            sortOpen = false
            accountsOpen = false
            inboxOpen = false
        }
        if (debugOpenRoom.value.length || debugMarkRead.value.length || debugNavigate.value.length) debugTimer.start()
    }
    Timer { id: debugTimer; interval: 0; onTriggered: page.debugTry() }
    // after the room has attached its page
    Timer { id: debugForward; interval: 300; onTriggered: { pageStack.navigateForward(); debugNav.target = null } }
    function debugTry() {
        if (status !== PageStatus.Active || debugDone) return
        // "page:KeysPage" pushes that page from here
        if (debugNavigate.value.indexOf("page:") === 0 && !debugOpenRoom.value.length) {
            debugDone = true
            pageStack.push(Qt.resolvedUrl(debugNavigate.value.slice(5) + ".qml"))
            return
        }
        if (debugMarkRead.value.length) {
            var mid = debugResolve(debugMarkRead.value)
            if (mid.length) { debugDone = true; rustrx.command({ cmd: "mark_read", room_id: mid }) }
            return
        }
        if (!debugOpenRoom.value.length) return
        var id = debugResolve(debugOpenRoom.value)
        if (!id.length) return   // rooms not in yet; the next activation tries again
        debugDone = true
        var room = pageStack.push(Qt.resolvedUrl("RoomPage.qml"), { roomId: id, roomName: rustrx.roomInfo(id).name || "" })
        if (debugNavigate.value === "info") debugNav.target = room
    }
    // rooms arriving after the page is active
    Connections {
        target: rustrx.rooms
        onCountChanged: if (debugOpenRoom.value.length || debugMarkRead.value.length) debugTimer.start()
    }
    Connections {
        id: debugNav
        target: null
        onStatusChanged: if (target.status === PageStatus.Active) debugForward.start()
    }

    // the tab with this kind ("rooms", "people", "favs", "all"), or the first
    function tabIndex(kind) {
        for (var i = 0; i < tabModel.count; i++)
            if (tabModel.get(i).kind === kind) return i
        return 0
    }
    // an invitation's list: people for a direct chat, else rooms (or the one list)
    function showTab(i) { tabs.currentIndex = tabIndex(i === 1 ? "people" : "rooms") }

    // the tabs as the two settings say: rooms and people apart or as one
    // list ("Chats"), favourites as a tab of their own or not
    function buildTabs() {
        // read before the list changes: changing it moves the current tab,
        // which would store another one
        var wanted = app.settings.lastTabKind
        var kinds = app.separateLists ? ["rooms", "people"] : ["all"]
        if (app.separateFavs) kinds.push("favs")
        if (app.separateSpaces) kinds.push("spaces")
        var same = tabModel.count === kinds.length
        for (var i = 0; same && i < kinds.length; i++) same = tabModel.get(i).kind === kinds[i]
        if (!same) {
            tabModel.clear()
            for (var j = 0; j < kinds.length; j++) tabModel.append({ kind: kinds[j] })
        }
        tabs.currentIndex = tabIndex(wanted)
        // the index may not have moved (the first tab): say which it is
        if (tabs.currentIndex >= 0 && tabs.currentIndex < tabModel.count)
            rustrx.currentTab = tabModel.get(tabs.currentIndex).kind
        app.settings.lastTabKind = wanted
    }
    Connections {
        target: app
        onSeparateListsChanged: page.buildTabs()
        onSeparateFavsChanged: page.buildTabs()
        onSeparateSpacesChanged: page.buildTabs()
    }
    Component.onCompleted: { buildTabs(); rustrx.perf("mainpage") }

    // the filter menu under the tabs; it closes whenever this page is left
    property bool sortOpen
    // the accounts under the tabs, opened by the account button
    property bool accountsOpen
    // the inbox's items under its row, opened by the row (0.9)
    property bool inboxOpen
    onSortOpenChanged: { if (sortOpen) { accountsOpen = false; inboxOpen = false } updateMenu() }
    onAccountsOpenChanged: { if (accountsOpen) { sortOpen = false; inboxOpen = false } updateMenu() }
    onInboxOpenChanged: { if (inboxOpen) { sortOpen = false; accountsOpen = false } updateMenu() }
    // The menu whose rows exist ("sort", "accounts", "inbox" or ""), and
    // how far it is out from under the tabs (0 to 1); the inbox's comes
    // out from under its row. Its rows are made while it is still hidden
    // above that lower edge, then it slides down; closing slides it back
    // up first and drops the rows after. From one menu to the other: the
    // first goes up, then the other comes down.
    property string shownMenu
    property real menuDrop
    function updateMenu() {
        var wanted = sortOpen ? "sort" : accountsOpen ? "accounts" : inboxOpen ? "inbox" : ""
        if (wanted !== shownMenu && shownMenu !== "") { slideMenu(0); return }
        if (wanted === "") return
        shownMenu = wanted
        slideMenu(1)
    }
    function slideMenu(to) {
        menuSlide.stop()
        menuSlide.to = to
        // the same pace for a part of the way (after a swipe, or turned back)
        var ms = Math.round(Tunables.menuSlideMs * Math.abs(to - menuDrop))
        if (ms <= 0) { menuDrop = to; menuSlid(); return }
        menuSlide.duration = ms
        menuSlide.start()
    }
    // all the way up: the rows go, and the other menu may come
    function menuSlid() {
        if (menuSlide.to !== 0 || menuDrop !== 0 || shownMenu === "") return
        shownMenu = ""
        updateMenu()
    }
    NumberAnimation {
        id: menuSlide
        target: page
        property: "menuDrop"
        easing.type: Easing.OutQuad
        onStopped: page.menuSlid()
    }
    // a swipe up on an open menu: as its button closes it
    function closeMenus() {
        if (sortOpen) dropLooseFilter()
        sortOpen = false
        accountsOpen = false
        inboxOpen = false
        // already on its way up (by its button): on from where the finger left it
        updateMenu()
    }
    // the shown account's line in rustrx.accounts (none while it logs in)
    readonly property var shownAccount: {
        var all = rustrx.accounts
        for (var i = 0; i < all.length; i++) if (all[i].shown) return all[i]
        return ({})
    }

    // The inbox (0.9, the author's spec): what waits for the user
    // personally, unread mentions, invitations and requests to join
    // (RoomLists::inbox), all accounts' in the merged view. A row under the
    // tabs while it holds anything; a tap rolls its items out below it.
    // Our live location shares come first, in every view (the author's
    // spec of 12-05): the running one and those an earlier run left live
    readonly property var liveItems: Inbox.liveItems(app.liveShare.sharing ? { account: app.liveShare.account, room_id: app.liveShare.roomId, until: app.liveShare.until } : null,
                                                     app.liveShare.leftovers, app.now)
    readonly property var inboxItems: Inbox.withLive(Inbox.shownItems(rustrx.mergedView ? rustrx.allInbox : rustrx.inbox, app.inboxMentions), liveItems)
    // emptied while open (read elsewhere): the menu goes with its row
    onInboxItemsChanged: if (!Inbox.shown(inboxItems)) inboxOpen = false
    // the inbox's menu shows this many rows, then scrolls
    readonly property int inboxRowsMax: 6
    function inboxIcon(kind) {
        return kind === "mention" ? "icon-m-chat" : kind === "invite" ? "icon-m-mail" : "icon-m-person"
    }
    // an item's first line: who, and where
    function inboxTitle(item) {
        if (item.kind === "live")
            return item.leftover
                   //: the inbox: a live location share an earlier run of Rustrx left on (a crash); its room's banner stops it
                   //% "Live location left on"
                   ? qsTrId("rustrx-la-inbox-live-left")
                   //: the inbox: our live location share is running
                   //% "Sharing your live location"
                   : qsTrId("rustrx-la-inbox-live")
        if (item.kind === "mention")
            //: the inbox: someone mentioned the user in a room; %1 who, %2 the room
            //% "%1 in %2"
            return item.is_dm ? item.name : qsTrId("rustrx-la-inbox-mention-in").arg(item.name).arg(item.room_name)
        if (item.kind === "invite")
            return item.name.length
                   //: the inbox: an invitation to a room or chat; %1 who sent it
                   //% "Invitation from %1"
                   ? qsTrId("rustrx-la-inbox-invite-from").arg(item.name)
                   //: the inbox: an invitation to a room or chat, its sender not known
                   //% "Invitation"
                   : qsTrId("rustrx-la-inbox-invite")
        //: the inbox: someone asks to join a room the user moderates; %1 who
        //% "%1 asks to join"
        return qsTrId("rustrx-la-inbox-knock-from").arg(item.name)
    }
    // its second line: the mention's text, else the room
    function inboxDetail(item) {
        if (item.kind === "live")
            //: the inbox, under "Sharing your live location": %1 the room, %2 the time the share ends, e.g. 14:30
            //% "in %1 until %2"
            return qsTrId("rustrx-la-inbox-live-where").arg(rustrx.roomInfoIn(item.account, item.room_id).name || "")
                       .arg(Format.formatDate(new Date(item.until), Formatter.TimeValue))
        if (item.kind === "invite" && item.reason)
            //: the inbox, under an invitation: %1 the room, %2 the reason its sender gave
            //% "%1: “%2”"
            return qsTrId("rustrx-la-inbox-invite-reason").arg(item.room_name).arg(item.reason)
        return item.kind === "mention" ? item.preview : item.room_name
    }
    // a tap: the mention's message in its room, the invitation in its list,
    // the requests on their page; a mention leaves the inbox as it is tapped
    // a mention read: our receipt (and read marker) on its message, as
    // the room list's Mark as read but up to the mention only (never past
    // messages not seen), then it leaves the inbox (0.9.2, the author's A6)
    function markInboxRead(item) {
        var account = item.account !== undefined ? item.account : -1
        app.markRead(item.room_id, true, item.event_id, account >= 0 ? account : undefined)
        rustrx.dismissInbox(account, item.event_id)
    }
    function openInboxItem(item) {
        var account = item.account !== undefined ? item.account : -1
        var kind = item.kind, room = item.room_id, event = item.event_id
        // opened: read as well (A6)
        if (kind === "mention") markInboxRead(item)
        inboxOpen = false
        if (kind === "live") app.openIn(account, room)
        else if (kind === "knock") pageStack.push(Qt.resolvedUrl("KnockPage.qml"))
        else if (kind === "invite") app.openIn(account, room)
        else app.showEvent(account, room, event)
    }

    // The open menus' pane (filter, accounts, inbox), nearly opaque and
    // near the ambience: Silica's context menu tint (highlightBackgroundColor
    // at highlightBackgroundOpacity) over the ambience's own ground, its
    // dimmer colour on a dark ambience, its overlay background (near white)
    // on a light one (the author's pick, 12-04)
    readonly property color menuPaneColor: Theme.rgba(Qt.tint(Theme.colorScheme === Theme.DarkOnLight
                                                              ? Theme.overlayBackgroundColor : Theme.highlightDimmerColor,
                                                              Theme.rgba(Theme.highlightBackgroundColor, Theme.highlightBackgroundOpacity)),
                                                      Tunables.menuPaneOpacity)

    // the room search of the filter menu (see the search row there)
    property string filterText
    property bool filterLocked
    onFilterTextChanged: rustrx.roomFilter = filterText.trim().length >= Tunables.minSearchChars ? filterText : ""
    function lockFilter() {
        if (filterText.trim().length < Tunables.minSearchChars) return
        filterLocked = true
        Qt.inputMethod.hide()
        focus = true
    }
    function clearFilter() {
        filterLocked = false
        filterText = ""
    }
    // a search that was not kept goes with the menu or when a room opens
    function dropLooseFilter() { if (!filterLocked) filterText = "" }

    // the app opens on the tab it was left on (app.settings.lastTabKind):
    // the kind of tab ("rooms", "people", "favs", "all"), not its place: the
    // places change with the settings

    TabView {
        id: tabs
        anchors.fill: parent
        model: tabModel
        currentIndex: 0
        onCurrentIndexChanged: {
            if (currentIndex < 0 || currentIndex >= tabModel.count) return
            app.settings.lastTabKind = tabModel.get(currentIndex).kind
            // the filter menu shows and changes this tab's order and switches
            rustrx.currentTab = tabModel.get(currentIndex).kind
        }

        // the tabs, and at their right a filter icon that opens the sort
        // order below them
        header: Item {
            width: parent ? parent.width : page.width
            // as tall as the tab bar and the inbox's row: the open menus hang
            // below them over the rooms instead of pushing them down (the
            // header's height is what the TabView keeps free above the
            // lists); the inbox's row pushes them down while it is there
            height: tabBar.height + inboxRow.height

            Item {
                width: parent.width
                height: tabBar.height
                // the tabs centred on the whole page, as Silica centres them;
                // the filter icon lies over its right edge (and gets its taps,
                // being declared after the bar)
                TabBar {
                    id: tabBar
                    width: parent.width
                    model: tabModel
                    delegate: TabButton {
                        title: tabTitle(model.kind)
                        // four tabs and the filter icon in one row: a size
                        // smaller, so narrow phones fit them
                        titleFontSize: tabModel.count >= Tunables.crowdedTabCount ? Math.round(Theme.fontSizeMedium * Tunables.crowdedTabScale) : Theme.fontSizeLarge
                    }
                }
                // at the left, mirroring the filter icon: the shown account's
                // picture, a fifth larger than the icon; a dot while another
                // account has unread chats
                MouseArea {
                    id: accountButton
                    // the whole height of the tab row, so a tap above or below
                    // the picture or icon opens its menu, not the tab beside it
                    anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
                    width: Theme.itemSizeSmall
                    // one account: nothing to switch to, so straight to its
                    // settings (the author's wish); several: the list
                    onClicked: {
                        if (rustrx.accounts.length > 1) page.accountsOpen = !page.accountsOpen
                        else pageStack.push(Qt.resolvedUrl("SettingsPage.qml"), { startTab: "account" })
                    }
                    OwnAvatar {
                        id: accountAvatar
                        // where it stood: centred on the tabs' row, below the bar's
                        // top margin for a camera cutout (Jolla Phone 2026)
                        anchors { centerIn: parent; verticalCenterOffset: tabBar.topMargin / 2 }
                        width: Math.round(Theme.iconSizeSmall * 1.2 * filterButton.scale_)
                        height: width
                        path: page.shownAccount.avatar || ""
                        version: page.shownAccount.avatar_v || 0
                        name: page.shownAccount.name || ""
                        letterSize: Math.round(Theme.fontSizeExtraSmall * 1.2 * filterButton.scale_)
                        opacity: accountButton.pressed || page.accountsOpen ? Theme.opacityHigh : 1
                    }
                    // not connected (after a grace, so a short drop does not
                    // flicker): a small sync mark at the picture's lower
                    // right; the list itself would just stop changing (0.8
                    // audit). Connecting at the start ("idle") is no news.
                    readonly property bool offline: rustrx.loggedIn && rustrx.syncState !== "running" && rustrx.syncState !== "idle"
                    property bool showOffline
                    onOfflineChanged: if (offline) offlineGrace.restart(); else { offlineGrace.stop(); showOffline = false }
                    Component.onCompleted: if (offline) offlineGrace.start()
                    Timer {
                        id: offlineGrace
                        interval: Tunables.offlineMarkDelayMs
                        onTriggered: accountButton.showOffline = accountButton.offline
                    }
                    Rectangle {
                        visible: accountButton.showOffline
                        anchors { right: accountAvatar.right; bottom: accountAvatar.bottom; margins: -width / 4 }
                        width: Math.round(accountAvatar.width * 0.6)
                        height: width
                        radius: width / 2
                        // a backing so the mark reads on any picture
                        color: Theme.highlightDimmerColor
                        Image {
                            anchors.centerIn: parent
                            source: "image://theme/icon-s-sync?" + Theme.highlightColor
                            sourceSize.width: Math.round(parent.width * 0.85)
                            sourceSize.height: Math.round(parent.width * 0.85)
                        }
                    }
                    Rectangle {
                        // not in the merged view: every account's chats are in the list
                        visible: rustrx.otherUnread > 0 && !rustrx.mergedView
                        anchors { right: accountAvatar.right; top: accountAvatar.top; margins: -width / 3 }
                        width: Theme.paddingMedium
                        height: width
                        radius: width / 2
                        color: Theme.highlightColor
                    }
                }
                MouseArea {
                    id: filterButton
                    // centred on the tabs' row: the bar adds a top margin for a
                    // camera cutout (Jolla Phone 2026) above it
                    // the whole height of the tab row, so a tap above or below
                    // the picture or icon opens its menu, not the tab beside it
                    anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
                    width: Theme.itemSizeSmall
                    onClicked: {
                        if (page.sortOpen) page.dropLooseFilter()
                        page.sortOpen = !page.sortOpen
                    }
                    // three bars, each narrower than the one above; with four tabs
                    // as much smaller as their titles are
                    readonly property real scale_: tabModel.count >= Tunables.crowdedTabCount ? Math.round(Theme.fontSizeMedium * Tunables.crowdedTabScale) / Theme.fontSizeLarge : 1
                    Column {
                        id: filterBars
                        anchors { centerIn: parent; verticalCenterOffset: tabBar.topMargin / 2 }
                        // half again as tall and wide as at first, the bars as thin
                        spacing: Math.round(Theme.paddingSmall * 1.1 * filterButton.scale_)
                        // blinks while the menu is out, a hint that a tap here closes
                        // it (the author's wish, 11-16); only while it is seen
                        SequentialAnimation on opacity {
                            running: page.sortOpen && page.status === PageStatus.Active && Qt.application.active
                            loops: Animation.Infinite
                            NumberAnimation { to: Tunables.filterBlinkLow; duration: Tunables.filterBlinkMs; easing.type: Easing.InOutSine }
                            NumberAnimation { to: 1; duration: Tunables.filterBlinkMs; easing.type: Easing.InOutSine }
                            onRunningChanged: if (!running) filterBars.opacity = 1
                        }
                        Repeater {
                            model: 3
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: Theme.iconSizeExtraSmall * 1.5 * filterButton.scale_ * (1 - index / 3)
                                height: Math.max(2, Math.round(Theme.paddingSmall / 2))
                                radius: height / 2
                                color: filterButton.pressed || page.sortOpen
                                       ? Theme.highlightColor
                                       : rustrx.sortOrder !== "activity" || page.filterLocked || rustrx.hideMuted
                                         || rustrx.spaceFilter.length > 0 || rustrx.tagFilter.length > 0
                                         || rustrx.unreadOnly || rustrx.mentionsOnly
                                         || rustrx.invitesOnly || rustrx.lowOnly ? Theme.secondaryHighlightColor
                                                                          : Theme.secondaryColor
                            }
                        }
                    }
                }
            }

            // The inbox's row, directly under the tabs, only while it holds
            // something (mentions only while "Mentions in the inbox" is on in
            // Settings > App > Room / Channel list; invitations and requests always):
            // set off from the left-aligned rooms by standing at the right,
            // the yellow of the favourite stars on a bell whose centre is
            // the filter icon's, the count of each kind right-aligned before
            // it. A tap rolls the items out below it.
            BackgroundItem {
                id: inboxRow
                y: tabBar.height
                width: parent.width
                // the smallest item height: slim for its one line (the author, 12-04)
                height: Inbox.rowHeight(page.inboxItems, Theme.itemSizeExtraSmall)
                visible: height > 0
                onClicked: page.inboxOpen = !page.inboxOpen
                readonly property var counts: Inbox.counts(page.inboxItems)
                readonly property var texts: Inbox.parts(counts, {
                    //: the inbox's row: unread mentions of the user
                    //% "%n mentions"
                    mention: qsTrId("rustrx-la-inbox-mentions", counts.mention),
                    //: the inbox's row: invitations to rooms and chats
                    //% "%n invitations"
                    invite: qsTrId("rustrx-la-inbox-invites", counts.invite),
                    //: the inbox's row: requests to join rooms the user moderates
                    //% "%n requests to join"
                    knock: qsTrId("rustrx-la-inbox-knocks", counts.knock)
                })
                // the shown account's colour, the room rows' bar
                Rectangle {
                    visible: rustrx.colourAccounts && rustrx.accounts.length > 1
                    width: Math.round(Theme.paddingSmall * 0.75)
                    height: parent.height
                    color: app.accountColour(rustrx.accountKey)
                }
                // as wide as the filter button and at the same place: the
                // bell's centre under the filter icon's
                Item {
                    id: inboxBell
                    anchors.right: parent.right
                    width: Theme.itemSizeSmall
                    height: parent.height
                    // a filled bell (the author's ask): the theme has only an
                    // outlined upright one (icon-m-browser-notifications), so its
                    // outline comes filled with the app (components/inbox-bell.svg,
                    // the favourite stars' yellow), a tenth larger than the
                    // account button's picture; it does not dim while the menu
                    // is out
                    Image {
                        id: bellImage
                        anchors.centerIn: parent
                        source: "../components/inbox-bell.svg"
                        // both sides from one number: a side read from the
                        // other (sourceSize is one value) was a binding loop
                        readonly property int side: Math.round(Theme.iconSizeSmall * 1.2 * filterButton.scale_ * 1.1)
                        sourceSize.width: side
                        sourceSize.height: side
                    }
                    // monochrome (0.9.3 I3): the bell's shape drawn over it in
                    // the highlight colour (LivePin's tint); clear otherwise,
                    // so nothing ever hides the bell itself
                    ShaderEffect {
                        anchors.fill: bellImage
                        property variant source: bellImage
                        property color tint: app.monochrome ? Theme.highlightColor : "transparent"
                        fragmentShader: "
                            varying highp vec2 qt_TexCoord0;
                            uniform sampler2D source;
                            uniform lowp vec4 tint;
                            uniform lowp float qt_Opacity;
                            void main() {
                                lowp float a = texture2D(source, qt_TexCoord0).a * tint.a * qt_Opacity;
                                gl_FragColor = vec4(tint.rgb * a, a);
                            }"
                    }
                }
                // while a live location share of ours runs (or one an earlier
                // run left on): the location marker at the left, its centre
                // under the account button's picture, in a box as wide as the
                // bell's; it blinks as the filter icon does while its menu is
                // out (the author's spec of 12-05). With only a share the row
                // holds the bell and the marker, nothing else.
                Item {
                    id: liveMarker
                    anchors.left: parent.left
                    width: Theme.itemSizeSmall
                    height: parent.height
                    visible: Inbox.hasLive(page.inboxItems)
                    LivePin {
                        id: liveMarkerImage
                        anchors.centerIn: parent
                        size: bellImage.sourceSize.width
                        color: Theme.highlightColor
                        SequentialAnimation on opacity {
                            running: liveMarker.visible && page.status === PageStatus.Active && Qt.application.active
                            loops: Animation.Infinite
                            NumberAnimation { to: Tunables.filterBlinkLow; duration: Tunables.filterBlinkMs; easing.type: Easing.InOutSine }
                            NumberAnimation { to: 1; duration: Tunables.filterBlinkMs; easing.type: Easing.InOutSine }
                            onRunningChanged: if (!running) liveMarkerImage.opacity = 1
                        }
                    }
                }
                // the kinds on one line, right-aligned against the bell
                Label {
                    anchors { left: liveMarker.visible ? liveMarker.right : parent.left; leftMargin: liveMarker.visible ? 0 : Theme.horizontalPageMargin
                              right: inboxBell.left; verticalCenter: parent.verticalCenter }
                    horizontalAlignment: Text.AlignRight
                    truncationMode: TruncationMode.Fade
                    font.pixelSize: Theme.fontSizeSmall
                    color: Theme.highlightColor
                    text: inboxRow.texts.join(", ")
                }
            }

            // the open menus lie over the first rooms: a pane of the
            // ambience's dimmer colour, see-through a little, so the rooms
            // behind still show (the author's wish: glass, or 90 %). They come
            // out from under the tabs: nothing shows above the bar's lower edge
            Item {
                y: tabBar.height + (page.shownMenu === "inbox" ? inboxRow.height : 0)
                width: parent.width
                height: page.height
                clip: true
                visible: page.shownMenu !== ""
                // a swipe up takes the menu along with the finger, then the
                // rest of the way up. The inbox's shows inboxRowsMax rows and
                // scrolls the rest; a swipe up past its end closes it.
                PullAway {
                    id: menuPull
                    width: parent.width
                    height: page.shownMenu === "inbox" ? Math.min(menuColumn.height, page.inboxRowsMax * Theme.itemSizeMedium) : menuColumn.height
                    contentHeight: menuColumn.height
                    y: -(1 - page.menuDrop) * height
                    onPulledAway: { page.menuDrop = Math.max(0, page.menuDrop - share); page.closeMenus() }
                    // each menu opens at its top
                    Connections {
                        target: page
                        onShownMenuChanged: menuPull.contentY = 0
                    }
                    VerticalScrollDecorator { z: 1 }
                    // a tap between the menu's rows stays on the pane, not on a
                    // room behind it (the Flickable takes it); the pane reaches
                    // up too, for a pull down, and ends with the last row
                    Rectangle {
                        y: -menuPull.height
                        width: menuPull.width
                        height: menuPull.height + menuColumn.height
                        color: page.menuPaneColor
                    }
                    Column {
                        id: menuColumn
                        width: parent.width

                        // the inbox's items, newest first: right-aligned as the
                        // filter menu's items (the author, 12-04), the icon for
                        // the kind under the row's bell, who and where, and the
                        // mention's text or the room; the filter menu's font and
                        // icon size
                        Repeater {
                            model: page.shownMenu === "inbox" ? page.inboxItems : []
                            // a mention's long press: "Mark as read" (0.9.2, the
                            // author's A6), Silica's context menu under the row
                            ListItem {
                                id: inboxItemRow
                                width: page.width
                                contentHeight: Theme.itemSizeMedium
                                onClicked: page.openInboxItem(modelData)
                                menu: modelData.kind === "mention" ? inboxMentionMenu : null
                                Component {
                                    id: inboxMentionMenu
                                    ContextMenu {
                                        MenuItem {
                                            text: qsTrId("rustrx-me-mark-read")
                                            onClicked: {
                                                var item = modelData
                                                page.markInboxRead(item)
                                            }
                                        }
                                    }
                                }
                                // the item's account, the room rows' bar (merged view)
                                Rectangle {
                                    visible: app.accountChips && modelData.account !== undefined
                                    width: Math.round(Theme.paddingSmall * 0.75)
                                    height: parent.height
                                    color: app.accountColour(modelData.account)
                                }
                                // live location: the filled pin, in the highlight colour
                                LivePin {
                                    visible: modelData.kind === "live"
                                    x: parent.width - Theme.itemSizeSmall + Math.round((Theme.itemSizeSmall - width) / 2)
                                    anchors.verticalCenter: parent.verticalCenter
                                    size: Theme.iconSizeSmall
                                    color: Theme.highlightColor
                                }
                                Image {
                                    id: kindIcon
                                    visible: modelData.kind !== "live"
                                    x: parent.width - Theme.itemSizeSmall + Math.round((Theme.itemSizeSmall - width) / 2)
                                    anchors.verticalCenter: parent.verticalCenter
                                    source: modelData.kind === "live" ? "" : "image://theme/" + page.inboxIcon(modelData.kind) + "?"
                                            + (inboxItemRow.highlighted ? Theme.highlightColor : Theme.secondaryColor)
                                    sourceSize.width: Theme.iconSizeSmall
                                    sourceSize.height: Theme.iconSizeSmall
                                }
                                Column {
                                    anchors { left: parent.left; leftMargin: Theme.horizontalPageMargin; right: parent.right; rightMargin: Theme.itemSizeSmall; verticalCenter: parent.verticalCenter }
                                    Label {
                                        width: parent.width
                                        horizontalAlignment: Text.AlignRight
                                        truncationMode: TruncationMode.Fade
                                        // names and texts from others: never rich text
                                        textFormat: Text.PlainText
                                        text: page.inboxTitle(modelData)
                                        font.pixelSize: Theme.fontSizeSmall
                                        color: inboxItemRow.highlighted ? Theme.highlightColor : Theme.primaryColor
                                    }
                                    Label {
                                        width: parent.width
                                        visible: text.length > 0
                                        horizontalAlignment: Text.AlignRight
                                        truncationMode: TruncationMode.Fade
                                        maximumLineCount: 1
                                        textFormat: Text.PlainText
                                        text: page.inboxDetail(modelData)
                                        font.pixelSize: Theme.fontSizeSmall
                                        color: inboxItemRow.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                                    }
                                }
                            }
                        }

                        // the accounts: a tap shows one. Logging in to one more is the
                        // Account page's pulley only: a line for it here was tapped by
                        // mistake for an account (the author's find)
                        Repeater {
                            model: page.shownMenu === "accounts" ? rustrx.accounts : []
                            BackgroundItem {
                                id: accountRow
                                width: page.width
                                // a picture and two lines: a full row's height (the
                                // author found the list cramped)
                                height: Theme.itemSizeMedium
                                onClicked: {
                                    // the switch first: closing empties the model (once
                                    // slid up), which destroys this row, and with it the
                                    // context the rest of this handler would look names up in
                                    // ("app is not defined" on the phone)
                                    app.showAccount(modelData.key)
                                    page.accountsOpen = false
                                }
                                OwnAvatar {
                                    id: rowAvatar
                                    anchors { left: parent.left; leftMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                                    width: Theme.iconSizeMedium
                                    height: width
                                    path: modelData.avatar || ""
                                    version: modelData.avatar_v || 0
                                    name: modelData.name || ""
                                    userId: modelData.user_id
                                    letterSize: Theme.fontSizeSmall
                                }
                                // the account's colour, as its rooms have it in the merged view
                                AccountChip {
                                    visible: app.accountChips
                                    width: Math.round(rowAvatar.width * 0.34)
                                    height: width
                                    x: rowAvatar.x + rowAvatar.width - width * 0.75
                                    y: rowAvatar.y + rowAvatar.height - height * 0.75
                                    colour: app.accountColour(modelData.key)
                                }
                                // the list rows' recipe: paddingLarge after the picture (0.8 audit)
                                RowTexts {
                                    anchors { left: rowAvatar.right; leftMargin: Theme.paddingLarge; right: unreadLabel.left; rightMargin: Theme.paddingMedium; verticalCenter: parent.verticalCenter }
                                    highlighted: accountRow.highlighted
                                    accent: modelData.shown === true
                                    text: modelData.name || modelData.user_id
                                    description: modelData.logged_in ? modelData.user_id
                                                                     //: an account whose session the server ended
                                                                     //% "Logged out. Tap to log in again."
                                                                     : qsTrId("rustrx-la-account-logged-out")
                                }
                                Label {
                                    id: unreadLabel
                                    anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                                    visible: modelData.unread > 0
                                    text: modelData.unread
                                    font.pixelSize: Theme.fontSizeSmall
                                    color: Theme.highlightColor
                                }
                            }
                        }
                        // room below the last account before the line
                        Item {
                            visible: page.shownMenu === "accounts"
                            width: 1
                            height: Theme.paddingLarge
                        }
                        Separator {
                            visible: page.shownMenu === "accounts"
                            x: Theme.horizontalPageMargin
                            width: page.width - 2 * x
                            color: Theme.secondaryColor
                            horizontalAlignment: Qt.AlignLeft
                        }

                        // one of three orders (a radio: the current one filled), then two
                        // switches that combine with any order; the menu stays open, a
                        // tap on the filter icon closes it
                        Repeater {
                            model: page.shownMenu === "sort" && !page.searching ? [
                                //: room list order
                                //% "By activity"
                                { key: "activity", text: qsTrId("rustrx-me-sort-activity") },
                                //% "Unread first"
                                { key: "unread", text: qsTrId("rustrx-me-sort-unread") },
                                //% "Alphabetical"
                                { key: "name", text: qsTrId("rustrx-me-sort-name") }
                            ] : []
                            BackgroundItem {
                                id: orderRow
                                readonly property bool chosen: rustrx.sortOrder === modelData.key
                                width: page.width
                                height: Theme.itemSizeSmall
                                onClicked: rustrx.sortOrder = modelData.key
                                Label {
                                    anchors { right: radio.left; rightMargin: Theme.paddingMedium; verticalCenter: parent.verticalCenter }
                                    text: modelData.text
                                    font.pixelSize: Theme.fontSizeSmall
                                    color: orderRow.chosen || orderRow.highlighted ? Theme.highlightColor : Theme.primaryColor
                                }
                                // Silica's radio look: a dot in a ring, lit when chosen
                                Image {
                                    id: radio
                                    anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                                    source: "image://theme/icon-m-dot?" + (orderRow.chosen ? Theme.highlightColor : Theme.secondaryColor)
                                    sourceSize.width: Theme.iconSizeSmall
                                    sourceSize.height: Theme.iconSizeSmall
                                    opacity: orderRow.chosen ? 1.0 : Theme.opacityLow
                                }
                            }
                        }
                        Separator {
                            visible: page.shownMenu === "sort" && !page.searching
                            x: Theme.horizontalPageMargin
                            width: page.width - 2 * x
                            color: Theme.secondaryColor
                            horizontalAlignment: Qt.AlignRight
                        }
                        Repeater {
                            model: page.shownMenu === "sort" && !page.searching ? [
                                //: room list option, with any order
                                //% "Favs on top"
                                { key: "favsOnTop", text: qsTrId("rustrx-me-sort-favs-on-top") },
                                //% "Low priority at the bottom"
                                { key: "lowLast", text: qsTrId("rustrx-me-sort-low-last") },
                                //% "Hide muted"
                                { key: "hideMuted", text: qsTrId("rustrx-me-sort-hide-muted") },
                                //: room list filter: only rooms and chats with unread messages
                                //% "Unread"
                                { key: "unreadOnly", text: qsTrId("rustrx-me-filter-unread") },
                                //: room list filter: only rooms and chats where someone mentioned you
                                //% "Mentions"
                                { key: "mentionsOnly", text: qsTrId("rustrx-me-filter-mentions") },
                                //: room list filter: only the invitations
                                //% "Invites"
                                { key: "invitesOnly", text: qsTrId("rustrx-me-filter-invites") },
                                //: room list filter: only the rooms and chats marked low priority (invitations still show)
                                //% "Low priority"
                                { key: "lowOnly", text: qsTrId("rustrx-me-filter-low") }
                            ] : []
                            BackgroundItem {
                                id: optionRow
                                readonly property bool on: rustrx[modelData.key] === true
                                width: page.width
                                height: Theme.itemSizeSmall
                                onClicked: rustrx[modelData.key] = !on
                                Label {
                                    anchors { right: box.left; rightMargin: Theme.paddingMedium; verticalCenter: parent.verticalCenter }
                                    text: modelData.text
                                    font.pixelSize: Theme.fontSizeSmall
                                    color: optionRow.on || optionRow.highlighted ? Theme.highlightColor : Theme.primaryColor
                                }
                                // on or off: Silica's check in a circle (as at the search),
                                // lit while on
                                Image {
                                    id: box
                                    anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                                    source: "image://theme/icon-m-acknowledge?" + (optionRow.on ? Theme.highlightColor : Theme.secondaryColor)
                                    sourceSize.width: Theme.iconSizeSmall
                                    sourceSize.height: Theme.iconSizeSmall
                                    opacity: optionRow.on ? 1.0 : Theme.opacityLow
                                }
                            }
                        }
                        Separator {
                            visible: page.shownMenu === "sort" && !page.searching
                            x: Theme.horizontalPageMargin
                            width: page.width - 2 * x
                            color: Theme.secondaryColor
                            horizontalAlignment: Qt.AlignRight
                        }
                        // the filter by space (the author's wish, 11-10): its own page
                        // lists the joined spaces; the row names the one chosen, its
                        // cross ends the filter. Not on the Spaces tab, which it
                        // leaves alone.
                        BackgroundItem {
                            id: spaceRow
                            readonly property bool on: rustrx.spaceFilter.length > 0
                            visible: page.shownMenu === "sort" && !page.searching && rustrx.currentTab !== "spaces"
                                     && (on || rustrx.spaces.count > 0)
                            width: page.width
                            height: visible ? Theme.itemSizeSmall : 0
                            onClicked: pageStack.push(Qt.resolvedUrl("SpaceFilterPage.qml"))
                            Label {
                                anchors { left: parent.left; leftMargin: Theme.horizontalPageMargin; right: spaceMark.left; rightMargin: Theme.paddingMedium; verticalCenter: parent.verticalCenter }
                                horizontalAlignment: Text.AlignRight
                                truncationMode: TruncationMode.Fade
                                //: filter menu: opens the list of spaces to filter the rooms by
                                //% "Filter by space"
                                text: spaceRow.on ? rustrx.spaceFilterName : qsTrId("rustrx-me-space-filter")
                                font.pixelSize: Theme.fontSizeSmall
                                color: spaceRow.on || spaceRow.highlighted ? Theme.highlightColor : Theme.primaryColor
                            }
                            // off: an arrow, as a line that opens a page; on: the
                            // cross that ends the filter, as the kept search's
                            Image {
                                id: spaceMark
                                visible: !spaceRow.on
                                anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                                source: "image://theme/icon-m-right?" + Theme.secondaryColor
                                sourceSize.width: Theme.iconSizeSmall
                                sourceSize.height: Theme.iconSizeSmall
                                opacity: Theme.opacityLow
                            }
                            IconButton {
                                visible: spaceRow.on
                                anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin - Theme.paddingMedium; verticalCenter: parent.verticalCenter }
                                icon.source: "image://theme/icon-m-clear"
                                onClicked: rustrx.spaceFilter = ""
                            }
                        }
                        Separator {
                            visible: spaceRow.visible
                            x: Theme.horizontalPageMargin
                            width: page.width - 2 * x
                            color: Theme.secondaryColor
                            horizontalAlignment: Qt.AlignRight
                        }
                        // the filter by tag (0.9), as the one by space: the
                        // user's own room tags (m.tag u.*) on a page of their
                        // own; only while a room has one
                        BackgroundItem {
                            id: tagRow
                            readonly property bool on: rustrx.tagFilter.length > 0
                            visible: page.shownMenu === "sort" && !page.searching && rustrx.currentTab !== "spaces"
                                     && (on || rustrx.tagNames.length > 0)
                            width: page.width
                            height: visible ? Theme.itemSizeSmall : 0
                            onClicked: pageStack.push(Qt.resolvedUrl("TagFilterPage.qml"))
                            Label {
                                anchors { left: parent.left; leftMargin: Theme.horizontalPageMargin; right: tagMark.left; rightMargin: Theme.paddingMedium; verticalCenter: parent.verticalCenter }
                                horizontalAlignment: Text.AlignRight
                                truncationMode: TruncationMode.Fade
                                //: filter menu: opens the list of the user's room tags to filter the rooms by
                                //% "Filter by tag"
                                text: tagRow.on ? rustrx.tagFilter : qsTrId("rustrx-me-tag-filter")
                                font.pixelSize: Theme.fontSizeSmall
                                color: tagRow.on || tagRow.highlighted ? Theme.highlightColor : Theme.primaryColor
                            }
                            Image {
                                id: tagMark
                                visible: !tagRow.on
                                anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                                source: "image://theme/icon-m-right?" + Theme.secondaryColor
                                sourceSize.width: Theme.iconSizeSmall
                                sourceSize.height: Theme.iconSizeSmall
                                opacity: Theme.opacityLow
                            }
                            IconButton {
                                visible: tagRow.on
                                anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin - Theme.paddingMedium; verticalCenter: parent.verticalCenter }
                                icon.source: "image://theme/icon-m-clear"
                                onClicked: rustrx.tagFilter = ""
                            }
                        }
                        Separator {
                            visible: tagRow.visible
                            x: Theme.horizontalPageMargin
                            width: page.width - 2 * x
                            color: Theme.secondaryColor
                            horizontalAlignment: Qt.AlignRight
                        }
                        // a search: from the second letter the lists narrow while typing;
                        // the check mark keeps it (then a cross removes it), else opening a
                        // room or closing the menu drops it. Made only while the
                        // filter menu is out.
                        Loader {
                            width: page.width
                            active: page.shownMenu === "sort"
                            // a field that goes with focus may not say so: the
                            // fold and the keyboard go with it
                            onActiveChanged: if (!active && page.searching) { page.searching = false; Qt.inputMethod.hide() }
                            sourceComponent: Item {
                                width: page.width
                                height: searchField.height
                                TextField {
                                    id: searchField
                                    anchors { left: parent.left; right: lockButton.left }
                                    //% "Search"
                                    placeholderText: qsTrId("rustrx-ph-room-search")
                                    label: ""
                                    readOnly: page.filterLocked
                                    inputMethodHints: Qt.ImhNoPredictiveText
                                    text: page.filterText
                                    onTextChanged: page.filterText = text
                                    onActiveFocusChanged: page.searching = activeFocus
                                    EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                                    EnterKey.enabled: text.trim().length >= Tunables.minSearchChars
                                    EnterKey.onClicked: page.lockFilter()
                                    // the keyboard goes as the menu starts up; the field keeps
                                    // its focus (and the menu its fold) until the rows go
                                    readonly property bool closing: page.shownMenu === "sort" && !page.sortOpen
                                    onClosingChanged: if (closing && activeFocus) Qt.inputMethod.hide()
                                }
                                IconButton {
                                    id: lockButton
                                    anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin - Theme.paddingMedium; verticalCenter: searchField.verticalCenter; verticalCenterOffset: -Theme.paddingSmall }
                                    enabled: page.filterLocked || searchField.text.trim().length >= Tunables.minSearchChars
                                    icon.source: page.filterLocked ? "image://theme/icon-m-clear" : "image://theme/icon-m-acknowledge"
                                    onClicked: page.filterLocked ? page.clearFilter() : page.lockFilter()
                                }
                            }
                        }
                    }
                }
            }
        }

        delegate: TabItem {
            id: tabItem
            flickable: list

            readonly property bool isRooms: model.kind === "rooms"
            readonly property bool isFavs: model.kind === "favs"
            readonly property bool isAll: model.kind === "all"
            readonly property bool isSpaces: model.kind === "spaces"

            SilicaListView {
                id: list
                anchors.fill: parent
                model: isAll ? rustrx.all : isRooms ? rustrx.rooms : isFavs ? rustrx.favourites
                     : isSpaces ? rustrx.spaces : rustrx.people
                currentIndex: -1
                // the previews in more than one line keep their breaks
                Binding {
                    target: list.model
                    property: "previewMultiLine"
                    value: page.previewLineCount > 1
                }
                // the list is in front (its tab current, the page active):
                // only then do its favourites' glow keep the breath running
                readonly property bool glowShown: page.status === PageStatus.Active && tabItem.isCurrentItem

                // A list at its top stays at its top when rows arrive or move
                // there (the first sync, a new message, the sort order); the
                // view would keep the old first row and push the new one up
                // under the tabs. Once scrolled, the place is left alone.
                property bool pinnedTop: true
                onMovementEnded: pinnedTop = atYBeginning
                // after the view has applied the change: inside the model's
                // signal it still has the old rows (Qt 5.6 has no callLater)
                function keepTop() { if (pinnedTop) keepTopLater.restart() }
                Timer {
                    id: keepTopLater
                    interval: 0
                    onTriggered: if (list.pinnedTop && !list.moving) list.positionViewAtBeginning()
                }
                // at the start the tab bar is laid out after the list: the
                // header's spacer grows by its height and the first rows
                // ended up under the tabs
                Connections {
                    target: tabs
                    onTabBarHeightChanged: list.keepTop()
                }
                Connections {
                    target: list.model
                    onRowsInserted: list.keepTop()
                    onRowsMoved: list.keepTop()
                    onModelReset: list.keepTop()
                }

                // back from a chat: keep the row that was open in view
                Connections {
                    target: page
                    onStatusChanged: {
                        if (page.status === PageStatus.Active && list.currentIndex >= 0)
                            list.positionViewAtIndex(list.currentIndex, ListView.Contain)
                    }
                }

                // no "Invitations" section header (0.9): the invitations are in
                // the inbox; their rows stay on top of the list, where a tap
                // answers them

                PullDownMenu {
                    MenuItem {
                        visible: !isSpaces
                        //% "Add room or contact"
                        text: qsTrId("rustrx-me-add")
                        onClicked: pageStack.push(Qt.resolvedUrl("SearchPage.qml"))
                    }
                    MenuItem {
                        visible: isSpaces
                        //% "Join a space or room"
                        text: qsTrId("rustrx-me-join-address")
                        onClicked: pageStack.push(Qt.resolvedUrl("JoinPage.qml"))
                    }
                    MenuItem {
                        visible: isSpaces
                        //% "New space"
                        text: qsTrId("rustrx-me-new-space")
                        onClicked: pageStack.push(Qt.resolvedUrl("CreateRoomPage.qml"), { space: true })
                    }
                    // every chat of the shown lists (all accounts in the merged
                    // view), whatever the tab and the search; not the Spaces tab
                    MenuItem {
                        visible: !isSpaces && rustrx.unreadChats > 0
                        //% "Mark all as read"
                        text: qsTrId("rustrx-me-mark-all-read")
                        //% "Marking all as read"
                        onClicked: markAllRemorse.execute(qsTrId("rustrx-re-mark-all-read"), page.markAllRead)
                    }
                    // the messages of all rooms (all accounts' in the merged view)
                    MenuItem {
                        //: main page pulley: searches the messages of all rooms
                        //% "Search"
                        text: qsTrId("rustrx-me-message-search")
                        onClicked: pageStack.push(Qt.resolvedUrl("MessageSearchPage.qml"))
                    }
                    MenuItem {
                        //% "Settings"
                        text: qsTrId("rustrx-me-settings")
                        onClicked: pageStack.push(Qt.resolvedUrl("SettingsPage.qml"))
                    }
                }

                // the tab bar is drawn over the list; content starts below it
                header: Column {
                    width: list.width
                    // grown by the inbox's row (or a banner): a list at its top
                    // stays there once the column has its new height (the tab
                    // bar's change alone came before it, and the first row
                    // ended up under the row)
                    onHeightChanged: list.keepTop()

                    // the rows start right at the lower edge of the tabs, or of
                    // the inbox's row under them (the author's ask, 0.9)
                    Item { width: 1; height: tabs.tabBarHeight }

                    // each banner is made only while it shows

                    // people asking to join a room or space we may invite to
                    // are in the inbox (its row above the lists)

                    // the server notifies of nothing for this account (its
                    // rule switched off elsewhere): the Account tab says
                    // why and switches it on
                    Loader {
                        width: parent.width
                        active: rustrx.notificationsOff
                        sourceComponent: BannerItem {
                            onClicked: pageStack.push(Qt.resolvedUrl("SettingsPage.qml"), { startTab: "account" })
                            //% "Notifications are off for this account on your server. Tap to switch them on."
                            text: qsTrId("rustrx-la-banner-notifications-off")
                        }
                    }

                    // a call runs (classic or native, app.call) while the user is
                    // in the chats: back to it
                    Loader {
                        width: parent.width
                        active: app.call.state !== "idle" && app.call.state !== "incoming"
                        sourceComponent: BannerItem {
                            onClicked: app.showVoip()
                            //: %1 the other person
                            //% "Call with %1. Tap to return to it."
                            text: qsTrId("rustrx-la-call-return").arg(app.call.peerName || "")
                        }
                    }

                    // one line while this phone cannot read encrypted rooms
                    Loader {
                        width: parent.width
                        active: rustrx.verificationState === "unverified" || rustrx.recoveryState === "incomplete"
                        sourceComponent: BannerItem {
                            // unverified: "Tap to verify it" starts the verification (it
                            // only opened the settings; 0.8 audit), whose page offers
                            // the recovery key to someone without another device;
                            // the missing key: the settings' encryption part
                            onClicked: {
                                if (rustrx.verificationState === "unverified") {
                                    rustrx.command({ cmd: "verification_request_self" })
                                    pageStack.push(Qt.resolvedUrl("VerificationPage.qml"), { waiting: true })
                                } else {
                                    pageStack.push(Qt.resolvedUrl("SettingsPage.qml"), { showEncryption: true })
                                }
                            }
                            text: rustrx.verificationState === "unverified"
                                  //% "This phone is not verified. Tap to verify it."
                                  ? qsTrId("rustrx-la-banner-unverified")
                                  //% "Older encrypted messages need the recovery key. Tap to enter it."
                                  : qsTrId("rustrx-la-banner-recovery")
                        }
                    }
                }

                delegate: RoomDelegate {
                    avatarRounding: page.avatarRounding
                    previewLineHeight: previewMetrics.height
                }

                // the first sync takes a moment: a spinner first, the text after
                // a spinner only until the first room list is in; an empty tab
                // then says so at once
                BusyIndicator {
                    anchors.centerIn: parent
                    size: BusyIndicatorSize.Large
                    running: list.count === 0 && !rustrx.roomsLoaded && rustrx.syncState !== "error"
                    visible: running
                }

                ViewPlaceholder {
                    enabled: list.count === 0 && (rustrx.roomsLoaded || rustrx.syncState === "error")
                    text: rustrx.roomFilter.length
                          //: %1 the search text
                          //% "No rooms match “%1”"
                          ? qsTrId("rustrx-la-no-match").arg(rustrx.roomFilter)
                          : rustrx.spaceFilter.length && !isSpaces
                          //: the room list filtered by a space, nothing in this tab; %1 the space
                          //% "Nothing here from %1"
                          ? qsTrId("rustrx-la-no-space-match").arg(rustrx.spaceFilterName)
                          : rustrx.tagFilter.length && !isSpaces
                          //: the room list filtered by a tag, nothing in this tab; %1 the tag
                          //% "Nothing here tagged %1"
                          ? qsTrId("rustrx-la-no-tag-match").arg(rustrx.tagFilter)
                          : (rustrx.invitesOnly || rustrx.lowOnly) && !isSpaces
                            && (rustrx.syncState === "running" || rustrx.syncState === "idle")
                          ? (rustrx.invitesOnly
                             //: the room list is empty because the Invites filter is on
                             //% "No invitations"
                             ? qsTrId("rustrx-la-no-invites")
                             //: the room list is empty because the Low priority filter is on
                             //% "No low priority rooms"
                             : qsTrId("rustrx-la-no-low"))
                          : (rustrx.unreadOnly || rustrx.mentionsOnly) && !isSpaces
                            && (rustrx.syncState === "running" || rustrx.syncState === "idle")
                          ? (rustrx.mentionsOnly
                             //: the room list is empty because the Mentions filter is on
                             //% "No mentions"
                             ? qsTrId("rustrx-la-no-mentions")
                             //: the room list is empty because the Unread filter is on
                             //% "Nothing unread"
                             : qsTrId("rustrx-la-no-unread"))
                          : rustrx.syncState === "running" || rustrx.syncState === "idle"
                          //% "Nothing here yet"
                          ? qsTrId("rustrx-la-empty")
                          : qsTrId("rustrx-la-cover-offline")
                    hintText: rustrx.roomFilter.length || ((rustrx.spaceFilter.length || rustrx.tagFilter.length) && !isSpaces) ? ""
                              : (rustrx.unreadOnly || rustrx.mentionsOnly || rustrx.invitesOnly || rustrx.lowOnly) && !isSpaces
                                && (rustrx.syncState === "running" || rustrx.syncState === "idle")
                              //% "The filter icon at the top shows the other rooms again."
                              ? qsTrId("rustrx-la-filter-empty-hint")
                              : !(rustrx.syncState === "running" || rustrx.syncState === "idle")
                              //% "Rustrx connects again by itself once the network is back."
                              ? qsTrId("rustrx-la-offline-hint")
                              : isRooms || isAll
                              //% "Join or create a room with Add room or contact in the pulley menu."
                              ? qsTrId("rustrx-la-empty-rooms-hint")
                              : isFavs
                              //% "Long press a room or a person and choose Add to Favs."
                              ? qsTrId("rustrx-la-empty-favs-hint")
                              : isSpaces
                              //% "A space groups rooms. Make one with New space, or join one with its address in the pulley menu."
                              ? qsTrId("rustrx-la-empty-spaces-hint")
                              //% "Start a chat with someone with Add room or contact in the pulley menu."
                              : qsTrId("rustrx-la-empty-people-hint")
                }

                VerticalScrollDecorator { }
            }
        }
    }

    // "Mark all as read": each room as its own "Mark as read" does it
    function markAllRead() {
        var rooms = rustrx.unreadRooms()
        for (var i = 0; i < rooms.length; i++)
            app.markRead(rooms[i].room_id, undefined, undefined, rooms[i].account)
    }
    RemorsePopup { id: markAllRemorse }

    // after the TabView: children go in the order they were made, and the
    // TabView must go before its model (else it reaches into a dead context
    // when the window is deleted in background mode). It holds the default
    // settings' tabs, as buildTabs makes them: it finds them in place, and
    // no tab is built and dropped at the start.
    ListModel {
        id: tabModel
        ListElement { kind: "rooms" }
        ListElement { kind: "people" }
        ListElement { kind: "favs" }
        ListElement { kind: "spaces" }
    }
}
