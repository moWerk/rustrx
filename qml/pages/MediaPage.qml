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

// A room's media and files (the room page's "Media and files"; the
// author's ask, 0.8.7), in the tab view of Settings: its pictures and
// videos in a grid, its files in a list, newest first (rustrx.openMedia,
// the core's media-only timeline, gallery.rs). Older ones come a page at a
// time when a list is scrolled to its end, each page bounded by the core.
// A tap opens a picture or video as in the chat; a file is saved (into
// the folder for its kind) and opens there, as in the chat.
Page {
    id: page

    property string roomId
    property string roomName

    // pages asked while a list is not full, before the reader scrolls:
    // a room of talk holds few files, and its history is not read through
    readonly property int fillPages: 4
    property int filled

    allowedOrientations: Orientation.All

    Component.onCompleted: rustrx.openMedia(roomId)
    Component.onDestruction: rustrx.closeMedia()

    function more() { rustrx.mediaMore() }
    // a list shorter than its view: the next page, a few times at most
    function fill(view) {
        if (!rustrx.galleryLoaded || rustrx.galleryLoading || !rustrx.galleryMore) return
        if (view.contentHeight > view.height || filled >= fillPages) return
        filled++
        more()
    }

    function tabTitle(kind) {
        //: the tab of a room's pictures and videos (Media and files)
        //% "Media"
        if (kind === "pictures") return qsTrId("rustrx-he-media-pictures")
        //: the tab of a room's files (Media and files)
        //% "Files"
        return qsTrId("rustrx-he-media-files")
    }

    // a picture or video: as a tap in the chat opens it
    function openPicture(row) {
        if (row.type === "video") {
            pageStack.push(Qt.resolvedUrl("VideoPage.qml"), { roomId: roomId, eventId: row.event_id,
                           source: row.media_path || "" })
            return
        }
        // (a full file that is no picture drawn here leaves the thumbnail, UC2)
        var full = row.media_path && row.media_path.length && rustrx.isPicture(row.media_path) ? row.media_path : ""
        pageStack.push(Qt.resolvedUrl("ImagePage.qml"), { roomId: roomId, eventId: row.event_id, mime: row.mime || "",
                       source: full || row.thumb_path || "", fullLoaded: !!(row.media_path && row.media_path.length),
                       rows: rustrx.galleryPictures })
    }

    // a file: a copy into its folder, opened from there where its name and
    // bytes agree (rustrx.mayOpen, as MessageDelegate.openFile)
    property string exportingId
    function openFile(eventId) {
        exportingId = eventId
        rustrx.exportMedia(roomId, eventId)
    }
    Connections {
        target: page.exportingId.length ? rustrx : null
        onMediaExported: {
            if (eventId !== page.exportingId) return
            page.exportingId = ""
            app.openSavedFile(path)
        }
        onErrorOccurred: if (cmd === "get_media" || cmd === "place_saved") page.exportingId = ""
    }

    TabView {
        id: tabs
        anchors.fill: parent
        model: tabModel
        currentIndex: 0
        wrapMode: PagedView.NoWrap

        header: TabBar {
            model: tabModel
            delegate: TabButton {
                title: page.tabTitle(model.kind)
                titleFontSize: Theme.fontSizeLarge
            }
        }

        delegate: TabItem {
            flickable: loader.item
            Loader {
                id: loader
                anchors.fill: parent
                sourceComponent: model.kind === "pictures" ? picturesTab : filesTab
            }
        }
    }

    Component {
        id: picturesTab
        SilicaGridView {
            id: grid
            // three across in portrait, more where the screen is wider
            readonly property int columns: Math.max(3, Math.floor(width / Theme.itemSizeHuge))
            cellWidth: Math.floor(width / columns)
            cellHeight: cellWidth
            model: rustrx.galleryPictures
            header: Item { width: 1; height: Theme.paddingMedium }
            footer: Item {
                width: grid.width
                height: rustrx.galleryLoading || olderButton.visible ? Theme.itemSizeMedium : 0
                BusyIndicator {
                    anchors.centerIn: parent
                    size: BusyIndicatorSize.Small
                    running: rustrx.galleryLoading
                }
                // the pages asked by themselves found too little to scroll:
                // further back only at the reader's ask
                Button {
                    id: olderButton
                    anchors.centerIn: parent
                    visible: !rustrx.galleryLoading && rustrx.galleryMore && page.filled >= page.fillPages
                             && Math.ceil(grid.count / grid.columns) * grid.cellHeight < grid.height
                    //: Media and files: looks for pictures, videos and files in older messages (one page more)
                    //% "Search older messages"
                    text: qsTrId("rustrx-bt-media-older")
                    onClicked: page.more()
                }
            }
            onAtYEndChanged: if (atYEnd && count > 0 && contentHeight > height) page.more()
            onCountChanged: fillLater.restart()
            onHeightChanged: fillLater.restart()
            Timer { id: fillLater; interval: 0; onTriggered: page.fill(grid) }
            Connections { target: rustrx; onGalleryChanged: fillLater.restart() }

            delegate: BackgroundItem {
                id: cell
                width: grid.cellWidth
                height: grid.cellHeight
                readonly property bool isVideo: model.type === "video"
                // sent as a spoiler: white until a tap, as in the chat (and
                // open where it was opened there)
                property bool opened
                readonly property bool covered: model.spoiler === true && !opened && !app.spoilerMediaOpen[model.event_id]
                onClicked: {
                    if (covered) {
                        opened = true
                        app.spoilerMediaOpen[model.event_id] = true
                        return
                    }
                    page.openPicture(rustrx.galleryPictures.get(index))
                }
                // the thumbnail where there is one, else a picture small
                // enough to fetch by itself (as the chat's rows ask)
                Component.onCompleted: {
                    if (model.thumb_path && model.thumb_path.length || model.media_path && model.media_path.length) return
                    if (model.has_thumb) rustrx.getMedia(page.roomId, model.event_id, true)
                    else if (!isVideo && !(model.size && model.size > Tunables.mediaAutoLoadMaxBytes))
                        rustrx.getMedia(page.roomId, model.event_id, false)
                }

                Image {
                    id: blur
                    anchors.fill: parent
                    visible: picture.status !== Image.Ready
                    source: picture.status !== Image.Ready && model.blur_url ? model.blur_url : ""
                    fillMode: Image.Stretch
                    smooth: true
                }
                Image {
                    id: picture
                    anchors.fill: parent
                    asynchronous: true
                    autoTransform: true
                    fillMode: Image.PreserveAspectCrop
                    clip: true
                    sourceSize.width: width
                    sourceSize.height: height
                    source: model.thumb_path && model.thumb_path.length ? rustrx.picture(model.thumb_path)
                          : !cell.isVideo && model.media_path && model.media_path.length ? rustrx.picture(model.media_path) : ""
                }
                Rectangle {
                    visible: cell.covered
                    anchors.fill: parent
                    color: "white"
                }
                // a video told from a photo, as in the chat
                Image {
                    visible: cell.isVideo && !cell.covered
                    anchors.centerIn: parent
                    width: Theme.iconSizeMedium
                    height: width
                    sourceSize.width: width
                    sourceSize.height: height
                    source: visible ? "image://theme/icon-l-opaque-play" : ""
                }
            }

            ViewPlaceholder {
                enabled: rustrx.galleryLoaded && !rustrx.galleryLoading && grid.count === 0
                //: Media and files: no picture or video found
                //% "No pictures or videos"
                text: qsTrId("rustrx-la-media-none")
                hintText: rustrx.galleryMore
                          //: under "No pictures or videos" / "No files" while older messages were not looked at
                          //% "In the latest messages"
                          ? qsTrId("rustrx-la-media-none-recent") : ""
            }
            BusyIndicator {
                anchors.centerIn: parent
                size: BusyIndicatorSize.Large
                running: !rustrx.galleryLoaded || rustrx.galleryLoading && grid.count === 0
            }
            VerticalScrollDecorator {}
        }
    }

    Component {
        id: filesTab
        SilicaListView {
            id: files
            model: rustrx.galleryFiles
            header: Item { width: 1; height: Theme.paddingMedium }
            footer: Item {
                width: files.width
                height: rustrx.galleryLoading || olderButton.visible ? Theme.itemSizeMedium : 0
                BusyIndicator {
                    anchors.centerIn: parent
                    size: BusyIndicatorSize.Small
                    running: rustrx.galleryLoading
                }
                // the pages asked by themselves found too little to scroll:
                // further back only at the reader's ask
                Button {
                    id: olderButton
                    anchors.centerIn: parent
                    visible: !rustrx.galleryLoading && rustrx.galleryMore && page.filled >= page.fillPages
                             && files.count * Theme.itemSizeMedium < files.height
                    //: Media and files: looks for pictures, videos and files in older messages (one page more)
                    //% "Search older messages"
                    text: qsTrId("rustrx-bt-media-older")
                    onClicked: page.more()
                }
            }
            onAtYEndChanged: if (atYEnd && count > 0 && contentHeight > height) page.more()
            onCountChanged: fillLater.restart()
            onHeightChanged: fillLater.restart()
            Timer { id: fillLater; interval: 0; onTriggered: page.fill(files) }
            Connections { target: rustrx; onGalleryChanged: fillLater.restart() }

            delegate: ListItem {
                id: fileRow
                contentHeight: Theme.itemSizeMedium
                onClicked: page.openFile(model.event_id)
                HighlightImage {
                    id: fileIcon
                    x: Theme.horizontalPageMargin
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.iconSizeMedium
                    height: width
                    sourceSize.width: width
                    sourceSize.height: height
                    source: Theme.iconForMimeType(model.mime || "")
                    highlighted: fileRow.highlighted
                }
                Column {
                    anchors { left: fileIcon.right; leftMargin: Theme.paddingMedium; right: parent.right
                              rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                    Label {
                        width: parent.width
                        textFormat: Text.PlainText
                        text: model.filename || model.body || ""
                        truncationMode: TruncationMode.Fade
                        color: fileRow.highlighted ? Theme.highlightColor : Theme.primaryColor
                    }
                    // its size, when it was sent and by whom
                    Label {
                        width: parent.width
                        textFormat: Text.PlainText
                        text: [model.size ? Format.formatFileSize(model.size) : "", app.dayLabel(model.ts),
                               model.sender_name || model.sender || ""].filter(function (s) { return s.length > 0 }).join(" · ")
                        truncationMode: TruncationMode.Fade
                        font.pixelSize: Theme.fontSizeExtraSmall
                        color: fileRow.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                    }
                }
                BusyIndicator {
                    anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                    size: BusyIndicatorSize.ExtraSmall
                    running: page.exportingId.length > 0 && page.exportingId === model.event_id
                    visible: running
                }
            }

            ViewPlaceholder {
                enabled: rustrx.galleryLoaded && !rustrx.galleryLoading && files.count === 0
                //: Media and files: no file found
                //% "No files"
                text: qsTrId("rustrx-la-files-none")
                hintText: rustrx.galleryMore ? qsTrId("rustrx-la-media-none-recent") : ""
            }
            BusyIndicator {
                anchors.centerIn: parent
                size: BusyIndicatorSize.Large
                running: !rustrx.galleryLoaded || rustrx.galleryLoading && files.count === 0
            }
            VerticalScrollDecorator {}
        }
    }

    // after the TabView, as on the main page (MainPage.qml says why)
    ListModel {
        id: tabModel
        ListElement { kind: "pictures" }
        ListElement { kind: "files" }
    }
}
