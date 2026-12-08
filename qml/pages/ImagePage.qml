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
import "../gallery-grid.js" as GalleryKeys

// Pictures, full screen: pinch or double tap to zoom; a swipe left or
// right goes to the next older or newer picture of the list it was opened
// from (the chat, a thread, Media and files), as Jolla Gallery's full
// screen view goes through its grid; opened on a gallery message's picture
// (MSC4274), through that gallery's pictures. A zoomed picture pans; it zooms out
// before a swipe moves on. A swipe down on the whole picture leaves, as in
// Jolla Gallery; a swipe up opens the menu (Save). Only the picture shown
// fetches its full file; the one coming in during a swipe shows what is
// already there.
Page {
    id: page

    property string roomId
    // the picture opened, and what the opener had of it; no event (a
    // person's picture, UserPage): `source` alone, with fullLoaded, no
    // fetch and no menu
    property string eventId
    property string source
    property bool fullLoaded
    property string mime
    // the list it was opened from (rustrx.timeline, rustrx.thread,
    // rustrx.galleryPictures): its pictures are the swipe's; none: this one only
    property var rows: null
    readonly property bool listed: !!rows && typeof rows.pictureIds === "function"
    // a gallery message (MSC4274): its items (the core's `items`), the one
    // opened, and the model that has their paths (rustrx.timeline or
    // rustrx.thread); the swipe goes through its pictures only
    property var galleryItems: null
    property int galleryIndex: -1
    property var itemsFrom: null
    readonly property bool inGallery: !!galleryItems && galleryItems.length > 0 && !!itemsFrom
    readonly property bool fromGallery: rows === rustrx.galleryPictures
    readonly property bool plain: !eventId.length
    // the picture shown, for the save
    readonly property string shownId: view.currentItem ? view.currentItem.eventId : eventId
    // one save at a time; its event, for the notice when it is done
    property string exportingId
    // on the picture opened (no fetch for the one shown before that)
    property bool opened
    // the swipe down took it: once
    property bool leaving

    function leave() {
        if (leaving || status !== PageStatus.Active) return false
        leaving = true
        pageStack.pop()
        return true
    }

    // A photo is decoded at most this large, not whole: a 12 MP one took
    // 48 MB and its texture as much again, a 50 MP one was past many GPUs'
    // texture limit (audit MI6). Two and a half times the screen's short
    // side: as sharp as the screen at a double tap's zoom on a picture as
    // wide as the screen. Zoomed in further than that, the picture is
    // decoded again at up to deepSize, which every phone's GPU takes.
    readonly property int fitSize: Math.ceil(Math.min(Screen.width, Screen.height) * Tunables.imageTapZoom)
    readonly property int deepSize: 4096

    allowedOrientations: Orientation.All

    // a row's picture: { thumb_path, media_path, mime, has_thumb }; a
    // gallery's item by its key (the event and the item's index)
    function rowOf(id, itemNo) {
        if (itemNo >= 0 && inGallery) {
            var key = GalleryKeys.key(id, itemNo)
            var it = galleryItems[itemNo] || {}
            return { thumb_path: itemsFrom.thumbPathOf(key), media_path: itemsFrom.mediaPath(key),
                     mime: it.mime || "", has_thumb: !!it.has_thumb }
        }
        if (listed) {
            var row = rows.rowOfEvent(id)
            if (row >= 0) return rows.get(row)
            // gone from the list (removed, or the list moved on): what is in the cache
            return { media_path: rows.mediaPath(id) }
        }
        return {}
    }

    // the list's pictures, newest first, into the swipe; once more when the
    // list grows: newer ones before the first, older ones after the last.
    // One the list drops stays (its file is still there).
    ListModel { id: pictures }
    function drawable(row) {
        var shown = row.thumb_path || row.media_path || ""
        return !shown.length || rustrx.isPicture(shown)
    }
    function sync() {
        var i
        if (inGallery) {
            if (!pictures.count)
                for (i = 0; i < galleryItems.length; ++i)
                    if ((galleryItems[i] || {}).type === "image") pictures.append({ eventId: eventId, itemNo: i })
            return
        }
        var ids = listed ? rows.pictureIds(eventId) : [eventId]
        if (!pictures.count) {
            for (i = 0; i < ids.length; ++i)
                if (ids[i] === eventId || drawable(rowOf(ids[i], -1))) pictures.append({ eventId: ids[i], itemNo: -1 })
            return
        }
        var first = ids.indexOf(pictures.get(0).eventId)
        var last = ids.indexOf(pictures.get(pictures.count - 1).eventId)
        for (i = first - 1; i >= 0; --i)
            if (drawable(rowOf(ids[i], -1))) pictures.insert(0, { eventId: ids[i], itemNo: -1 })
        if (last >= 0)
            for (i = last + 1; i < ids.length; ++i)
                if (drawable(rowOf(ids[i], -1))) pictures.append({ eventId: ids[i], itemNo: -1 })
    }
    // not while a swipe runs, and the one shown put back in place after:
    // twice on the C2 a picture stayed half off screen after a swipe (the
    // cause not confirmed; an insert mid-swipe is the suspect)
    property bool syncWanted
    function syncNow() {
        if (view.moving) { syncWanted = true; return }
        syncWanted = false
        sync()
        if (view.currentIndex >= 0) view.positionViewAtIndex(view.currentIndex, ListView.Beginning)
    }
    Timer { id: syncLater; interval: 0; onTriggered: page.syncNow() }
    Connections {
        target: page.listed ? page.rows : null
        onCountChanged: syncLater.restart()
    }

    Component.onCompleted: {
        sync()
        for (var i = 0; i < pictures.count; ++i)
            if (pictures.get(i).eventId === eventId && (!inGallery || pictures.get(i).itemNo === galleryIndex)) {
                view.currentIndex = i
                view.positionViewAtIndex(i, ListView.Beginning)
                break
            }
        opened = true
    }

    // Media and files: near the oldest one loaded, the next page of older ones
    function wantOlder() {
        if (fromGallery && view.currentIndex >= pictures.count - 2 && rustrx.galleryMore && !rustrx.galleryLoading)
            rustrx.mediaMore()
    }

    Connections {
        target: rustrx
        onMediaExported: {
            if (!page.exportingId.length || eventId !== page.exportingId) return
            page.exportingId = ""
            //: %1 the file path
            //% "Saved to %1"
            Notices.show(qsTrId("rustrx-no-saved").arg(path))
        }
        // the error names no event: it is the picture shown's while it
        // waits (only that one fetches), or the save's
        onErrorOccurred: if (cmd === "get_media") {
            if (!page.exportingId.length && view.currentItem) view.currentItem.failed(app.friendlyError(cmd, message))
            page.exportingId = ""
        } else if (cmd === "place_saved") page.exportingId = ""
    }

    ListView {
        id: view
        anchors.fill: parent
        orientation: ListView.Horizontal
        snapMode: ListView.SnapOneItem
        highlightRangeMode: ListView.StrictlyEnforceRange
        // the opening position, and a turn of the phone, without a slide
        highlightMoveDuration: 0
        boundsBehavior: Flickable.StopAtBounds
        flickDeceleration: Theme.flickDeceleration
        maximumFlickVelocity: Theme.maximumFlickVelocity
        // a zoomed picture pans and pinches instead
        interactive: count > 1 && !!currentItem && !currentItem.zoomed && !currentItem.pinching
        // only the picture shown, and the one coming in during a swipe
        cacheBuffer: 0
        model: pictures
        onCurrentIndexChanged: page.wantOlder()
        onMovementEnded: if (page.syncWanted) page.syncNow()
        onWidthChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Beginning)

        delegate: Item {
            id: slide
            width: view.width
            height: view.height

            readonly property string eventId: model.eventId
            // a gallery's item (-1: the event's own picture), and the key
            // its paths come under
            readonly property int itemNo: model.itemNo
            readonly property string key: itemNo >= 0 ? GalleryKeys.key(eventId, itemNo) : eventId
            // the one the page was opened on
            readonly property bool opener: eventId === page.eventId && (itemNo < 0 || itemNo === page.galleryIndex)
            readonly property bool current: ListView.isCurrentItem
            // shown and still: the fetch of the full file starts
            readonly property bool settled: current && !view.moving && page.opened
            property var row: page.rowOf(eventId, itemNo)
            readonly property string mime: opener && page.mime.length ? page.mime : (row.mime || "")
            readonly property bool isGif: mime === "image/gif"
            readonly property bool fullLoaded: !!(row.media_path && row.media_path.length)
                                               || (opener && page.fullLoaded)
            // (a full file that is no picture drawn here leaves the thumbnail, UC2)
            readonly property string source: row.media_path && row.media_path.length && rustrx.isPicture(row.media_path)
                                             ? row.media_path
                                             : (row.thumb_path || (opener ? page.source : ""))
            property bool asked
            // the full picture could not be fetched: no spinner forever (0.8 audit)
            property string failure
            function failed(text) { if (asked && !fullLoaded) failure = text }

            // never an empty page: a spinner while the picture decodes, a
            // line where its file is there but nothing can be drawn of it
            // (a format Qt cannot read, one past PixelGate's limit, no
            // picture in the file)
            readonly property bool drawn: image.status === Image.Ready || gif.status === Image.Ready || deep.status === Image.Ready
            readonly property bool decoding: image.status === Image.Loading || gif.status === Image.Loading
            readonly property bool unshown: current && fullLoaded && !drawn && !decoding

            readonly property bool zoomed: flick.contentWidth > flick.width + 1
            readonly property bool pinching: pinchArea.pinch.active

            // The swipe down that leaves. The picture has room above it
            // (topMargin), where a drag moves it one to one; with a push-up
            // menu Silica sets contentY back to the top after every step (C2:
            // without the menu it stayed), so the finger's way down is taken
            // from the step (follow) and the picture is moved by that itself
            // (drop, the Translate `shift` on the pictures; on the flickable
            // it moved the finger's own coordinates and the picture went at
            // half the finger's speed). Taken at the drag's start: whole, no
            // pinch, the menu shut.
            property bool leaveArmed
            property real drop
            readonly property real leaveLine: flick.height * Tunables.imageLeaveShare
            // its speed down (pixels a second) over the last 50 ms or more
            property real dropSpeed
            property real sampleDrop
            property double sampleTime
            property double movedTime
            Translate {
                id: shift
                y: slide.leaveArmed ? slide.drop + Math.min(0, flick.contentY) : 0
            }
            function follow(down) {
                // 0: Silica setting it back, the finger is where it was
                if (down === 0) return
                var now = Date.now()
                drop = Math.max(0, down)
                movedTime = now
                if (now - sampleTime >= 50) {
                    dropSpeed = (drop - sampleDrop) * 1000 / (now - sampleTime)
                    sampleDrop = drop
                    sampleTime = now
                }
            }
            function startDrop() {
                drop = 0
                dropSpeed = 0
                sampleDrop = 0
                sampleTime = Date.now()
                movedTime = sampleTime
            }
            // let go: far enough, or still moving fast down at the end, it leaves
            function endDrop() {
                var now = Date.now()
                var window = now - sampleTime
                // the newest steps, so a turn back up at the end does not leave
                var speed = now - movedTime > 100 ? 0
                          : window >= 20 ? (drop - sampleDrop) * 1000 / window : dropSpeed
                return drop > 0 && !pinching && (drop > leaveLine || speed > Tunables.imageLeaveFlick * Theme.pixelRatio)
            }

            // zoomed past what fitSize holds, once: the larger decode stays
            // while the picture is shown
            property bool deepWanted
            readonly property bool scaledDown: image.status === Image.Ready && !deep.visible
                                               && Math.max(image.implicitWidth, image.implicitHeight) >= page.fitSize - 1
            readonly property bool pastSharp: scaledDown && image.paintedWidth > image.implicitWidth * 1.1
            onPastSharpChanged: if (pastSharp) deepWanted = true

            function fetch() {
                if (!settled || asked || fullLoaded) return
                asked = true
                if (row.has_thumb && !(row.thumb_path && row.thumb_path.length))
                    rustrx.getMedia(page.roomId, eventId, true, itemNo)
                rustrx.getMedia(page.roomId, eventId, false, itemNo)
            }
            onSettledChanged: fetch()
            Component.onCompleted: fetch()
            // swiped away: whole again, and the larger decode let go
            onCurrentChanged: if (!current) {
                flick.zoomTo(1, Qt.point(0, 0))
                deepWanted = false
            }

            Connections {
                target: page.listed ? page.rows : page.inGallery ? page.itemsFrom : rustrx.timeline
                // the full image (or its thumbnail) is in the cache
                onMediaChanged: {
                    if (eventId !== slide.key) return
                    slide.row = page.listed || page.inGallery ? page.rowOf(slide.eventId, slide.itemNo)
                                                              : { media_path: rustrx.timeline.mediaPath(slide.eventId) }
                    if (slide.fullLoaded) slide.failure = ""
                }
            }

            SilicaFlickable {
                id: flick
                anchors.fill: parent
                // the picture is as big as the content; zooming resizes the content
                // around a point (resizeContent), so that point stays put
                contentWidth: width
                contentHeight: height
                clip: true
                // a turn of the phone starts over at the whole picture
                onWidthChanged: zoomTo(1, Qt.point(0, 0))
                onHeightChanged: zoomTo(1, Qt.point(0, 0))
                topMargin: !slide.zoomed && !slide.pinching && !pushUp.active ? height : 0
                opacity: slide.leaveArmed ? 1 - (1 - Tunables.imageLeaveFade) * Math.min(1, slide.drop / slide.leaveLine) : 1

                // The room above is the swipe down's only: a whole picture at
                // rest sits at the top. A Flickable keeps its view at the
                // beginning when the margin grows, so the margin that came
                // with the slide's size put the picture a screen below it, an
                // empty page on every picture opened (jp26, 12-03); a zoom
                // back to whole did the same
                onContentYChanged: {
                    if (dragging && slide.leaveArmed) slide.follow(-contentY)
                    else if (contentY < 0 && !moving && !slide.leaveArmed && !slide.zoomed && !slide.pinching
                             && !springBack.running && !page.leaving)
                        contentY = 0
                }
                onDraggingChanged: {
                    if (dragging) {
                        springBack.stop()
                        slide.leaveArmed = topMargin > 0
                        slide.startDrop()
                    } else if (slide.drop > 0) {
                        if (contentY < 0) contentY = 0
                        if (!slide.endDrop() || !page.leave()) springBack.start()
                    } else {
                        // up, into the menu
                        slide.leaveArmed = false
                    }
                }
                // the let-go's own flick would carry it on: the spring or the leave has it
                onFlickStarted: if (slide.drop > 0) cancelFlick()
                NumberAnimation {
                    id: springBack
                    target: slide
                    property: "drop"
                    to: 0
                    duration: Tunables.imageSpringBackMs
                    easing.type: Easing.OutQuad
                    onStopped: if (!flick.dragging && !page.leaving) slide.leaveArmed = false
                }

                function zoomTo(factor, at) {
                    var f = Math.max(1, Math.min(Tunables.imageMaxZoom, factor))
                    resizeContent(width * f, height * f, at)
                    settle()
                }
                // within bounds; a whole picture right at the top, not lower
                // in the room the swipe down has above it
                function settle() {
                    returnToBounds()
                    if (!slide.zoomed && contentY < 0) contentY = 0
                }

                PushUpMenu {
                    id: pushUp
                    visible: !page.plain
                    MenuItem {
                        //: a picture's, video's or file's menu: a copy into Pictures, Videos, Music, Documents or Downloads
                        //% "Save"
                        text: qsTrId("rustrx-me-save")
                        enabled: !page.exportingId.length
                        onClicked: { page.exportingId = slide.eventId; rustrx.exportMedia(page.roomId, slide.eventId, slide.itemNo) }
                    }
                }

                Image {
                    id: image
                    transform: shift
                    width: flick.contentWidth
                    height: flick.contentHeight
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    autoTransform: true
                    smooth: true
                    sourceSize.width: page.fitSize
                    sourceSize.height: page.fitSize
                    // under a moving GIF it lets go (a transparent one showed the still
                    // through), and under the larger decode
                    source: slide.source.length && !gif.visible && !deep.visible ? rustrx.picture(slide.source) : ""

                    PinchArea {
                        id: pinchArea
                        anchors.fill: parent
                        property real startZoom: 1
                        onPinchStarted: {
                            startZoom = flick.contentWidth / flick.width
                            // a pinch is no swipe down
                            springBack.stop()
                            slide.drop = 0
                            slide.leaveArmed = false
                        }
                        onPinchUpdated: {
                            // follow the fingers as they move, zoom around their centre
                            flick.contentX += pinch.previousCenter.x - pinch.center.x
                            flick.contentY += pinch.previousCenter.y - pinch.center.y
                            var f = Math.max(1, Math.min(Tunables.imageMaxZoom, startZoom * pinch.scale))
                            flick.resizeContent(flick.width * f, flick.height * f, pinch.center)
                        }
                        onPinchFinished: flick.settle()
                        MouseArea {
                            anchors.fill: parent
                            onDoubleClicked: flick.zoomTo(flick.contentWidth > flick.width ? 1 : Tunables.imageTapZoom,
                                                          Qt.point(mouse.x, mouse.y))
                        }
                    }
                }

                // the same picture decoded larger, for a deep zoom
                Image {
                    id: deep
                    transform: shift
                    width: flick.contentWidth
                    height: flick.contentHeight
                    visible: status === Image.Ready
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    autoTransform: true
                    smooth: true
                    sourceSize.width: page.deepSize
                    sourceSize.height: page.deepSize
                    source: slide.deepWanted && slide.fullLoaded && !slide.isGif && slide.source.length ? rustrx.picture(slide.source) : ""
                }

                // Qt 5.6's AnimatedImage ignores sourceSize: a GIF decodes at its own
                // size; only the one shown
                AnimatedImage {
                    id: gif
                    transform: shift
                    width: flick.contentWidth
                    height: flick.contentHeight
                    visible: status === Image.Ready
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    cache: false
                    smooth: true
                    source: slide.current && slide.isGif && slide.fullLoaded && slide.source.length ? rustrx.picture(slide.source) : ""
                    playing: Qt.application.active && page.status === PageStatus.Active
                }

                // while the full picture comes, and while it is saved
                BusyIndicator {
                    anchors.centerIn: parent
                    size: BusyIndicatorSize.Large
                    running: slide.current && ((!slide.fullLoaded && !slide.failure.length) || page.exportingId === slide.eventId
                                               || (slide.decoding && !slide.drawn))
                    visible: running
                }

                Note {
                    kind: "error"
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: Theme.paddingLarge
                    text: slide.failure.length ? slide.failure
                          //: in the picture viewer, in place of a picture whose file is there but cannot be drawn
                          //% "This picture cannot be shown"
                          : slide.unshown ? qsTrId("rustrx-la-picture-unshown") : ""
                }
            }
        }
    }
}
