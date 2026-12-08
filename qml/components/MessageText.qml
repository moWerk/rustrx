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
import "../code-blocks.js" as CodeBlocks

// A message's text with code blocks in it (code-blocks.js): its text parts
// as the message's Label draws them, each block in a box of its own, the
// code white in Liberation Mono with its lines and indents as sent. A text
// part with inline code is RichText (StyledText draws no background); the
// rest stays StyledText. Only messages with a block get this; the others
// keep the one Label (with inline code only, as RichText).
Column {
    id: messageText
    // the rendered text, mentions coloured (the Label's text otherwise)
    property string html
    property real maxWidth
    property color color
    property int fontSize
    // inline code's look (CodeBlocks.richText)
    property var codeLook
    // the code's size and the box's padding and corners, in pixels
    property int codeSize
    property real codePad
    property real codeRadius
    // the ListItem whose menu a long press on a link opens
    property Item row
    property bool tapsEnabled: true
    signal linkTapped(string link)

    readonly property var parts: CodeBlocks.parts(html)
    // dconf debugCodeScroll (dev mode): long code lines scroll sideways
    // instead of wrapping, to try against the page's back swipe
    readonly property bool scrolls: app.codeScroll

    spacing: codePad

    Repeater {
        model: messageText.parts
        // the part's text read by the item it loads through its parent:
        // a component's item sees the scope it was written in, not the Loader's
        Loader {
            sourceComponent: modelData.code ? codeBox : textPart
            readonly property string partText: modelData.text
            readonly property string partLang: modelData.lang || ""
        }
    }

    Component {
        id: textPart
        Label {
            readonly property string partText: parent ? parent.partText : ""
            readonly property bool rich: app.codeRich && CodeBlocks.rich(partText)
            width: Math.min(implicitWidth, messageText.maxWidth)
            font.pixelSize: messageText.fontSize
            wrapMode: Text.Wrap
            color: messageText.color
            linkColor: Theme.secondaryHighlightColor
            textFormat: rich ? Text.RichText : Text.StyledText
            text: rich ? CodeBlocks.richText(partText, messageText.codeLook) : partText
            LinkTaps {
                row: messageText.row
                enabled: messageText.tapsEnabled
                onTapped: messageText.linkTapped(link)
            }
        }
    }

    Component {
        id: codeBox
        Rectangle {
            id: box
            readonly property string partText: parent ? parent.partText : ""
            readonly property string partLang: parent ? parent.partLang : ""
            // the code in its language's colours (StyledText), or "" for
            // none: then plain text as before (code-blocks.js highlight)
            readonly property string coloured: app.codeColours ? CodeBlocks.highlight(partText, partLang, app.codePalette) : ""
            readonly property real inner: messageText.maxWidth - 2 * messageText.codePad
            width: Math.min(code.implicitWidth, inner) + 2 * messageText.codePad
            height: code.height + 2 * messageText.codePad
            radius: messageText.codeRadius
            color: Tunables.codeBackground
            Flickable {
                x: messageText.codePad
                y: messageText.codePad
                width: parent.width - 2 * messageText.codePad
                height: code.height
                contentWidth: code.width
                flickableDirection: Flickable.HorizontalFlick
                interactive: messageText.scrolls && code.width > width
                clip: interactive
                Label {
                    id: code
                    width: messageText.scrolls ? implicitWidth : Math.min(implicitWidth, box.inner)
                    font.family: Tunables.codeFont
                    font.pixelSize: messageText.codeSize
                    color: Tunables.codeColour
                    textFormat: box.coloured.length ? Text.StyledText : Text.PlainText
                    wrapMode: messageText.scrolls ? Text.NoWrap : Text.WrapAtWordBoundaryOrAnywhere
                    text: box.coloured.length ? box.coloured : box.partText
                }
            }
        }
    }
}
