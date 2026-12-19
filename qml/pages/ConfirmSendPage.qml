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
import Sailfish.Pickers 1.0
import Nemo.Thumbnailer 1.0
import "../components"

// The last look before something goes out: where to (the room's picture
// and name, and with several accounts whose), what (the text, the files'
// names or the picture), then Send. One view for sharing from other apps
// and for Forward (the author's decision 4, 0.8 audit).
// A forward (eventId set) is sent here and waits for the core; the
// notice follows and the chat comes back (backTo). A share is sent here
// too, and its room opens.
// The camera's new photo or video (the composer's pill, the author 12-19)
// comes here too: "Add more" (a button above Send, and both in the pulley,
// Send nearest) adds pictures and videos from the gallery pickers, shown
// as a grid of thumbnails, and Send sends them as one gallery message.
ShortPage {
    id: page

    // where
    property int account
    property string roomId
    property string roomName
    property string avatarPath
    property real avatarVersion
    // what: a share's files and text, or the forwarded message's text, its
    // file's name and its picture
    property var files: []
    property string text
    property string fileName
    property string picture
    // a forward: the message and its room, and the page to come back to;
    // several (SelectPage): eventIds, oldest first, sent one after another
    // so they arrive in their order
    property string eventId
    property var eventIds: []
    property int forwardAt
    // a forward to several rooms (RoomPickerPage's "Choose several"):
    // { roomId, name } each, one room after the other; [] the one roomId
    property var targets: []
    property int targetAt
    readonly property string toRoom: targets.length ? targets[targetAt].roomId : roomId
    readonly property var forwardIds: eventIds.length ? eventIds : (eventId.length ? [eventId] : [])
    property string fromRoom
    property Item backTo
    // a forward on its way, or why it failed
    property bool sending
    property string error
    // the room's composer the new photo's pill opened this from: its text is
    // the caption, taken out of it on Send
    property Item composer
    // pictures and videos can be added (the pill; a share of pictures and
    // videos); added: some were, so all go as one gallery message
    property bool addMore
    property bool added
    readonly property bool canAddMore: addMore && !forwardIds.length && targets.length <= 1
                                       && files.length > 0 && allMedia(files)
    // several pictures and videos: a grid of thumbnails
    readonly property bool showGrid: files.length > 1 && allMedia(files)

    readonly property string accountName: app.accountsLabel(account)
    // a single shared picture is shown, more files by their names
    readonly property string sharedPicture: files.length === 1 && /\.(jpe?g|png|gif|webp|bmp)$/i.test(files[0]) ? files[0] : ""
    readonly property string shownPicture: picture.length ? picture : sharedPicture

    function isVideo(path) { return /\.(mp4|m4v|mov|mkv|webm|3gp|avi)$/i.test(String(path)) }
    function isMedia(path) { return isVideo(path) || /\.(jpe?g|png|gif|webp|bmp|heic)$/i.test(String(path)) }
    // by index: a share's files come from C++ (a QStringList), not always
    // a script array with every() and slice()
    function allMedia(list) {
        for (var i = 0; i < list.length; i++) if (!isMedia(list[i])) return false
        return true
    }
    // "Add more": pictures or videos, then that gallery picker
    function addMoreNow() { pageStack.push(moreChoice) }
    // more from a gallery picker, in this page's place below it; a file
    // already queued is not added twice
    function pickMore(videos) {
        var picker = pageStack.replace(videos ? multiVideoPicker : multiImagePicker)
        picker.accepted.connect(function () {
            var f = []
            for (var j = 0; j < page.files.length; j++) f.push(String(page.files[j]))
            for (var i = 0; i < picker.selectedContent.count; i++) {
                var p = picker.selectedContent.get(i).filePath
                if (f.indexOf(p) < 0) f.push(p)
            }
            if (f.length > page.files.length) { page.files = f; page.added = true }
        })
    }

    function names() {
        var out = []
        for (var i = 0; i < files.length; i++) out.push(String(files[i]).split("/").pop())
        if (fileName.length) out.push(fileName)
        return out.join("\n")
    }

    function forwardNext() {
        rustrx.command({ cmd: "forward", room_id: page.fromRoom, event_id: page.forwardIds[page.forwardAt], to_room: page.toRoom })
    }
    function send() {
        if (forwardIds.length) {
            page.error = ""
            page.sending = true
            // after a failure Send goes on from the one that failed
            forwardNext()
            return
        }
        if (page.composer || page.added) {
            var caption = page.composer ? page.composer.takeCaption() : page.text
            if (page.composer) page.composer.newMediaSent(page.files[0])
            rustrx.shareGalleryTo(page.account, page.roomId, page.files, caption)
        } else {
            rustrx.shareTo(page.account, page.roomId, page.files, page.text)
        }
        // shared into the room it was opened from: back to that page, not a
        // second one of the same room above it
        var room = page.roomId, key = page.account
        var below = pageStack.find(function (p) { return p.objectName === "room" })
        if (below && below.roomId === room && key === rustrx.accountKey) pageStack.pop(below)
        else app.openIn(key, room)
    }

    Connections {
        target: rustrx
        onForwarded: {
            if (!page.sending || toRoom !== page.toRoom || eventId !== page.forwardIds[page.forwardAt]) return
            page.forwardAt++
            if (page.forwardAt < page.forwardIds.length) { page.forwardNext(); return }
            // the next room, its messages in their order again
            if (page.targetAt + 1 < page.targets.length) {
                page.targetAt++
                page.forwardAt = 0
                page.forwardNext()
                return
            }
            page.sending = false
            if (page.targets.length > 1)
                //: a forward to several rooms is done: %n rooms or chats
                //% "Forwarded to %n rooms"
                Notices.show(qsTrId("rustrx-no-forwarded-several", page.targets.length), Notice.Short)
            else
                //: %1 the room or chat it went to
                //% "Forwarded to %1"
                Notices.show(qsTrId("rustrx-no-forwarded").arg(page.roomName), Notice.Short)
            if (page.backTo) pageStack.pop(page.backTo)
            else pageStack.pop()
        }
        onErrorOccurred: if (cmd === "forward" && page.sending) { page.sending = false; page.error = message }
    }

    title: targets.length > 1
           //: the last look before forwarding to several rooms: %n rooms or chats
           //% "To %n rooms"
           ? qsTrId("rustrx-he-forward-rooms", targets.length) : roomName
    description: accountName

    body: [
        OwnAvatar {
            visible: page.targets.length <= 1
            anchors.horizontalCenter: parent.horizontalCenter
            width: Theme.iconSizeExtraLarge
            height: width
            letterSize: Theme.fontSizeHuge
            path: page.avatarPath
            version: page.avatarVersion
            name: page.roomName
            userId: page.roomId
        },
        Image {
            visible: page.shownPicture.length > 0
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(parent.width - 2 * Theme.horizontalPageMargin, Theme.itemSizeHuge * 2)
            height: visible ? Math.min(width, implicitHeight > 0 ? width * implicitHeight / Math.max(1, implicitWidth) : width) : 0
            fillMode: Image.PreserveAspectFit
            sourceSize.width: width
            asynchronous: true
            source: visible ? "file://" + page.shownPicture : ""
        },
        // the rooms it goes to, by name
        Note {
            visible: page.targets.length > 1
            kind: "status"
            horizontalAlignment: Text.AlignHCenter
            text: page.targets.map(function (t) { return t.name }).join("\n")
        },
        // several pictures and videos: three across, a video with a play mark
        Grid {
            id: thumbGrid
            visible: page.showGrid
            anchors.horizontalCenter: parent.horizontalCenter
            columns: 3
            spacing: Theme.paddingSmall
            readonly property real cell: Math.floor((parent.width - 2 * Theme.horizontalPageMargin - 2 * spacing) / 3)
            Repeater {
                model: page.showGrid ? page.files : []
                Item {
                    width: thumbGrid.cell
                    height: thumbGrid.cell
                    // the Gallery's thumbnails, videos' too (the image
                    // provider alone makes none for a video)
                    Thumbnail {
                        anchors.fill: parent
                        fillMode: Thumbnail.PreserveAspectCrop
                        clip: true
                        sourceSize { width: thumbGrid.cell; height: thumbGrid.cell }
                        mimeType: page.isVideo(modelData) ? "video/mp4" : "image/jpeg"
                        source: "file://" + modelData
                    }
                    Icon {
                        visible: page.isVideo(modelData)
                        anchors.centerIn: parent
                        source: "image://theme/icon-m-play"
                    }
                }
            }
        },
        Note {
            kind: "status"
            horizontalAlignment: Text.AlignHCenter
            // the picture shows itself, several pictures and videos their
            // grid; other files by their names
            text: page.showGrid || (page.shownPicture.length && !page.fileName.length) ? "" : page.names()
        },
        Note {
            horizontalAlignment: Text.AlignHCenter
            maximumLineCount: 8
            elide: Text.ElideRight
            text: page.text
        },
        Note {
            kind: "error"
            horizontalAlignment: Text.AlignHCenter
            text: page.error
        }
    ]

    PullDownMenu {
        flickable: page.flickable
        MenuItem {
            visible: page.canAddMore
            text: qsTrId("rustrx-bt-add-more")
            onClicked: page.addMoreNow()
        }
        // nearest the finger: reached first
        MenuItem {
            enabled: !page.sending
            text: qsTrId("rustrx-bt-send")
            onDelayedClick: page.send()
        }
    }

    Component {
        id: multiImagePicker
        MultiImagePickerDialog { }
    }
    Component {
        id: multiVideoPicker
        MultiVideoPickerDialog { }
    }
    // "Add more": pictures or videos, as the room's attachment choice offers them
    Component {
        id: moreChoice
        Page {
            Column {
                width: parent.width
                PageHeader {
                    //: the page that adds more pictures or videos to what is about to be sent
                    //% "Add more"
                    title: qsTrId("rustrx-he-add-more")
                }
                Repeater {
                    model: [
                        { videos: false, text: qsTrId("rustrx-la-media-pictures"), icon: "image://theme/icon-m-image" },
                        { videos: true, text: qsTrId("rustrx-la-media-videos"), icon: "image://theme/icon-m-video" }
                    ]
                    BackgroundItem {
                        id: moreRow
                        width: parent.width
                        height: Theme.itemSizeMedium
                        onClicked: page.pickMore(modelData.videos)
                        Icon {
                            id: moreIcon
                            x: Theme.horizontalPageMargin
                            anchors.verticalCenter: parent.verticalCenter
                            source: modelData.icon
                            highlighted: moreRow.highlighted
                        }
                        Label {
                            anchors { left: moreIcon.right; leftMargin: Theme.paddingMedium; verticalCenter: parent.verticalCenter }
                            text: modelData.text
                            color: moreRow.highlighted ? Theme.highlightColor : Theme.primaryColor
                        }
                    }
                }
            }
        }
    }

    buttons: [
        PageButton {
            visible: page.canAddMore
            //: the button that adds more pictures or videos to what is about to be sent
            //% "Add more"
            text: qsTrId("rustrx-bt-add-more")
            onClicked: page.addMoreNow()
        },
        PageButton {
            text: qsTrId("rustrx-bt-send")
            button.enabled: !page.sending
            onClicked: page.send()
        },
        BusyIndicator {
            anchors.horizontalCenter: parent.horizontalCenter
            size: BusyIndicatorSize.Medium
            running: page.sending
            visible: running
        }
    ]
}
