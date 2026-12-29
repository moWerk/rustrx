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

// Settings, Privacy: what others learn from Rustrx and who may reach one,
// in short groups under plain headers as Jolla's own settings pages have
// them (reports/settings-review-2026-11-18/privacy-layout-B.md): what goes
// out to the people in one's rooms, then what one's own screen shows, then
// who gets through.
SilicaFlickable {
    id: tab

    property Item settings

    contentHeight: column.height
    Component.onCompleted: {
        takeJump()
        rustrx.command({ cmd: "invite_rules" })
    }

    // the server's invite rule (MSC4380): shown only where the server
    // offers it; the local switch for strangers stays for every server
    property var inviteRules: ({})
    Connections {
        target: rustrx
        onInviteRules: tab.inviteRules = rules
        onErrorOccurred: if (cmd === "set_invite_rules") rustrx.command({ cmd: "invite_rules" })
    }

    // a settings search result on this tab (SettingsPage.jumpTo): shown
    // and lit once the tab has laid out
    function takeJump() {
        if (!settings || settings.jumpFile !== "PrivacyTab.qml" || !settings.jumpKey.length) return
        var key = settings.jumpKey
        settings.jumpKey = ""
        searchJump.go(key)
    }
    Connections { target: settings; onJumpKeyChanged: tab.takeJump() }
    SettingsJump { id: searchJump; flickable: tab; covered: settings.tabTop(tab) }

    Column {
        id: column
        width: parent.width
        spacing: Theme.paddingMedium

        // below the tab bar, as on every tab (SettingsPage.tabTop)
        Item { width: 1; height: settings.tabTop(tab) }

        // the way into the settings search (the author's spec, 12-01)

        // restricted mode (0.9.7, MSC4153; one for the whole app, in
        // Rustrx's own file): room keys only to devices their owner
        // verified, their messages only, this phone verified to send, and
        // the lax settings off (each says so). Offered only with every
        // store encrypted (rustrx.restrictedAvailable); changing it builds
        // the accounts' clients anew (src/Rustrx.cpp applyRestricted)
        //% "Encryption"
        SectionHeader { text: qsTrId("rustrx-se-encryption") }

        TextSwitch {
            objectName: "restricted-mode"
            //: Settings > Privacy: the switch for MSC4153's stricter encryption
            //% "Restricted mode"
            text: qsTrId("rustrx-la-restricted-mode")
            description: rustrx.restrictedAvailable || rustrx.restrictedMode
                         //: under the switch Restricted mode
                         //% "Your messages are encrypted only for devices their owners verified, and messages from other devices are not shown. This phone must be verified to send. Settings that weaken the protection are turned off."
                         ? qsTrId("rustrx-la-restricted-mode-hint")
                         //: under the switch Restricted mode, greyed out: the phone keeps an account's data unencrypted (no Sailfish Secrets)
                         //% "Needs every account's data on this phone encrypted with Sailfish Secrets."
                         : qsTrId("rustrx-la-restricted-mode-unavailable")
            enabled: rustrx.restrictedAvailable || rustrx.restrictedMode
            checked: rustrx.restrictedMode
            automaticCheck: false
            onClicked: app.settings.restrictedMode = !rustrx.restrictedMode
        }

        //% "Read receipts"
        SectionHeader { text: qsTrId("rustrx-se-receipts") }

        TextSwitch {
            objectName: "send-receipts"
            //% "Send read receipts"
            text: qsTrId("rustrx-la-send-receipts")
            //% "Others see how far you have read. When off, only your own devices know."
            description: qsTrId("rustrx-la-send-receipts-hint")
            checked: app.sendReceipts
            automaticCheck: false
            onClicked: app.sendReceipts = !app.sendReceipts
        }

        TextSwitch {
            objectName: "read-when-shown"
            //% "Mark messages as read only when they have been shown"
            text: qsTrId("rustrx-la-read-when-shown")
            //% "Messages count as read as they come into view, and the unread count goes down with them. Off: opening a room is enough."
            description: qsTrId("rustrx-la-read-as-shown-hint")
            checked: app.readWhenShown
            automaticCheck: false
            onClicked: app.readWhenShown = !app.readWhenShown
        }

        // sends nothing, but belongs with the receipts
        TextSwitch {
            objectName: "show-read-by"
            //% "Show who has read a message"
            text: qsTrId("rustrx-la-show-read-by")
            //% "Each person shows at the last message they have read: as names, pictures or both (Settings > App > Chat view, Read by markers)."
            description: qsTrId("rustrx-la-show-read-by-hint2")
            checked: app.showReadBy
            automaticCheck: false
            onClicked: app.showReadBy = !app.showReadBy
        }

        //% "Activity"
        SectionHeader { text: qsTrId("rustrx-se-activity") }

        TextSwitch {
            objectName: "send-typing"
            //% "Show others that I am typing"
            text: qsTrId("rustrx-la-send-typing")
            checked: app.sendTyping
            automaticCheck: false
            onClicked: app.sendTyping = !app.sendTyping
        }

        // it depends on the switch above: its toggle in line with that
        // one's text, as the emoji field under the notification switches
        TextSwitch {
            objectName: "typing-hint"
            leftMargin: Theme.horizontalPageMargin + Theme.itemSizeExtraSmall
                        + (palette.colorScheme === Theme.DarkOnLight ? Theme.paddingMedium : 0)
            //% "Say so under the message field"
            text: qsTrId("rustrx-la-typing-hint")
            //% "A line under the field reminds you that the room sees you typing."
            description: qsTrId("rustrx-la-typing-hint-hint")
            enabled: app.sendTyping
            checked: app.typingHint
            automaticCheck: false
            onClicked: app.typingHint = !app.typingHint
        }

        TextSwitch {
            objectName: "show-online"
            //% "Show me as online"
            text: qsTrId("rustrx-la-show-online")
            //% "Others see when you are online and last active, where the server shows it (matrix.org does not)."
            description: qsTrId("rustrx-la-show-online-hint")
            checked: app.showOnline
            automaticCheck: false
            // every account: one switch for all of them (Service.qml sends it)
            onClicked: app.showOnline = !app.showOnline
        }

        // a card under a link: the server fetches the page, so it learns the
        // link (the author's ask, 0.8.7); the core checks the room again.
        // Restricted mode: never in encrypted rooms, so Everywhere shows as
        // Unencrypted rooms only and is not taken (the chosen value kept)
        ChoiceBox {
            id: previewsBox
            objectName: "link-previews"
            //% "Link previews"
            label: qsTrId("rustrx-la-link-previews")
            value: rustrx.restrictedMode && app.settings.linkPreviews === "everywhere" ? "unencrypted" : app.settings.linkPreviews
            choices: [{
                //% "Off"
                value: "off", text: qsTrId("rustrx-me-link-previews-off"),
                //% "Links show as text only."
                hint: qsTrId("rustrx-la-link-previews-off-hint")
            }, {
                //% "Unencrypted rooms only"
                value: "unencrypted", text: qsTrId("rustrx-me-link-previews-unencrypted"),
                //% "A card with the page's title and picture under a link, in rooms without encryption. Your server fetches the page, so it learns the link."
                hint: qsTrId("rustrx-la-link-previews-unencrypted-hint")
            }, {
                //% "Everywhere"
                value: "everywhere", text: qsTrId("rustrx-me-link-previews-everywhere"),
                //% "Also in encrypted rooms. Your server fetches each page, so it learns the links sent to you there, which the encryption otherwise keeps from it."
                hint: !rustrx.restrictedMode ? qsTrId("rustrx-la-link-previews-everywhere-hint") : qsTrId("rustrx-la-not-in-restricted")
            }]
            onChosen: {
                if (rustrx.restrictedMode && value === "everywhere") previewsBox.revert(qsTrId("rustrx-la-not-in-restricted"))
                else app.settings.linkPreviews = value
            }
        }

        //% "Pictures and videos"
        SectionHeader { text: qsTrId("rustrx-se-pictures-videos") }

        // what a picture or video says about itself: place, time, camera
        // (src/Exif.h, Png.h, Mp4.h); a downscaled picture is drawn anew
        // and keeps nothing at any level
        ChoiceBox {
            id: metadataBox
            objectName: "metadata-level"
            //% "Leave out when sending"
            label: qsTrId("rustrx-la-metadata-level")
            // restricted mode: all of it, greyed and saying so; the chosen
            // level kept for after (src/Media.cpp)
            enabled: !rustrx.restrictedMode
            value: Math.max(0, Math.min(2, rustrx.metadataLevel))
            choices: [{
                //% "Nothing"
                value: 0, text: qsTrId("rustrx-me-metadata-keep"),
                //% "Pictures and videos go as the camera saved them, with the place and time they were taken."
                hint: !rustrx.restrictedMode ? qsTrId("rustrx-la-metadata-keep-hint") : qsTrId("rustrx-la-not-in-restricted")
            }, {
                //% "The location"
                value: 1, text: qsTrId("rustrx-me-metadata-location"),
                //% "Where a picture or video was taken goes; the rest stays (time, camera, which way up)."
                hint: !rustrx.restrictedMode ? qsTrId("rustrx-la-metadata-location-hint") : qsTrId("rustrx-la-not-in-restricted")
            }, {
                //% "All metadata"
                value: 2, text: qsTrId("rustrx-me-metadata-all"),
                //% "Pictures and videos leave without the place and time they were taken, the camera and anything else it noted, only which way up they are."
                hint: !rustrx.restrictedMode ? qsTrId("rustrx-la-metadata-all-hint") : qsTrId("rustrx-la-not-in-restricted")
            }]
            onChosen: rustrx.metadataLevel = value
        }

        //% "Calls"
        SectionHeader { text: qsTrId("rustrx-se-calls") }

        TextSwitch {
            objectName: "relay-only"
            //% "Calls only through a relay"
            text: qsTrId("rustrx-la-relay-only")
            //% "The other side sees your server's relay instead of your phone's internet address. Needs a relay on your server (most have one); without it calls do not connect. The sound may lag a little more."
            description: qsTrId("rustrx-la-relay-only-hint")
            checked: rustrx.callsRelayOnly
            automaticCheck: false
            onClicked: rustrx.callsRelayOnly = !rustrx.callsRelayOnly
        }

        // classic calls where the server has no relay (D3, off by default)
        TextSwitch {
            objectName: "fallback-stun"
            //: Settings > Privacy > Calls; turn.matrix.org is a name, not translated
            //% "Fallback call assist (turn.matrix.org)"
            text: qsTrId("rustrx-la-fallback-stun")
            //% "When your server has no relay, direct calls ask turn.matrix.org for your phone's internet address, so they can connect. That server learns the address. Has no effect while Calls only through a relay is on."
            description: qsTrId("rustrx-la-fallback-stun-hint")
            checked: rustrx.callsFallbackStun
            automaticCheck: false
            onClicked: rustrx.callsFallbackStun = !rustrx.callsFallbackStun
        }

        // what anyone holding or seeing the phone learns
        //% "Screen"
        SectionHeader { text: qsTrId("rustrx-se-screen") }

        TextSwitch {
            objectName: "notify-text"
            //% "Message text in notifications"
            text: qsTrId("rustrx-la-notify-text")
            //% "When off, a notification only says how many messages arrived."
            description: qsTrId("rustrx-la-notify-text-hint")
            checked: service.notifyText
            automaticCheck: false
            onClicked: service.notifyText = !service.notifyText
        }

        TextSwitch {
            objectName: "chat-details"
            //% "Chat names outside Rustrx"
            text: qsTrId("rustrx-la-chat-details")
            //% "Notifications and the cover name the chat, who wrote and who is calling. Off: only Rustrx, the counts and “Call”."
            description: qsTrId("rustrx-la-chat-details-hint2")
            checked: service.chatDetails
            automaticCheck: false
            onClicked: service.chatDetails = !service.chatDetails
        }

        // the phone's own unlock for Rustrx (harbour-rustrx.qml, src/AppLock.h):
        // turned on only after the phone said yes once, so a prompt that
        // never comes cannot lock one out
        TextSwitch {
            objectName: "app-lock"
            readonly property bool possible: app.appLockService.available && app.appLockService.codeSet
            //% "Lock Rustrx"
            text: qsTrId("rustrx-la-app-lock")
            //% "Rustrx asks for the phone's security code or fingerprint once, when it starts."
            description: possible || app.settings.appLock ? qsTrId("rustrx-la-app-lock-hint2")
                //% "Needs a security code on the phone (Settings, Device lock)."
                : app.appLockService.available ? qsTrId("rustrx-la-app-lock-no-code")
                //% "This phone does not let Rustrx ask for the security code."
                : qsTrId("rustrx-la-app-lock-unavailable")
            enabled: possible || app.settings.appLock
            checked: app.settings.appLock
            busy: app.appLockTurningOn
            automaticCheck: false
            onClicked: {
                if (app.settings.appLock) app.settings.appLock = false
                else app.turnOnAppLock()
            }
        }

        // it depends on the switch above: indented as "Say so under the
        // message field" under typing
        TextSwitch {
            objectName: "app-lock-idle"
            leftMargin: Theme.horizontalPageMargin + Theme.itemSizeExtraSmall
                        + (palette.colorScheme === Theme.DarkOnLight ? Theme.paddingMedium : 0)
            //% "Lock after 30 sec idle"
            text: qsTrId("rustrx-la-app-lock-idle")
            //% "Asks again when Rustrx was out of sight for 30 seconds: in the background, under another app or with the screen off."
            description: qsTrId("rustrx-la-app-lock-idle-hint")
            enabled: app.settings.appLock
            checked: app.settings.appLockIdle
            automaticCheck: false
            onClicked: app.settings.appLockIdle = !app.settings.appLockIdle
        }

        //% "People"
        SectionHeader { text: qsTrId("rustrx-se-people") }

        TextSwitch {
            objectName: "stranger-invites"
            //% "Invitations from strangers"
            text: qsTrId("rustrx-la-stranger-invites")
            //% "A banner and the picture for invitations from people you share no room with. Off: they wait quietly in the list."
            description: qsTrId("rustrx-la-stranger-invites-hint")
            checked: app.strangerInvites
            automaticCheck: false
            onClicked: app.strangerInvites = !app.strangerInvites
        }

        // MSC4278 invite_avatars, shared with other clients through the
        // account data: off, the core does not fetch them (sync.rs)
        TextSwitch {
            objectName: "invite-avatars"
            //: settings switch: the pictures of invited rooms and people
            //% "Pictures in invitations"
            text: qsTrId("rustrx-la-invite-avatars")
            //% "The picture of a room or person that invites you. Off: it is not loaded. Shared with your other devices."
            description: qsTrId("rustrx-la-invite-avatars-hint")
            checked: app.inviteAvatars
            automaticCheck: false
            onClicked: app.setInviteAvatars(!app.inviteAvatars)
        }

        // every invitation turned away by the server itself, before any
        // device sees it (m.invite_permission_config "block")
        TextSwitch {
            objectName: "block-invites"
            visible: tab.inviteRules.supported === true
            //: Settings > Privacy: the server turns away every invitation to this account (MSC4380)
            //% "Block all invitations"
            text: qsTrId("rustrx-la-block-invites")
            //: under Block all invitations
            //% "Your server turns every invitation away before it reaches you, on all your devices."
            description: qsTrId("rustrx-la-block-invites-hint")
            checked: tab.inviteRules.block === true
            automaticCheck: false
            onClicked: rustrx.command({ cmd: "set_invite_rules", block: !checked })
        }

        LinkRow {
            objectName: "ignored"
            //% "Ignored users"
            text: qsTrId("rustrx-bt-ignored")
            onClicked: pageStack.push(Qt.resolvedUrl("../IgnoredPage.qml"))
        }

        Item { width: 1; height: Theme.paddingLarge }
    }

    VerticalScrollDecorator { }
}
