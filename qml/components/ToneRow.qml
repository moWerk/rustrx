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

// A row of the sound picker (TonePickerDialog), as the phone's own sound
// dialog has it (com.jolla.settings.system's AudioItem): the tone's name,
// lit and on the highlight while chosen, the pause mark at the right while
// it plays
BackgroundItem {
    id: row
    property alias title: name.text
    property bool selected
    property bool playing
    width: parent ? parent.width : 0
    height: Theme.itemSizeSmall
    highlighted: down || selected
    Label {
        id: name
        x: Theme.horizontalPageMargin
        width: parent.width - pause.width - 2 * Theme.horizontalPageMargin
        anchors.verticalCenter: parent.verticalCenter
        truncationMode: TruncationMode.Fade
        color: row.highlighted ? Theme.highlightColor : Theme.primaryColor
    }
    Image {
        id: pause
        anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
        width: Theme.itemSizeSmall
        fillMode: Image.Pad
        source: "image://theme/icon-m-pause"
        opacity: row.playing ? Theme.opacityOverlay : 0
        Behavior on opacity { FadeAnimation {} }
    }
}
