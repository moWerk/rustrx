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
import "../row-runs.js" as RowRuns

// The date of the topmost row in view, over the chat while it is
// scrolled, fading out a moment after it stops (the author's 12-07 ask;
// Element X and Telegram have one). It says what the day dividers say.
Item {
    id: badge

    // the chat's list and its model (TimelineModel: runRow)
    property ListView list
    property var model

    // the day the topmost row in view belongs to, ms; 0 for none
    property real day
    function update() {
        if (!list || !model) return
        var top = list.indexAt(list.width / 2, list.contentY + 1)
        day = RowRuns.dayAt(top, function (i) { return i >= 0 && i < list.count ? model.runRow(i) : null })
    }

    readonly property bool scrolling: !!list && list.moving
    onScrollingChanged: if (scrolling) { update(); hideLater.stop() } else hideLater.restart()
    Connections {
        target: badge.scrolling ? badge.list : null
        onContentYChanged: badge.update()
    }
    Timer { id: hideLater; interval: Tunables.dateBadgeHideMs }

    readonly property bool shown: day > 0 && (scrolling || hideLater.running)
    width: label.implicitWidth + 2 * Theme.paddingMedium
    height: label.implicitHeight + 2 * Theme.paddingSmall
    opacity: shown ? 1 : 0
    visible: opacity > 0
    Behavior on opacity { FadeAnimation { } }

    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: Theme.rgba(Theme.highlightDimmerColor, Theme.opacityOverlay)
    }
    Label {
        id: label
        anchors.centerIn: parent
        // as the day dividers
        color: Theme.secondaryHighlightColor
        font.pixelSize: Theme.fontSizeExtraSmall
        text: badge.day > 0 ? app.dayLabel(badge.day) : ""
    }
}
