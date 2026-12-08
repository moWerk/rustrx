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
import Rustrx 1.0
import "../../components"

// "Export keys and log out" (Danger Zone, 0.9.3): the room keys and a
// note go to Documents, then this phone logs out and forgets the account
// (the core's export_and_wipe). The passphrase is typed twice; the
// settings add a five-second undo after the dialog. Laid out as
// LogoutDialog.
Dialog {
    id: dialog

    property string account
    readonly property string passphrase: pass.text

    canAccept: pass.text.length >= Tunables.minPassphrase && pass.text === again.text

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingLarge

            DialogHeader {
                //: accept text of the dialog that exports the keys and logs out
                //% "Export and log out"
                acceptText: qsTrId("rustrx-bt-export-wipe-accept")
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                wrapMode: Text.WrapAnywhere
                font.pixelSize: Theme.fontSizeLarge
                color: Theme.highlightColor
                text: dialog.account
            }

            Note {
                kind: "intro"
                //: Export keys and log out: what happens
                //% "The keys to your encrypted messages go into Documents as a file protected by this passphrase, with a note beside it that says how to use them in another app. Then this phone logs out and deletes everything of this account. Nothing is deleted if the file cannot be read back."
                text: qsTrId("rustrx-la-export-wipe-intro")
            }

            PasswordField {
                id: pass
                width: parent.width
                label: qsTrId("rustrx-la-passphrase")
                placeholderText: label
            }
            PasswordField {
                id: again
                width: parent.width
                //: Export keys and log out: the passphrase typed a second time
                //% "Passphrase again"
                label: qsTrId("rustrx-la-passphrase-again")
                placeholderText: label
            }
        }

        VerticalScrollDecorator { }
    }
}
