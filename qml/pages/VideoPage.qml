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
import QtMultimedia 5.6
import Rustrx 1.0
import Sailfish.Silica 1.0
import "../components"
import "../gallery-grid.js" as GalleryKeys

// A video, played from the cache once it has been fetched. Tap to pause.
// H.264 the hardware decoder stalls on plays through GStreamer's own
// decoder (rustrx.decodeVideoFor); a video that shows nothing within
// Tunables.videoStallMs, or fails, says so and can go to another app.
// A swipe up or down leaves, as in Jolla's gallery (0.8.9, the author's
// wish): the page has no pulley, so Silica's vertical navigation is free
FullscreenContentPage {
    id: page

    property string roomId
    property string eventId
    // a gallery message's item (MSC4274), -1 the event's own video; its
    // paths come under its key, the event and the index
    property int index: -1
    readonly property string key: index >= 0 ? GalleryKeys.key(eventId, index) : eventId
    property string source
    // the video could not be fetched: said, instead of spinning on (0.8 audit)
    property string failure
    // the file handed to the player, once the decoder for it is chosen
    property string playing
    // nothing showed within Tunables.videoStallMs
    property bool stalled
    // a copy on its way into Videos, to be opened in another app
    property bool exporting

    allowedOrientations: Orientation.All

    function start() {
        if (!source.length || playing.length) return
        rustrx.decodeVideoFor(source)
        playing = source
        stall.restart()
    }
    onSourceChanged: start()
    Component.onCompleted: if (!source.length) rustrx.getMedia(roomId, eventId, false, index); else start()
    // the hardware decoder back for every other video
    Component.onDestruction: rustrx.decodeVideoFor("")

    Timer {
        id: stall
        interval: Tunables.videoStallMs
        onTriggered: if (!video.played && video.status !== MediaPlayer.EndOfMedia) {
            console.warn("video: nothing shown in", interval, "ms, status", video.status)
            // not stopped: a stop() on the C2's stuck hardware decoder
            // never returns (the GUI thread froze in the probe, 12-05)
            page.stalled = true
        }
    }

    Connections {
        target: rustrx.timeline
        onMediaChanged: {
            if (eventId !== page.key || page.source.length) return
            page.source = rustrx.timeline.mediaPath(eventId)
            if (page.source.length) page.failure = ""
        }
    }
    Connections {
        target: rustrx
        // the error names no event; this page waits for one file only
        onErrorOccurred: if (cmd === "get_media" && !page.source.length) page.failure = app.friendlyError(cmd, message)
    }

    Video {
        id: video
        anchors.fill: parent
        fillMode: VideoOutput.PreserveAspectFit
        source: page.playing.length ? "file://" + page.playing : ""
        autoPlay: true
        onErrorChanged: if (error !== MediaPlayer.NoError) console.warn("video: player error", error)
        // it showed frames once: a later error is not "cannot be played"
        property bool played
        onPositionChanged: if (position > 0) played = true
        MouseArea {
            anchors.fill: parent
            onClicked: video.playbackState === MediaPlayer.PlayingState ? video.pause() : video.play()
        }
    }

    BusyIndicator {
        anchors.centerIn: parent
        size: BusyIndicatorSize.Large
        visible: running
        running: !playError.visible && !page.failure.length && (!page.playing.length || video.status === MediaPlayer.Loading || video.status === MediaPlayer.Buffering)
    }

    // a video the phone cannot play (a format its media stack lacks): say
    // so, with the player's reason, instead of spinning on
    Label {
        id: playError
        anchors.centerIn: parent
        width: parent.width - 2 * Theme.horizontalPageMargin
        // QtMultimedia turns every GStreamer missing-plugin message into a
        // FormatError, also one for a stream nobody plays (an iPhone's mebx
        // metadata track: "meta/x-gst-fourcc-mebx decoder"; dodoradio, and
        // a red text over a running video, Paludan): only a video that does
        // not play says so
        // and once it has played, never: at its end the player stops with
        // that error still set (dodoradio, 0.8.8.1)
        visible: !video.played && (page.stalled || video.status === MediaPlayer.InvalidMedia
                 || (video.error !== MediaPlayer.NoError && video.playbackState !== MediaPlayer.PlayingState
                     && video.status !== MediaPlayer.Loaded && video.status !== MediaPlayer.Buffered
                     && video.status !== MediaPlayer.Buffering))
        wrapMode: Text.Wrap
        horizontalAlignment: Text.AlignHCenter
        color: Theme.errorColor
        //: %1 the player's reason
        //% "This video cannot be played here. %1"
        text: qsTrId("rustrx-la-video-error").arg(video.errorString)
    }

    // the video in another app (a copy goes into Videos first: other apps
    // cannot read this app's folder), as a file's tap in the chat opens it
    Button {
        anchors { top: playError.bottom; topMargin: Theme.paddingLarge; horizontalCenter: parent.horizontalCenter }
        visible: playError.visible
        enabled: !page.exporting
        //: under "This video cannot be played here": the video handed to another app
        //% "Open in another app"
        text: qsTrId("rustrx-bt-video-open-elsewhere")
        onClicked: {
            page.exporting = true
            rustrx.exportMedia(page.roomId, page.eventId, page.index)
        }
    }
    Connections {
        target: page.exporting ? rustrx : null
        onMediaExported: {
            if (eventId !== page.eventId) return
            page.exporting = false
            app.openSavedFile(path)
        }
        onErrorOccurred: if (cmd === "get_media" || cmd === "place_saved") page.exporting = false
    }

    Note {
        kind: "error"
        anchors.verticalCenter: parent.verticalCenter
        horizontalAlignment: Text.AlignHCenter
        text: page.failure
    }

    // where the video is: a tap or a drag jumps there (MediaSeek)
    MediaSeek {
        anchors { left: parent.left; right: parent.right; bottom: timeLabel.top }
        visible: video.duration > 0
        player: video
        onSeekTo: {
            video.seek(ms)
            if (video.playbackState !== MediaPlayer.PlayingState) video.play()
        }
    }

    Label {
        id: timeLabel
        anchors { bottom: parent.bottom; bottomMargin: Theme.paddingLarge; horizontalCenter: parent.horizontalCenter }
        visible: video.duration > 0
        text: Format.formatDuration(video.position / 1000, Formatter.DurationShort) + " / "
              + Format.formatDuration(video.duration / 1000, Formatter.DurationShort)
        color: Theme.primaryColor
        font.pixelSize: Theme.fontSizeSmall
    }
}
