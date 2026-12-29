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
import "../../settings-search.js" as Search
import "settings-index.js" as Index

// The settings search (the author's spec of 12-01 and 12-02, after
// Android's): every setting with its place, narrowed as one types (by its
// name, its description, hints and choices, and the names of its tab,
// page and section: settings-search.js). A result changes nothing here
// (the author and dodoradio: toggling in a search is bad UX): a tap goes
// to the tab or page that holds it, scrolls it into view and lights it
// for a moment (SettingsPage.jumpTo, components/SettingsJump.qml).
// The index is written from the pages by tools/settings-index.py.
Page {
    id: page

    property string typed

    // every entry in this language: the index holds the pages' own text ids
    function tr(ids) {
        var out = []
        for (var i = 0; i < ids.length; i++) out.push(qsTrId(ids[i]).replace(/%\d/g, "").trim())
        return out
    }
    // a setting hidden right now is left out (the author, 12-02): its own
    // visible: binding, where it only needs rustrx and app; one that names
    // the page's own items cannot be judged here and stays in
    function shownNow(when) {
        if (!when) return true
        try {
            return !!(new Function("rustrx", "app", "return (" + when + ")"))(rustrx, app)
        } catch (err) {
            return true
        }
    }
    readonly property var all: {
        var settings = pageStack.find(function (p) { return p.objectName === "settings" })
        var out = []
        for (var i = 0; i < Index.entries.length; i++) {
            var e = Index.entries[i]
            if (!page.shownNow(e.when)) continue
            var place = tr(e.place)
            // the tab as its bar names it ("Accounts" with more than one)
            if (settings) place[0] = settings.tabTitle(e.tab)
            out.push({ key: e.key, file: e.file, label: tr([e.label])[0], texts: tr(e.texts), place: place, english: e.en || "" })
        }
        return out
    }
    readonly property var results: Search.filter(all, typed)

    // back to Settings, which goes on to the setting once the pages have moved
    function open(entry) {
        var settings = pageStack.find(function (p) { return p.objectName === "settings" })
        if (!settings) return
        settings.jumpTo(entry.file, entry.key)
        pageStack.pop(settings)
    }

    // the field above the list, not in its header: a list is a focus scope
    // that gave the focus away from its header after one letter (RoomSearchPage)
    SearchField {
        id: field
        y: Theme.paddingLarge
        width: parent.width
        //: placeholder of the settings search field
        //% "Search settings"
        placeholderText: qsTrId("rustrx-ph-search-settings")
        inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
        onTextChanged: page.typed = text
        Component.onCompleted: forceActiveFocus()
        EnterKey.iconSource: "image://theme/icon-m-enter-close"
        EnterKey.onClicked: focus = false
    }

    SilicaListView {
        id: list
        anchors { top: field.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        model: page.results
        // no current row: the view gives the focus to its current item
        currentIndex: -1
        onCurrentIndexChanged: if (currentIndex !== -1) currentIndex = -1

        // the setting's name, and under it where it is ("App > Chat view")
        delegate: BackgroundItem {
            id: row
            width: list.width
            height: Math.max(Theme.itemSizeSmall, texts.height + 2 * Theme.paddingMedium)
            onClicked: page.open(modelData)

            Column {
                id: texts
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                anchors.verticalCenter: parent.verticalCenter
                Label {
                    width: parent.width
                    wrapMode: Text.Wrap
                    color: row.highlighted ? Theme.highlightColor : Theme.primaryColor
                    text: modelData.label
                }
                Label {
                    width: parent.width
                    truncationMode: TruncationMode.Fade
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: row.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                    text: modelData.place.join(" > ")
                }
            }
        }

        ViewPlaceholder {
            enabled: page.results.length === 0
            //: settings search: nothing matches what was typed
            //% "No settings found"
            text: qsTrId("rustrx-la-settings-search-none")
        }

        VerticalScrollDecorator { }
    }
}
