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
import "../../components"
import "../../menu-order.js" as MenuOrder

// The order of a message's long-press menu (App > Chat view, the author's
// ask, 0.8.5): its entries and a "More…" line, moved by press and hold,
// then drag. Those above "More…" are in the menu, the rest on its More…
// page; a message skips those it has not. Each row looks as it will
// there: centred like a menu item above the line, at the margin like a
// line of the More… page below it. Saved at every drop.
// The drag follows the author's quick panel order in asteroid-settings
// (QuickPanelPage.qml): the model moved while dragging, a proxy row under
// the finger, the list scrolling by itself near its ends.
Page {
    id: page

    // the row being dragged, -1 while none is
    property int dragIndex: -1
    // where the finger holds the row, from its top
    property real grabY
    // the finger, in the list's coordinates
    property real fingerY
    // the dragged row's key, for the proxy
    property string dragKey
    // where "More…" is (ListModel.get() is no binding: set at each move)
    property int moreIndex: -1
    function findMore() {
        for (var i = 0; i < slots.count; i++) if (slots.get(i).key === "more") { moreIndex = i; return }
    }

    // the list's back swipe would take the finger
    backNavigation: dragIndex < 0

    MessageActions { id: actions }

    ListModel { id: slots }
    Component.onCompleted: {
        var order = MenuOrder.parse(app.settings.messageMenuOrder)
        for (var i = 0; i < order.length; i++) slots.append({ key: order[i] })
        findMore()
    }

    function save() {
        var order = []
        for (var i = 0; i < slots.count; i++) order.push(slots.get(i).key)
        app.settings.messageMenuOrder = MenuOrder.stored(order)
    }

    function startDrag(index, row, y) {
        grabY = y
        fingerY = row.mapToItem(list, 0, y).y
        dragKey = slots.get(index).key
        dragIndex = index
    }
    // the row under the proxy's middle takes the dragged one's place
    function follow() {
        if (dragIndex < 0) return
        var at = list.indexAt(list.width / 2, fingerY - grabY + Theme.itemSizeSmall / 2 + list.contentY)
        if (at >= 0 && at !== dragIndex) {
            slots.move(dragIndex, at, 1)
            dragIndex = at
            findMore()
            // laid out now, so the next indexAt sees the move (as the author's page does)
            list.forceLayout()
        }
    }
    function endDrag() {
        if (dragIndex < 0) return
        dragIndex = -1
        save()
    }

    SilicaListView {
        id: list
        anchors.fill: parent
        model: slots
        interactive: page.dragIndex < 0

        header: Column {
            width: list.width
            spacing: Theme.paddingMedium
            PageHeader { title: qsTrId("rustrx-la-menu-order") }

            // the way into the settings search (the author's spec, 12-01)
            Note {
                kind: "intro"
                //% "Hold an entry, then drag it. Those above More… are in the long-press menu, the others on its More… page."
                text: qsTrId("rustrx-la-menu-order-hint")
            }
            Item { width: 1; height: Theme.paddingMedium }
        }

        // the others make room as the dragged row passes (the author's 150 ms)
        displaced: Transition {
            NumberAnimation { properties: "y"; duration: 150; easing.type: Easing.OutQuad }
        }

        delegate: BackgroundItem {
            id: row
            readonly property bool inMenu: index <= page.moreIndex
            height: Theme.itemSizeSmall
            // the list and the page's swipe let it go while it is dragged
            preventStealing: page.dragIndex === index
            highlighted: down && page.dragIndex < 0

            Label {
                // its place stays empty while the proxy shows it
                visible: index !== page.dragIndex
                x: row.inMenu ? (row.width - width) / 2 : Theme.horizontalPageMargin
                width: Math.min(implicitWidth, row.width - 2 * Theme.horizontalPageMargin)
                anchors.verticalCenter: parent.verticalCenter
                truncationMode: TruncationMode.Fade
                text: actions.text(model.key, null, null)
                color: row.highlighted ? Theme.highlightColor : Theme.primaryColor
            }

            onPressAndHold: page.startDrag(index, row, mouse.y)
            onPositionChanged: {
                if (page.dragIndex !== index) return
                page.fingerY = row.mapToItem(list, mouse.x, mouse.y).y
                page.follow()
            }
            onReleased: page.endDrag()
            onCanceled: page.endDrag()
        }

        // near the top or bottom while dragging, the list scrolls by itself,
        // faster nearer the end (the author's fifth of the height, 25 px a frame)
        Timer {
            interval: 16
            repeat: true
            running: page.dragIndex >= 0 && speed !== 0
            readonly property real edge: list.height / 5
            readonly property real speed: page.fingerY < edge ? -25 * Theme.pixelRatio * (1 - Math.max(0, page.fingerY) / edge)
                                        : page.fingerY > list.height - edge
                                          ? 25 * Theme.pixelRatio * (1 - Math.max(0, list.height - page.fingerY) / edge) : 0
            onTriggered: {
                var top = list.originY, bottom = list.originY + list.contentHeight - list.height
                list.contentY = Math.max(top, Math.min(bottom, list.contentY + speed))
                page.follow()
            }
        }

        VerticalScrollDecorator { }
    }

    // the dragged row under the finger, in the Silica highlight
    Rectangle {
        visible: page.dragIndex >= 0
        y: list.y + page.fingerY - page.grabY
        width: list.width
        height: Theme.itemSizeSmall
        color: Theme.rgba(Theme.highlightBackgroundColor, Theme.highlightBackgroundOpacity)
        Label {
            readonly property bool inMenu: page.dragIndex >= 0 && page.dragIndex <= page.moreIndex
            x: inMenu ? (parent.width - width) / 2 : Theme.horizontalPageMargin
            width: Math.min(implicitWidth, parent.width - 2 * Theme.horizontalPageMargin)
            anchors.verticalCenter: parent.verticalCenter
            truncationMode: TruncationMode.Fade
            text: page.dragKey.length ? actions.text(page.dragKey, null, null) : ""
            color: Theme.highlightColor
        }
    }
}
