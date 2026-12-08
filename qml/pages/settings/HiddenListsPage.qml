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
import "../../components"

// What the shown account's lists leave out (0.9.3 E7), kept on this phone:
// spaces hidden from the Spaces tab (the only way back to one), spaces
// whose rooms are hidden, tags whose rooms are hidden. A tap shows it
// again. Hidden on a space's settings page and in the tag filter.
Page {
    id: page

    readonly property var hidden: rustrx.hiddenLists
    function nameOf(roomId) { return rustrx.roomInfo(roomId).name || roomId }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width

            PageHeader {
                //: settings page: the spaces and tags whose rooms are hidden in the room lists
                //% "Hidden spaces and tags"
                title: qsTrId("rustrx-he-hidden-lists")
            }

            SectionHeader {
                visible: (page.hidden.spaces || []).length > 0
                //: hidden spaces and tags: spaces taken out of the Spaces tab
                //% "Hidden spaces"
                text: qsTrId("rustrx-se-hidden-spaces")
            }
            Repeater {
                model: page.hidden.spaces || []
                BackgroundItem {
                    id: hiddenRow
                    width: column.width
                    height: Theme.itemSizeMedium
                    onClicked: rustrx.setSpaceHidden(modelData, false)
                    RowTexts {
                        anchors { left: parent.left; leftMargin: Theme.horizontalPageMargin; right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                        text: page.nameOf(modelData)
                        //: hidden spaces and tags: a tap on a row shows it again
                        //% "Tap to show it again"
                        description: qsTrId("rustrx-la-hidden-tap")
                        highlighted: hiddenRow.highlighted
                    }
                }
            }

            SectionHeader {
                visible: (page.hidden.space_rooms || []).length > 0
                //: hidden spaces and tags: spaces whose rooms are out of the room lists
                //% "Spaces whose rooms are hidden"
                text: qsTrId("rustrx-se-hidden-space-rooms")
            }
            Repeater {
                model: page.hidden.space_rooms || []
                BackgroundItem {
                    id: hiddenRow
                    width: column.width
                    height: Theme.itemSizeMedium
                    onClicked: rustrx.setSpaceRoomsShown(modelData, true)
                    RowTexts {
                        anchors { left: parent.left; leftMargin: Theme.horizontalPageMargin; right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                        text: page.nameOf(modelData)
                        description: qsTrId("rustrx-la-hidden-tap")
                        highlighted: hiddenRow.highlighted
                    }
                }
            }

            SectionHeader {
                visible: (page.hidden.tags || []).length > 0
                //: hidden spaces and tags: tags whose rooms are out of the room lists
                //% "Tags whose rooms are hidden"
                text: qsTrId("rustrx-se-hidden-tags")
            }
            Repeater {
                model: page.hidden.tags || []
                BackgroundItem {
                    id: hiddenRow
                    width: column.width
                    height: Theme.itemSizeMedium
                    onClicked: rustrx.setTagRoomsShown(modelData, true)
                    RowTexts {
                        anchors { left: parent.left; leftMargin: Theme.horizontalPageMargin; right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                        text: modelData
                        description: qsTrId("rustrx-la-hidden-tap")
                        highlighted: hiddenRow.highlighted
                    }
                }
            }

            Item { width: 1; height: Theme.paddingLarge }
            Note {
                kind: "footnote"
                //% "Hidden here means out of Rooms, People, Favs and All on this phone. Filtering by the space or tag shows its rooms, invitations always show, and their unread messages still count."
                text: qsTrId("rustrx-la-hidden-lists-hint")
            }
        }

        ViewPlaceholder {
            enabled: !(page.hidden.spaces || []).length && !(page.hidden.space_rooms || []).length && !(page.hidden.tags || []).length
            //% "Nothing is hidden"
            text: qsTrId("rustrx-la-hidden-none")
            //% "Hide a space's rooms on its settings page, a tag's with a long press in the tag filter."
            hintText: qsTrId("rustrx-la-hidden-none-hint")
        }
        VerticalScrollDecorator { }
    }
}
