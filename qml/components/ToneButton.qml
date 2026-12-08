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
import "../tones.js" as Tones

// A ringtone or message sound to choose, as the phone's Sounds page has its
// rows (com.jolla.settings.system's ToneItem): the label, the tone's name
// below, and the phone's sound dialog's way of choosing (TonePickerDialog).
// `file` "" (or a file that is no tone of the phone's) shows `defaultText`.
ValueButton {
    id: button
    property string file
    property string defaultText
    signal chosen(string file)

    // the phone's list (Sailfish.Ambience), made here so that a module
    // missing or refused costs only the names: the settings page and the
    // room page load either way
    property QtObject tones: null
    Component.onCompleted: {
        try {
            tones = Qt.createQmlObject("import Sailfish.Ambience 1.0; ToneModel {}", button, "ToneButton")
        } catch (e) {
            console.warn("tones: the phone's list is not there:", e)
        }
    }
    readonly property string usableFile: Tones.usable(file) ? file : ""
    readonly property string toneName: {
        if (!usableFile) return ""
        for (var i = 0; tones && i < tones.count; i++) {
            var t = tones.get(i)
            if (t.filePath === usableFile) return t.displayName || Tones.fallbackName(usableFile)
        }
        return Tones.fallbackName(usableFile)
    }
    value: usableFile ? toneName : defaultText
    onClicked: {
        var d = pageStack.push(Qt.resolvedUrl("../pages/TonePickerDialog.qml"),
                               { file: usableFile, defaultText: defaultText })
        d.accepted.connect(function () { button.chosen(d.file) })
    }
}
