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
import Sailfish.Silica 1.0
import "../components"
import "../tones.js" as Tones

// A ringtone or a message sound, as the phone's own sound dialog picks one
// (Settings > Sounds): the phone's tones by their names, each played on a
// tap; the first row keeps the sound that applies without a choice of its
// own (`defaultText`: the phone's, or the app's for a room). Accepted,
// `file` is the choice, "" for that first row.
Dialog {
    id: dialog

    property string file
    // the first row: what "" means here
    property string defaultText

    // the phone's tones, as its Sounds page lists them (Sailfish.Ambience),
    // made here so that the module missing or refused leaves the folder's
    // list (Rustrx.systemTones)
    property QtObject tones: null
    Component.onCompleted: {
        try {
            tones = Qt.createQmlObject("import Sailfish.Ambience 1.0; ToneModel {}", dialog, "TonePickerDialog")
        } catch (e) {
            console.warn("tones: the phone's list is not there:", e)
        }
    }

    // a tap plays the tone, a second tap stops it, as in the phone's dialog
    Audio {
        id: preview
        function toggle(source) {
            if (playbackState === Audio.PlayingState && String(preview.source) === "file://" + source) {
                stop()
                return
            }
            stop()
            if (!source) return
            preview.source = "file://" + source
            play()
        }
    }
    onDone: preview.stop()

    SilicaListView {
        id: list
        anchors.fill: parent
        header: Column {
            width: parent.width
            DialogHeader { dialog: dialog }
            ToneRow {
                title: dialog.defaultText
                selected: dialog.file === ""
                onClicked: { dialog.file = ""; preview.stop() }
            }
            Item { width: 1; height: Theme.paddingLarge }
        }
        // the phone's list, else the tones' folder as files (Rustrx.systemTones)
        readonly property bool own: !dialog.tones || dialog.tones.count === 0
        model: own ? rustrx.systemTones() : dialog.tones
        delegate: ToneRow {
            readonly property var tone: list.own ? modelData : model
            title: tone.displayName && tone.displayName.length ? tone.displayName : Tones.fallbackName(tone.fileName)
            selected: dialog.file === tone.filePath
            playing: preview.playbackState === Audio.PlayingState && String(preview.source) === "file://" + tone.filePath
            onClicked: { dialog.file = tone.filePath; preview.toggle(tone.filePath) }
        }
        VerticalScrollDecorator {}
    }
}
