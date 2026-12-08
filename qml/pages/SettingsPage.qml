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
import Sailfish.Silica.private 1.0

// Settings in four tabs, in the tab view Jolla uses for its own Settings:
// Account, Privacy, App, About (pages/settings/). Each tab gets this page as
// `settings`: what more than one place shows, and what the core answers,
// lives here.
Page {
    id: page
    // found by the settings search, which leads back here
    objectName: "settings"

    property string displayName
    // the time zone the own profile shares (MSC4175), "" for none
    property string ownTimeZone
    property string ownAvatar
    property real ownAvatarVersion
    property var storage: ({})
    // the Encryption page's results, kept here: the new recovery key is
    // shown only once and must outlive that page
    property string recoveryResult
    // a refused restore, backup or reset, apart from the results so it
    // shows in the error colour (0.8 audit)
    property string recoveryError
    property string shownKey
    property string resetApprovalUrl

    readonly property real tabBarHeight: tabs.tabBarHeight
    // where a tab's first line starts, the same on all four: the tab bar is
    // drawn over a tab with a pulley menu, so its content starts below it
    // (the four had three gaps; 0.8 audit)
    function tabTop(tab) {
        return (tab && tab.pullDownMenu ? tabBarHeight : 0) + Theme.paddingMedium
    }
    // the log out and the clearing; the Encryption page has its own
    property alias remorse: remorsePopup

    Component.onCompleted: {
        rustrx.command({ cmd: "profile" })
        rustrx.command({ cmd: "storage_info" })
    }

    function tabTitle(kind) {
        //: the Settings tab's name with more than one account
        //% "Accounts"
        if (kind === "account" && rustrx.accounts.length > 1) return qsTrId("rustrx-he-settings-accounts")
        //% "Account"
        if (kind === "account") return qsTrId("rustrx-he-settings-account")
        //% "Privacy"
        if (kind === "privacy") return qsTrId("rustrx-he-settings-privacy")
        //% "App"
        if (kind === "app") return qsTrId("rustrx-he-settings-app")
        //% "About"
        return qsTrId("rustrx-he-settings-about")
    }

    // toEnd: that tab scrolls to its end, where its storage is (a note on
    // Account leads there); the tab takes it once it is loaded
    property string scrollToEnd
    function showTab(kind, toEnd) {
        if (toEnd) scrollToEnd = kind
        for (var i = 0; i < tabModel.count; i++)
            if (tabModel.get(i).kind === kind) tabs.currentIndex = i
    }

    function openEncryption(jumpKey) {
        pageStack.push(Qt.resolvedUrl("settings/EncryptionPage.qml"), { settings: page, jumpKey: jumpKey || "" })
    }

    // a settings search result (settings/SettingsSearchPage.qml): its tab
    // shown, or its sub-page opened, with the key of the item to show and
    // light (components/SettingsJump.qml); the tab takes jumpKey when it
    // is loaded or at once. It waits for the search page to be gone.
    property string jumpFile
    property string jumpKey
    property var jumpWaiting: null
    function jumpTo(file, key) {
        jumpWaiting = { file: file, key: key }
        jumpLater.tries = 0
        jumpLater.start()
    }
    Timer {
        id: jumpLater
        // a page transition takes about half a second; given up after two
        property int tries
        interval: 50
        onTriggered: {
            if (pageStack.busy || pageStack.currentPage !== page) {
                if (++tries < 40) restart()
                else page.jumpWaiting = null
                return
            }
            var j = page.jumpWaiting
            page.jumpWaiting = null
            if (!j) return
            var kind = ""
            for (var i = 0; i < tabModel.count; i++)
                if (tabModel.get(i).file === j.file) kind = tabModel.get(i).kind
            if (kind.length) {
                page.jumpFile = j.file
                page.jumpKey = j.key
                page.showTab(kind)
            } else if (j.file === "EncryptionPage.qml") {
                page.openEncryption(j.key)
            } else {
                pageStack.push(Qt.resolvedUrl("settings/" + j.file), { jumpKey: j.key })
            }
        }
    }

    // a new own picture, taken or picked (AccountTab's PictureChoice)
    function setPicture(path) {
        rustrx.setOwnAvatar(path)
        //% "Setting your picture"
        Notices.show(qsTrId("rustrx-no-own-picture"), Notice.Short)
    }

    // Danger Zone's "Export keys and log out": the passphrase twice in the
    // dialog, then a short undo; the core writes and reads back the keys
    // before it deletes anything (export_and_wipe)
    function exportAndWipe() {
        var d = pageStack.push(Qt.resolvedUrl("settings/ExportWipeDialog.qml"), { account: rustrx.userId })
        d.accepted.connect(function () {
            var pass = d.passphrase
            var day = new Date().toISOString().slice(0, 10)
            //: undo bar after Export keys and log out was confirmed
            //% "Exporting the keys and logging out"
            remorsePopup.execute(qsTrId("rustrx-re-export-wipe"), function () {
                rustrx.command({ cmd: "export_and_wipe", folder: StandardPaths.documents, day: day, passphrase: pass })
            })
        })
    }

    // with the recovery key on this phone, a short undo; without it the
    // dialog says what is lost first, and offers to set the key up
    function logOut() {
        if (rustrx.recoveryState === "enabled") {
            //% "Logging out"
            remorsePopup.execute(qsTrId("rustrx-re-logging-out"), function () {
                rustrx.command({ cmd: "logout" })
            })
            return
        }
        var d = pageStack.push(Qt.resolvedUrl("settings/LogoutDialog.qml"), { account: rustrx.userId })
        d.accepted.connect(function () { rustrx.command({ cmd: "logout" }) })
        d.rejected.connect(function () { if (d.wantsRecovery) encryptionLater.start() })
    }

    // opened from the main page's line about verification or the recovery
    // key: Settings opens on Account, where the risks and their fixes are;
    // a missing recovery key goes on to the Encryption page, its only fix
    property bool showEncryption
    // a tab to open on, by its kind (the dev hook)
    property string startTab
    onStatusChanged: {
        if (status !== PageStatus.Active) return
        if (startTab.length) { showTab(startTab); startTab = "" }
        if (showEncryption) {
            showEncryption = false
            // the recovery key is entered there (the verification page's
            // way out for those without another device leads here too)
            encryptionLater.start()
        }
    }
    // a new recovery key on a page of its own, which closes only after
    // "I have saved it"; it waits for a page transition to end
    Timer {
        id: keyLater
        interval: 0
        onTriggered: pageStack.busy ? restart()
                     : pageStack.push(Qt.resolvedUrl("settings/RecoveryKeyDialog.qml"), { key: page.shownKey })
    }
    Timer {
        id: encryptionLater
        interval: 0
        onTriggered: pageStack.busy ? restart() : page.openEncryption()
    }

    TabView {
        id: tabs
        anchors.fill: parent
        model: tabModel
        currentIndex: 0
        // no wrap from Account round to About: at the first tab a swipe
        // back leaves Settings, as on any page (the author's find)
        wrapMode: PagedView.NoWrap

        // the tabs, and at their right a magnifying glass that opens the
        // settings search, placed as the main page's filter icon (the author,
        // 12-02: in line with the tabs, not a field on every page)
        header: Item {
            width: parent ? parent.width : page.width
            height: tabBar.height

            TabBar {
                id: tabBar
                width: parent.width
                model: tabModel
                delegate: TabButton {
                    title: page.tabTitle(model.kind)
                    // four tabs: a size smaller, as on the main page
                    titleFontSize: tabModel.count >= Tunables.crowdedTabCount ? Math.round(Theme.fontSizeMedium * Tunables.crowdedTabScale) : Theme.fontSizeLarge
                }
            }
            MouseArea {
                id: searchButton
                objectName: "settingsSearchButton"
                // centred on the tabs' row, as the filter icon: the bar adds a
                // top margin for a camera cutout above it
                anchors { right: parent.right; verticalCenter: parent.verticalCenter; verticalCenterOffset: tabBar.topMargin / 2 }
                width: Theme.itemSizeSmall
                height: Theme.itemSizeSmall
                onClicked: pageStack.push(Qt.resolvedUrl("settings/SettingsSearchPage.qml"))
                // a fifth larger than the filter icon's top bar and in full
                // colour, not dimmed (the author, 12-02: easier to find); the
                // centre stays where it was, so it takes the margin it grew by
                readonly property real scale_: tabModel.count >= Tunables.crowdedTabCount ? Math.round(Theme.fontSizeMedium * Tunables.crowdedTabScale) / Theme.fontSizeLarge : 1
                Icon {
                    anchors.centerIn: parent
                    width: Math.round(Theme.iconSizeExtraSmall * 1.5 * 1.2 * searchButton.scale_)
                    height: width
                    sourceSize { width: width; height: height }
                    source: "image://theme/icon-m-search"
                    color: searchButton.pressed ? Theme.highlightColor : Theme.primaryColor
                }
            }
        }

        delegate: TabItem {
            flickable: loader.item
            Loader {
                id: loader
                anchors.fill: parent
                // with `settings` set before the tab's bindings first run
                Component.onCompleted: setSource(Qt.resolvedUrl("settings/" + model.file), { settings: page })
            }
        }
    }

    // after the TabView: children go in the order they were made, and the
    // TabView must go before its model (MainPage.qml says why)
    ListModel {
        id: tabModel
        ListElement { kind: "account"; file: "AccountTab.qml" }
        ListElement { kind: "privacy"; file: "PrivacyTab.qml" }
        ListElement { kind: "app"; file: "AppTab.qml" }
        ListElement { kind: "about"; file: "AboutTab.qml" }
    }

    RemorsePopup { id: remorsePopup }

    Connections {
        target: rustrx
        // another account shown from the Account tab's pulley: its settings
        onShownAccountChanged: {
            ownTimeZone = ""
            displayName = ""
            ownAvatar = ""
            recoveryResult = ""
            recoveryError = ""
            shownKey = ""
            resetApprovalUrl = ""
            rustrx.command({ cmd: "profile" })
            rustrx.command({ cmd: "storage_info" })
        }
        onStorageInfo: page.storage = info
        onProfile: {
            ownTimeZone = profile.time_zone || ""
            displayName = profile.display_name || ""
            ownAvatar = profile.avatar_path || ""
            ownAvatarVersion = profile.avatar_v || 0
        }
        onRecoveryDone: {
            recoveryError = ""
            //% "Encrypted messages restored. Rooms fill in as keys arrive."
            recoveryResult = qsTrId("rustrx-la-restored")
        }
        onIdentityResetApproval: {
            recoveryError = ""
            resetApprovalUrl = url
            //% "Approve the reset on your server's page in the browser (within two minutes). If it did not open, use the buttons above."
            recoveryResult = qsTrId("rustrx-la-reset-approve")
        }
        onRecoveryKey: {
            recoveryError = ""
            resetApprovalUrl = ""
            //% "Backup is on. Write this recovery key down and keep it safe; it is shown only now. Tap it to copy."
            recoveryResult = qsTrId("rustrx-la-key-shown")
            shownKey = key
            keyLater.start()
        }
        onErrorOccurred: {
            if (cmd === "recovery_recover" || cmd === "recovery_enable" || cmd === "recovery_reset" || cmd === "identity_reset") {
                recoveryResult = ""
                recoveryError = app.friendlyError(cmd, message)
            }
        }
    }
}
