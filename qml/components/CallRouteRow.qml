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

// One line of the call's route list (VoipPage): a device, the phone or the
// loudspeaker, lit where the call is heard now.
BackgroundItem {
    id: row

    property alias icon: rowIcon.source
    property alias text: rowLabel.text
    // the call is heard here
    property bool on

    width: parent ? parent.width : 0
    height: Theme.itemSizeSmall
    highlighted: down || on

    Icon {
        id: rowIcon
        x: Theme.horizontalPageMargin
        anchors.verticalCenter: parent.verticalCenter
        highlighted: row.highlighted
    }
    Label {
        id: rowLabel
        anchors { left: rowIcon.right; leftMargin: Theme.paddingLarge; right: parent.right
                  rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
        truncationMode: TruncationMode.Fade
        highlighted: row.highlighted
    }
}
