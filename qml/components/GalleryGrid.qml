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
import "../gallery-grid.js" as GalleryKeys

// A gallery message's pictures and videos (MSC4274) in one bubble: a grid
// of square thumbnails, two across for two or four, else three across, as
// Jolla Gallery's grid crops them. Each cell's thumbnail is fetched by
// itself (the gallery key: the event and the item's index) unless the
// message is held back by "Load pictures and videos automatically"; the
// row's tap opens the cell under it (cellAt).
Item {
    id: grid

    // the row's items (the core's `items`) and their cached paths, in order
    property var items: []
    property var thumbs: []
    property var media: []
    property string roomId
    property string eventId
    // not fetched until a tap (the autoload setting)
    property bool held
    // covered until a tap (a spoiler)
    property bool covered
    property real maxWidth
    property color dimColor
    property bool highlighted
    property real fontSize: Theme.fontSizeSmall

    readonly property int count: items ? items.length : 0
    readonly property int columns: GalleryKeys.columns(count)
    readonly property real gap: Theme.paddingSmall / 2
    readonly property real cell: Math.floor((maxWidth - (columns - 1) * gap) / columns)
    width: columns * cell + (columns - 1) * gap
    height: Math.ceil(count / columns) * (cell + gap) - gap

    function key(i) { return GalleryKeys.key(eventId, i) }
    // the cell at x, y (this item's coordinates), or -1 between them
    function cellAt(x, y) { return GalleryKeys.cellAt(x, y, count, columns, cell, gap) }
    // what is shown of item i: its thumbnail, else a picture's own file
    function shown(i) {
        var t = thumbs && thumbs[i] ? thumbs[i] : ""
        if (t.length) return t
        var it = items[i] || {}
        return it.type !== "video" && media && media[i] ? media[i] : ""
    }
    // each cell's thumbnail where it has one, else a picture's file when it
    // is no larger than what loads by itself; asked once per cell
    property var asked: ({})
    function request() {
        if (held || !eventId.length) return
        for (var i = 0; i < count; i++) {
            if (asked[i] || shown(i).length) continue
            var it = items[i] || {}
            if (it.has_thumb) rustrx.getMedia(roomId, eventId, true, i)
            else if (it.type !== "video" && !(it.size && it.size > Tunables.mediaAutoLoadMaxBytes)) rustrx.getMedia(roomId, eventId, false, i)
            else continue
            asked[i] = true
        }
    }
    onHeldChanged: request()
    onEventIdChanged: { asked = {}; request() }
    onItemsChanged: request()
    Component.onCompleted: request()

    Repeater {
        model: grid.count
        Item {
            readonly property string path: grid.shown(index)
            readonly property var item: grid.items[index] || {}
            x: (index % grid.columns) * (grid.cell + grid.gap)
            y: Math.floor(index / grid.columns) * (grid.cell + grid.gap)
            width: grid.cell
            height: grid.cell
            // a shade while it loads, or where nothing loads by itself
            Rectangle {
                anchors.fill: parent
                visible: thumb.status !== Image.Ready
                color: Theme.rgba(Theme.primaryColor, Theme.opacityFaint / 2)
            }
            Image {
                id: thumb
                anchors.fill: parent
                asynchronous: true
                autoTransform: true
                fillMode: Image.PreserveAspectCrop
                clip: true
                sourceSize.width: grid.cell
                sourceSize.height: grid.cell
                source: path.length && rustrx.isPicture(path) ? rustrx.picture(path) : ""
            }
            // a video is told from a photo, as a video row's play mark
            Image {
                visible: item.type === "video" && !grid.held
                anchors.centerIn: parent
                width: Theme.iconSizeMedium
                height: width
                sourceSize.width: width
                sourceSize.height: height
                source: visible ? "image://theme/icon-l-opaque-play" : ""
                opacity: grid.highlighted ? Theme.opacityHigh : 1
            }
        }
    }
    // held back by the setting: one line over the grid, as a picture's
    Label {
        anchors.centerIn: parent
        visible: grid.held
        //: in place of a picture or video not loaded by the setting "Load pictures and videos automatically"; a tap loads it
        //% "Tap to load"
        text: qsTrId("rustrx-la-tap-to-load")
        color: grid.dimColor
        font.pixelSize: grid.fontSize
    }
    // a spoiler: a white box the size of the grid until a tap (the
    // author's look for one picture, 12-07)
    Rectangle {
        visible: grid.covered
        anchors.fill: parent
        z: 1
        color: "white"
    }
}
