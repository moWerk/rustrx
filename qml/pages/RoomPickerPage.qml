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

// Where something goes: every joined room and chat, with its picture, a
// search on top. Sharing from other apps (SharePage) and Forward
// (MessageActionsPage) pick here, then confirm on ConfirmSendPage (the
// author's decision 4, 0.8 audit: sharing sent at the first tap).
// allAccounts: the rooms of every logged-in account, each row naming its
// account (sharing); without it the shown account's (forwarding stays in
// the message's account).
// pickSeveral: the pull-down menu offers "Choose several" (Forward, as Element
// X forwards to several rooms at once): then a tap chooses a room or lets
// it go, with SelectPage's check mark, and the bar's Forward button hands
// the choice on (pickedSeveral).
Page {
    id: page

    property string title
    property string description
    property bool allAccounts
    // only these rooms (ids), or every one (null): the pack editor's rooms
    // where the user may add a pack
    property var only: null
    // the search, lower case
    property string filter
    // several accounts in the list: each row says whose it is
    readonly property bool several: allAccounts && rustrx.accounts.length > 1

    signal picked(int account, string roomId, string name, string avatarPath, real avatarVersion)
    // the rooms chosen, in the order they were tapped: { account, roomId,
    // name, avatarPath, avatarVersion } each
    signal pickedSeveral(var rooms)

    property bool pickSeveral
    property bool choosing
    // room id -> its entry, and their order
    property var chosen: ({})
    property var order: []
    function toggle(entry) {
        var c = chosen, o = order.slice()
        if (c[entry.roomId]) {
            delete c[entry.roomId]
            o.splice(o.indexOf(entry.roomId), 1)
        } else {
            c[entry.roomId] = entry
            o.push(entry.roomId)
        }
        chosen = c
        order = o
    }
    function handOn() {
        var out = []
        for (var i = 0; i < order.length; i++) out.push(chosen[order[i]])
        if (out.length) pickedSeveral(out)
    }

    Component.onCompleted: if (allAccounts) rustrx.followAllTargets(true)
    Component.onDestruction: if (allAccounts) rustrx.followAllTargets(false)

    SilicaListView {
        id: list
        anchors { top: parent.top; left: parent.left; right: parent.right; bottom: bar.top }
        clip: page.choosing
        // every joined room and chat, whatever the main page's filter
        model: page.allAccounts ? rustrx.allTargets : rustrx.targets

        PullDownMenu {
            visible: page.pickSeveral
            MenuItem {
                //: room picker of Forward, while choosing several: back to a tap forwarding to one room
                //% "Choose one"
                text: page.choosing ? qsTrId("rustrx-me-picker-choose-one")
                                    //: room picker of Forward: tapping rooms then chooses several, forwarded to at once
                                    //% "Choose several"
                                    : qsTrId("rustrx-me-picker-choose-several")
                onClicked: {
                    page.choosing = !page.choosing
                    page.chosen = ({})
                    page.order = []
                }
            }
        }

        header: Column {
            width: list.width
            PageHeader {
                // SelectPage's title, the rooms chosen
                title: page.choosing ? qsTrId("rustrx-he-selected", page.order.length) : page.title
                description: page.description
            }
            SearchField {
                width: parent.width
                //% "Search rooms and chats"
                placeholderText: qsTrId("rustrx-ph-picker-search")
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                onTextChanged: page.filter = text.trim().toLowerCase()
                EnterKey.iconSource: "image://theme/icon-m-enter-close"
                EnterKey.onClicked: focus = false
            }
        }

        delegate: BackgroundItem {
            id: row
            // the shown account's rows carry no account of their own
            readonly property int account: typeof model.account === "number" ? model.account : rustrx.accountKey
            readonly property bool match: (!page.only || page.only.indexOf(model.room_id) >= 0)
                                          && (page.filter.length === 0
                                          || String(model.name || "").toLowerCase().indexOf(page.filter) >= 0
                                          || String(model.alias || "").toLowerCase().indexOf(page.filter) >= 0)
            width: list.width
            height: match ? Theme.itemSizeMedium : 0
            visible: match
            // order is a new array at each choice (chosen stays the same object)
            readonly property bool chosen: page.choosing && page.order.indexOf(model.room_id) >= 0
            onClicked: {
                if (page.choosing) {
                    page.toggle({ account: row.account, roomId: model.room_id, name: model.name || "",
                                  avatarPath: model.avatar_path || "", avatarVersion: model.avatar_v || 0 })
                    return
                }
                page.picked(row.account, model.room_id, model.name || "", model.avatar_path || "", model.avatar_v || 0)
            }

            OwnAvatar {
                id: avatar
                x: Theme.horizontalPageMargin
                anchors.verticalCenter: parent.verticalCenter
                width: Theme.iconSizeMedium
                height: width
                letterSize: Theme.fontSizeMedium
                path: model.avatar_path || ""
                version: model.avatar_v || 0
                name: model.name || ""
                userId: model.room_id || ""
            }
            RowTexts {
                anchors {
                    left: avatar.right
                    leftMargin: Theme.paddingLarge
                    right: chip.visible ? chip.left : check.visible ? check.left : parent.right
                    rightMargin: chip.visible || check.visible ? Theme.paddingMedium : Theme.horizontalPageMargin
                    verticalCenter: parent.verticalCenter
                }
                text: model.name || ""
                // the account by name, so it also reads with the colours off
                description: page.several ? service.accountLabel(row.account) : ""
                highlighted: row.highlighted
            }
            // SelectPage's check, lit while chosen
            Image {
                id: check
                visible: page.choosing
                anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                source: "image://theme/icon-m-acknowledge?" + (row.chosen ? Theme.highlightColor : Theme.secondaryColor)
                sourceSize.width: Theme.iconSizeSmall
                sourceSize.height: Theme.iconSizeSmall
                opacity: row.chosen ? 1.0 : Theme.opacityLow
            }
            AccountChip {
                id: chip
                visible: page.several && rustrx.colourAccounts
                anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                colour: app.accountColour(row.account)
            }
        }

        // shared before the first sync: the list is still coming
        BusyIndicator {
            anchors.centerIn: parent
            size: BusyIndicatorSize.Large
            running: !rustrx.roomsLoaded && list.count === 0
            visible: running
        }
        ViewPlaceholder {
            enabled: rustrx.roomsLoaded && list.count === 0
            //% "No rooms or chats yet"
            text: qsTrId("rustrx-la-picker-empty")
        }

        VerticalScrollDecorator { }
    }

    // while choosing several: Forward, as SelectPage's bar has it
    Item {
        id: bar
        anchors { bottom: parent.bottom; left: parent.left; right: parent.right }
        height: page.choosing ? Theme.itemSizeLarge : 0
        visible: page.choosing
        IconButton {
            anchors.centerIn: parent
            icon.source: "image://theme/icon-m-forward"
            enabled: page.order.length > 0
            onClicked: page.handOn()
        }
    }
}
