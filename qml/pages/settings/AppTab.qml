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
import "../../components"
import "../../hidden-kinds.js" as HiddenKinds

// Settings, App: notifications (the app-wide ones; the account's are on
// Account), then by where a setting takes effect: the chat view, the room
// and channel lists, the whole app, and storage and bandwidth last.
SilicaFlickable {
    id: tab

    property Item settings
    contentHeight: column.height

    // asked from Account's note on kept pictures: down to the storage, once
    // the tab has laid out
    function takeScroll() {
        if (!settings || settings.scrollToEnd !== "app") return
        settings.scrollToEnd = ""
        settle.restart()
    }
    Component.onCompleted: { takeScroll(); takeJump() }
    Connections { target: settings; onScrollToEndChanged: tab.takeScroll() }
    Timer {
        id: settle
        interval: Tunables.tabSettleMs
        onTriggered: {
            toEnd.to = Math.max(tab.originY, tab.contentHeight - tab.height + tab.originY)
            toEnd.restart()
        }
    }
    NumberAnimation { id: toEnd; target: tab; property: "contentY"; duration: Tunables.sectionScrollMs; easing.type: Easing.InOutQuad }

    // a settings search result on this tab (SettingsPage.jumpTo): shown
    // and lit once the tab has laid out
    function takeJump() {
        if (!settings || settings.jumpFile !== "AppTab.qml" || !settings.jumpKey.length) return
        var key = settings.jumpKey
        settings.jumpKey = ""
        searchJump.go(key)
    }
    Connections { target: settings; onJumpKeyChanged: tab.takeJump() }
    SettingsJump { id: searchJump; flickable: tab; covered: settings.tabTop(tab) }

    Column {
        id: column
        width: parent.width
        // room between the buttons and the texts around them
        spacing: Theme.paddingMedium

        // below the tab bar, as on every tab (SettingsPage.tabTop)
        Item { width: 1; height: settings.tabTop(tab) }

        // the way into the settings search (the author's spec, 12-01)

        //% "Notifications"
        SectionHeader { text: qsTrId("rustrx-se-notifications") }

        // When Rustrx is closed, one of three: push through a UnifiedPush
        // distributor (Foghorn; nothing kept running), the background
        // stand-in (kept running and syncing), or nothing. Until chosen:
        // push where a distributor is installed, else the stand-in
        // (app.applyClosedMode). Push is only offered with a distributor.
        ChoiceBox {
            id: closedBox
            objectName: "closed-mode"
            readonly property string mode: rustrx.push.available && rustrx.push.enabled ? "push"
                                           : rustrx.background ? "background" : "off"
            //% "When Rustrx is closed"
            label: qsTrId("rustrx-la-closed-mode")
            value: mode
            // push only with a distributor; each mode says what it means
            choices: (rustrx.push.available ? [{
                //% "Push notifications"
                value: "push", text: qsTrId("rustrx-la-push"),
                hint: !rustrx.push.registered && !rustrx.push.blocked
                      ? (rustrx.push.refused
                         //: push hint: the distributor dropped the registration and refused a new one
                         //% "The distributor dropped Rustrx's push registration and refused a new one. Rustrx keeps running in the background and asks again at its next start."
                         ? qsTrId("rustrx-la-push-refused")
                         //: push hint: the distributor dropped the registration (e.g. another push server chosen), a new one is asked for
                         //% "The distributor dropped Rustrx's push registration, maybe for another push server. Until a new one is in, Rustrx keeps running in the background."
                         : qsTrId("rustrx-la-push-waiting"))
                      : rustrx.push.active
                      //: %1 the push gateway's host
                      //% "Through Foghorn and %1: nothing of Rustrx keeps running. The gateway and the push server see when a message comes and for which room, never what it says."
                      ? qsTrId("rustrx-la-push-active").arg(rustrx.push.gatewayHost)
                      : rustrx.push.blocked
                      //: push hint, shown in red: another app owns the push connector's bus name
                      //% "Another app holds Rustrx's push name, so push is paused. Until it lets go, Rustrx keeps running in the background."
                      ? qsTrId("rustrx-la-push-blocked")
                      //: %1 what push is doing (registering, waiting for an address, an error)
                      //% "Setting up: %1"
                      : qsTrId("rustrx-la-push-setting-up").arg(rustrx.push.status || "…")
            }] : []).concat([{
                //% "Keep running in the background"
                value: "background", text: qsTrId("rustrx-la-background"),
                //% "Rustrx starts with the phone and stays connected without a window, shown by a line in the events view: tap it to open Rustrx, or quit it there. While the phone sleeps it checks for messages every five minutes."
                hint: qsTrId("rustrx-la-background-hint") + (rustrx.push.available ? ""
                      //% " Push needs no running Rustrx: install a UnifiedPush distributor such as Foghorn (OpenRepos)."
                      : qsTrId("rustrx-la-push-none-short"))
            }, {
                //% "No notifications"
                value: "off", text: qsTrId("rustrx-la-closed-off"),
                //% "Notifications only while Rustrx is open."
                hint: qsTrId("rustrx-la-closed-off-hint")
            }])
            onChosen: {
                // a choice made while push was not on offer is not a choice
                // against it: a distributor installed later takes over
                app.closedModeWithPush = rustrx.push.available
                app.closedMode = value
                app.applyClosedMode()
            }
            // the warning that another app holds the push name in red (the
            // author, audit 0.8.4 IPC2); else ValueButton's own colours
            descriptionColor: rustrx.push.blocked && currentIndex >= 0 && currentIndex < choices.length
                              && choices[currentIndex].value === "push"
                              ? Theme.errorColor : (down ? palette.secondaryHighlightColor : palette.secondaryColor)
        }

        // only with push, the pause's subject (#8): the stand-in and no
        // notifications never pause
        TextSwitch {
            objectName: "push-pause"
            visible: rustrx.push.available && rustrx.push.enabled
            //% "Pause the connection while out of view"
            text: qsTrId("rustrx-la-push-pause")
            //% "An open Rustrx stops its own connection a minute after it leaves the front (a cover, or the screen off) and lets push bring the messages. This saves battery. When off, an open Rustrx stays connected all the time."
            description: qsTrId("rustrx-la-push-pause-hint")
            checked: rustrx.pushPause
            automaticCheck: false
            onClicked: rustrx.pushPause = !rustrx.pushPause
        }

        TextSwitch {
            objectName: "notify-reply"
            //% "Reply in notifications"
            text: qsTrId("rustrx-la-notify-reply")
            //% "A Reply button that opens a text field in the notification."
            description: qsTrId("rustrx-la-notify-reply-hint")
            checked: service.notifyReply
            automaticCheck: false
            onClicked: service.notifyReply = !service.notifyReply
        }

        TextSwitch {
            objectName: "notify-reactions"
            //% "Emoji replies in notifications"
            text: qsTrId("rustrx-la-notify-reactions")
            //% "Three emoji as buttons, to react to the latest message."
            description: qsTrId("rustrx-la-notify-reactions-hint")
            checked: service.notifyReactions
            automaticCheck: false
            onClicked: service.notifyReactions = !service.notifyReactions
        }

        TextField {
            objectName: "notify-emoji"
            visible: service.notifyReactions
            width: parent.width
            // in line with the switches' texts above (Silica TextSwitch:
            // its toggle, then the label)
            textLeftMargin: Theme.horizontalPageMargin - Theme.paddingLarge + Theme.itemSizeExtraSmall
                            + (palette.colorScheme === Theme.DarkOnLight ? Theme.paddingMedium : 0)
            //% "Up to three emoji, with spaces between"
            label: qsTrId("rustrx-la-notify-emoji")
            placeholderText: label
            text: service.notifyEmoji
            inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
            EnterKey.iconSource: "image://theme/icon-m-enter-close"
            EnterKey.onClicked: focus = false
            onActiveFocusChanged: if (!activeFocus) service.notifyEmoji = text.trim()
        }

        TextSwitch {
            objectName: "notify-joins"
            //% "Notify on joins to your rooms"
            text: qsTrId("rustrx-la-notify-joins")
            //% "When someone joins a room where you are a moderator or admin."
            description: qsTrId("rustrx-la-notify-joins-hint")
            checked: service.notifyJoins
            automaticCheck: false
            onClicked: service.notifyJoins = !service.notifyJoins
        }

        // the sounds of rings and messages: the phone's (Settings > Sounds)
        // unless one of its tones is chosen here; a room can have its own
        // (its page). Kept on this phone (Service.toneFor)
        ToneButton {
            objectName: "ringtone"
            //: App settings: the sound of a call that rings
            //% "Ringtone"
            label: qsTrId("rustrx-la-ringtone")
            //: App settings, Ringtone and Message sound: the phone's own sound (Settings > Sounds) plays
            //% "As on the phone"
            defaultText: qsTrId("rustrx-la-tone-phone")
            file: app.settings.ringtone
            onChosen: app.settings.ringtone = file
        }
        ToneButton {
            objectName: "message-sound"
            //: App settings: the sound of a new message's notification
            //% "Message sound"
            label: qsTrId("rustrx-la-message-tone")
            defaultText: qsTrId("rustrx-la-tone-phone")
            file: app.settings.messageTone
            onChosen: app.settings.messageTone = file
        }

        // only with the background stand-in, the line's subject
        TextSwitch {
            objectName: "background-line"
            visible: rustrx.background
            //% "Show the background line"
            text: qsTrId("rustrx-la-background-line")
            //% "The line in the events view while Rustrx runs in the background. Without it, Rustrx runs unseen: open it from its icon, and switch background mode off to end it."
            description: qsTrId("rustrx-la-background-line-hint")
            checked: service.showBackgroundLine
            automaticCheck: false
            onClicked: service.showBackgroundLine = !service.showBackgroundLine
        }

        // then by where a setting takes effect (the author's sorting, 12-08):
        // the chat, the room and channel lists, the whole app, storage last
        //% "Chat view"
        SectionHeader { text: qsTrId("rustrx-se-chat-view") }

        // the avatars' corners, from square to a circle, with one's own
        // picture beside it as it will look
        Item {
            width: parent.width
            height: Math.max(cornerSlider.height, cornerPreview.height)
            Slider {
                id: cornerSlider
                objectName: "avatar-corners"
                anchors { left: parent.left; right: cornerPreview.left; verticalCenter: parent.verticalCenter }
                //% "Avatar corners"
                label: qsTrId("rustrx-la-avatar-corners")
                minimumValue: 0
                maximumValue: 50
                stepSize: 5
                valueText: value >= maximumValue
                           //% "Round"
                           ? qsTrId("rustrx-la-avatar-round")
                           : value <= minimumValue
                             //% "Square"
                             ? qsTrId("rustrx-la-avatar-square")
                             : Math.round(value * 2) + " %"
                Component.onCompleted: value = app.avatarCorners
                onValueChanged: if (Math.round(value) !== app.avatarCorners) app.avatarCorners = Math.round(value)
            }
            OwnAvatar {
                id: cornerPreview
                anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                width: Theme.iconSizeLarge
                height: width
                path: settings.ownAvatar
                version: settings.ownAvatarVersion
                name: settings.displayName
            }
        }

        // the chat's text size (app.chatScale), each step by its name
        Slider {
            objectName: "chat-text-size"
            width: parent.width
            //% "Chat text size"
            label: qsTrId("rustrx-la-chat-text-size")
            minimumValue: 40
            maximumValue: 120
            stepSize: 10
            // the names from the smallest step to the largest, in one list
            readonly property var names: [
                //: a playful name for the smallest chat text size (40 %)
                //% "Microscopic"
                qsTrId("rustrx-la-text-size-40"),
                //: a playful name for a chat text size (50 %)
                //% "Minuscule"
                qsTrId("rustrx-la-text-size-50"),
                //: a playful name for a chat text size (60 %)
                //% "Tiny"
                qsTrId("rustrx-la-text-size-60"),
                //: a playful name for a chat text size (70 %)
                //% "Little"
                qsTrId("rustrx-la-text-size-70"),
                //: a playful name for a chat text size (80 %)
                //% "Small"
                qsTrId("rustrx-la-text-size-80"),
                //: a playful name for a chat text size (90 %)
                //% "Normal"
                qsTrId("rustrx-la-text-size-90"),
                //: the name of the default chat text size (100 %), among playful ones
                //% "Large"
                qsTrId("rustrx-la-text-size-100"),
                //: a playful name for a chat text size (110 %)
                //% "Huge"
                qsTrId("rustrx-la-text-size-110"),
                //: a playful name for the largest chat text size (120 %)
                //% "Gigantic"
                qsTrId("rustrx-la-text-size-120")
            ]
            valueText: names[Math.max(0, Math.min(names.length - 1, Math.round((value - minimumValue) / stepSize)))]
            // written only once it shows the setting: before, the value
            // is pulled up to the minimum, which is no choice of the user's
            property bool loaded
            Component.onCompleted: { value = app.settings.chatTextSize; loaded = true }
            onValueChanged: if (loaded && Math.round(value) !== app.settings.chatTextSize) app.settings.chatTextSize = Math.round(value)
        }

        // off: messages as their plain text, no formatting, pills or custom
        // emoji (TimelineModel plainText; FluffyChat's renderHtml)
        TextSwitch {
            objectName: "formatted-messages"
            //: settings switch: messages show their formatting (bold, links, lists)
            //% "Show formatting"
            text: qsTrId("rustrx-la-formatted-messages")
            //% "Bold, lists, quotes and pills in messages. When off, messages show their plain text."
            description: qsTrId("rustrx-la-formatted-messages-hint")
            checked: app.settings.formattedMessages
            automaticCheck: false
            onClicked: app.settings.formattedMessages = !app.settings.formattedMessages
        }

        TextSwitch {
            objectName: "typing-above-input"
            //% "Show who is typing above the message field"
            text: qsTrId("rustrx-la-typing-above-input")
            //% "Off: show the typing indicator in the room header."
            description: qsTrId("rustrx-la-typing-above-input-hint")
            checked: app.typingIndicatorAboveInput
            automaticCheck: false
            onClicked: app.typingIndicatorAboveInput = !app.typingIndicatorAboveInput
        }

        // how the readers show (read-markers.js); whether they show at all
        // is Privacy's "Show who has read a message" (the author's spec, 12-02)
        ChoiceBox {
            objectName: "read-markers"
            //: settings choice: how the people who have read a message are shown
            //% "Read by markers"
            label: qsTrId("rustrx-la-read-markers")
            //: under the choice; the switch named is in Settings > Privacy
            //% "Names in the message's time line, small round pictures beside the message, or both. Shown only while Show who has read a message is on."
            description: qsTrId("rustrx-la-read-markers-hint")
            value: app.settings.readMarkers === "text" || app.settings.readMarkers === "avatars" ? app.settings.readMarkers : "both"
            choices: [
                //: the read by markers choice: the names in the time line
                //% "Text"
                { value: "text", text: qsTrId("rustrx-me-read-markers-text") },
                //: the read by markers choice: the round pictures beside the message
                //% "Avatars"
                { value: "avatars", text: qsTrId("rustrx-me-read-markers-avatars") },
                //: the read by markers choice: both
                //% "Text & avatars"
                { value: "both", text: qsTrId("rustrx-me-read-markers-both") }
            ]
            onChosen: app.settings.readMarkers = value
        }

        // membership and room changes out of the chat (the author's ask,
        // 0.8.6); kicks and bans stay (the core's hidden_change)
        TextSwitch {
            objectName: "hide-changes"
            //% "Hide joins, leaves and changes"
            text: qsTrId("rustrx-la-hide-changes")
            //% "Joins, leaves, invitations, new names and pictures of members, and changes of a room's name, picture and topic stay out of the chat. Removals and bans still show. From the next time a room opens."
            description: qsTrId("rustrx-la-hide-changes-hint")
            checked: app.settings.hideChanges
            automaticCheck: false
            onClicked: app.settings.hideChanges = !app.settings.hideChanges
        }
        // which kinds it hides (the author, 12-07: per type, and per room
        // on the room's page); all of them by default, as before
        TextSwitch {
            objectName: "hide-joins"
            visible: app.settings.hideChanges
            //: under Hide joins, leaves and changes: the kind of change: members joining and leaving
            //% "Joins and leaves"
            text: qsTrId("rustrx-la-hide-joins")
            checked: HiddenKinds.parse(app.settings.hideKinds).indexOf("joins") >= 0
            automaticCheck: false
            onClicked: app.settings.hideKinds = HiddenKinds.toggled(app.settings.hideKinds, "joins")
        }
        TextSwitch {
            objectName: "hide-invites"
            visible: app.settings.hideChanges
            //: under Hide joins, leaves and changes: the kind of change: invitations and their answers
            //% "Invitations"
            text: qsTrId("rustrx-la-hide-invites")
            checked: HiddenKinds.parse(app.settings.hideKinds).indexOf("invites") >= 0
            automaticCheck: false
            onClicked: app.settings.hideKinds = HiddenKinds.toggled(app.settings.hideKinds, "invites")
        }
        TextSwitch {
            objectName: "hide-knocks"
            visible: app.settings.hideChanges
            //: under Hide joins, leaves and changes: the kind of change: requests to join (knocks) and their answers
            //% "Requests to join"
            text: qsTrId("rustrx-la-hide-knocks")
            checked: HiddenKinds.parse(app.settings.hideKinds).indexOf("knocks") >= 0
            automaticCheck: false
            onClicked: app.settings.hideKinds = HiddenKinds.toggled(app.settings.hideKinds, "knocks")
        }
        TextSwitch {
            objectName: "hide-profiles"
            visible: app.settings.hideChanges
            //: under Hide joins, leaves and changes: the kind of change: a member's new display name or picture
            //% "Names and pictures of members"
            text: qsTrId("rustrx-la-hide-profiles")
            checked: HiddenKinds.parse(app.settings.hideKinds).indexOf("profiles") >= 0
            automaticCheck: false
            onClicked: app.settings.hideKinds = HiddenKinds.toggled(app.settings.hideKinds, "profiles")
        }
        TextSwitch {
            objectName: "hide-room"
            visible: app.settings.hideChanges
            //: under Hide joins, leaves and changes: the kind of change: the room's own name, picture and topic
            //% "The room's name, picture and topic"
            text: qsTrId("rustrx-la-hide-room")
            checked: HiddenKinds.parse(app.settings.hideKinds).indexOf("room") >= 0
            automaticCheck: false
            onClicked: app.settings.hideKinds = HiddenKinds.toggled(app.settings.hideKinds, "room")
        }

        // Element's chat effects, played over the room page (ChatEffect.qml)
        TextSwitch {
            objectName: "chat-effects"
            //% "Chat effects"
            text: qsTrId("rustrx-la-chat-effects")
            //% "Confetti, snow and the like over the chat when a new message brings them."
            description: qsTrId("rustrx-la-chat-effects-hint")
            checked: app.chatEffects
            automaticCheck: false
            onClicked: app.chatEffects = !app.chatEffects
        }

        // GIFs move while in view, once or on a loop (the author's ask,
        // 0.8); a tap and the full screen play them either way
        TextSwitch {
            objectName: "gif-autoplay"
            //% "Play GIFs in the chat"
            text: qsTrId("rustrx-la-gif-autoplay")
            //% "GIFs move while they are on the screen. When off, a tap plays one."
            description: qsTrId("rustrx-la-gif-autoplay-hint")
            checked: app.settings.gifAutoplay
            automaticCheck: false
            onClicked: app.settings.gifAutoplay = !app.settings.gifAutoplay
        }

        TextSwitch {
            objectName: "gif-loop"
            //% "Loop GIFs"
            text: qsTrId("rustrx-la-gif-loop")
            //% "When off, a GIF plays once and stops."
            description: qsTrId("rustrx-la-gif-loop-hint")
            checked: app.settings.gifLoop
            automaticCheck: false
            onClicked: app.settings.gifLoop = !app.settings.gifLoop
        }

        // pictures and videos fetched as they come into view, in direct
        // chats and private rooms only (MSC4278's), or at a tap (the author's ask,
        // 0.8.7); one's own always show (MessageDelegate.held)
        ChoiceBox {
            objectName: "media-autoload"
            //% "Load pictures and videos automatically"
            label: qsTrId("rustrx-la-media-autoload")
            value: app.settings.mediaAutoload
            choices: [{
                //% "Always"
                value: "always", text: qsTrId("rustrx-me-media-autoload-always"),
                //% "Pictures and videos load as they come into view."
                hint: qsTrId("rustrx-la-media-autoload-always-hint")
            }, {
                //% "In private rooms only"
                value: "private", text: qsTrId("rustrx-me-media-autoload-private"),
                //% "Direct chats and rooms that are not public. Elsewhere a tap loads a picture or video."
                hint: qsTrId("rustrx-la-media-autoload-private-hint")
            }, {
                //% "Never"
                value: "never", text: qsTrId("rustrx-me-media-autoload-never"),
                //% "A tap loads a picture or video. Your own always show."
                hint: qsTrId("rustrx-la-media-autoload-never-hint")
            }]
            // the shown choice's hint, then that it is shared (the author, M8)
            description: (currentIndex >= 0 && currentIndex < choices.length ? choices[currentIndex].hint + " " : "")
                         //% "Shared with your other devices."
                         + qsTrId("rustrx-la-media-autoload-shared")
            // also the account data's MSC4278 media_previews, which other
            // clients share (app.setMediaAutoload)
            onChosen: app.setMediaAutoload(value)
        }

        // Cinny's switch: off, the phone's emoji font draws emoji (src/Twemoji)
        TextSwitch {
            objectName: "twemoji"
            //: settings switch: emoji drawn as Twemoji pictures
            //% "Twemoji"
            text: qsTrId("rustrx-la-twemoji")
            //% "Emoji as Twemoji pictures, the same on every phone. When off, the phone's own emoji font draws them."
            description: qsTrId("rustrx-la-twemoji-hint")
            checked: app.settings.twemoji
            automaticCheck: false
            onClicked: app.settings.twemoji = !app.settings.twemoji
        }

        // FluffyChat's double tap; off keeps the double tap's reply
        TextSwitch {
            objectName: "double-tap-react"
            //: settings switch: a double tap on a message reacts instead of replying
            //% "Double tap reacts"
            text: qsTrId("rustrx-la-double-tap-react")
            //% "A double tap on a message adds ❤️ to it, a second one takes it back. When off, a double tap replies."
            description: qsTrId("rustrx-la-double-tap-react-hint")
            checked: app.settings.doubleTapReact
            automaticCheck: false
            onClicked: app.settings.doubleTapReact = !app.settings.doubleTapReact
        }

        // Element's autoReplaceEmoji (qml/emoticons.js), off by default
        TextSwitch {
            objectName: "emoji-replace"
            //: settings switch: typed emoticons like :) become emoji
            //% "Replace emoticons with emoji"
            text: qsTrId("rustrx-la-emoji-replace")
            //% ":) becomes 🙂, <3 becomes ❤️ and so on, once a space follows."
            description: qsTrId("rustrx-la-emoji-replace-hint")
            checked: app.settings.emojiReplace
            automaticCheck: false
            onClicked: app.settings.emojiReplace = !app.settings.emojiReplace
        }

        // what is typed goes with markdown; off: as typed (commands.js
        // parse; /spoiler keeps its own)
        TextSwitch {
            objectName: "send-markdown"
            //: settings switch: messages are sent with markdown formatting
            //% "Send with markdown"
            text: qsTrId("rustrx-la-send-markdown")
            //% "*Bold*, `code`, lists and links in what you type become formatting. When off, messages go exactly as typed."
            description: qsTrId("rustrx-la-send-markdown-hint")
            checked: app.settings.sendMarkdown
            automaticCheck: false
            onClicked: app.settings.sendMarkdown = !app.settings.sendMarkdown
        }

        // a hardware keyboard (the Pro¹-X slider): which key sends; off keeps
        // Enter a new line (src/ComposerKeys.h)
        ChoiceBox {
            objectName: "send-key"
            //: settings choice: which key on a hardware keyboard sends a message
            //% "Send with a hardware keyboard"
            label: qsTrId("rustrx-la-send-key")
            //: under the choice; Up is the arrow key
            //% "Enter sends only while the slide-out keyboard is open, Shift+Enter then starts a new line. Shift+Enter sends from any hardware keyboard, the slide-out one or a Bluetooth one. Up in an empty message field edits your last message."
            description: qsTrId("rustrx-la-send-key-hint2")
            value: app.settings.sendKey === "enter" || app.settings.sendKey === "shift" || app.settings.sendKey === "ctrl" ? app.settings.sendKey : ""
            choices: [
                //: the send key choice: Enter starts a new line, as on the screen keyboard
                //% "Off"
                { value: "", text: qsTrId("rustrx-me-send-key-off") },
                //% "Enter"
                { value: "enter", text: qsTrId("rustrx-me-send-key-enter") },
                //% "Shift+Enter"
                { value: "shift", text: qsTrId("rustrx-me-send-key-shift") },
                //% "Ctrl+Enter"
                { value: "ctrl", text: qsTrId("rustrx-me-send-key-ctrl") }
            ]
            onChosen: app.settings.sendKey = value
        }

        // which of a message's entries its long-press menu shows, and in
        // which order; the rest behind its More… (the author's ask, 0.8.5)
        LinkRow {
            objectName: "menu-order"
            //% "Longpress option order"
            text: qsTrId("rustrx-la-menu-order")
            onClicked: pageStack.push(Qt.resolvedUrl("MenuOrderPage.qml"))
        }

        //% "Room / Channel list"
        SectionHeader { text: qsTrId("rustrx-se-room-list") }

        ChoiceBox {
            objectName: "preview-lines"
            //% "Message preview"
            label: qsTrId("rustrx-la-preview-lines")
            //% "Lines of the last message under a room's name."
            description: qsTrId("rustrx-la-preview-lines-hint")
            value: Math.max(1, Math.min(3, app.previewLines))
            choices: [
                //% "1 line"
                { value: 1, text: qsTrId("rustrx-me-lines-1") },
                //% "2 lines"
                { value: 2, text: qsTrId("rustrx-me-lines-2") },
                //% "3 lines"
                { value: 3, text: qsTrId("rustrx-me-lines-3") }
            ]
            onChosen: app.previewLines = value
        }

        TextSwitch {
            objectName: "highlight-favs"
            // one name for them, Favs (the author: the tab bar's width; 0.8 audit)
            //: Favs is a name in Rustrx: keep it untranslated (the main tab bar's width depends on it).
            //% "Highlight Favs with new messages"
            text: qsTrId("rustrx-la-highlight-favs")
            //% "A Fav with something unread glows calmly in the lists, its star with it."
            description: qsTrId("rustrx-la-highlight-favs-hint")
            checked: app.highlightFavs
            automaticCheck: false
            onClicked: app.highlightFavs = !app.highlightFavs
        }

        TextSwitch {
            objectName: "separate-lists"
            //% "Separate People tab"
            text: qsTrId("rustrx-la-separate-lists")
            //% "Rooms and people as two tabs. When off, they share one list; the filter menu sorts and searches it."
            description: qsTrId("rustrx-la-separate-lists-hint")
            checked: app.separateLists
            automaticCheck: false
            onClicked: app.separateLists = !app.separateLists
        }

        TextSwitch {
            objectName: "separate-favs"
            //: Favs is a name in Rustrx: keep it untranslated (the main tab bar's width depends on it).
            //% "Favs tab"
            text: qsTrId("rustrx-la-separate-favs")
            //: Favs is a name in Rustrx: keep it untranslated (the main tab bar's width depends on it).
            //% "The Favs as a tab of their own. When off, “Favs on top” in the filter menu keeps them at hand."
            description: qsTrId("rustrx-la-separate-favs-hint")
            checked: app.separateFavs
            automaticCheck: false
            onClicked: app.separateFavs = !app.separateFavs
        }

        TextSwitch {
            objectName: "separate-spaces"
            //% "Spaces tab"
            text: qsTrId("rustrx-la-separate-spaces")
            //% "The spaces you are in (groups of rooms) as a tab: their rooms, joining them, asking to join, and requests to join them."
            description: qsTrId("rustrx-la-separate-spaces-hint")
            checked: app.separateSpaces
            automaticCheck: false
            onClicked: app.separateSpaces = !app.separateSpaces
        }

        // the spaces and tags whose rooms are hidden in the lists, and the
        // hidden spaces: the way back to them (0.9.3 E7)
        LinkRow {
            objectName: "hidden-lists"
            text: qsTrId("rustrx-he-hidden-lists")
            //% "Spaces and tags whose rooms stay out of the lists, on this phone."
            description: qsTrId("rustrx-la-hidden-lists-row")
            onClicked: pageStack.push(Qt.resolvedUrl("HiddenListsPage.qml"))
        }

        TextSwitch {
            objectName: "inbox-mentions"
            //% "Mentions in the inbox"
            text: qsTrId("rustrx-la-inbox-mentions-switch")
            //% "Messages that mention you wait in the inbox above the lists until you read them. Invitations and requests to join are always there."
            description: qsTrId("rustrx-la-inbox-mentions-switch-hint")
            checked: app.inboxMentions
            automaticCheck: false
            onClicked: app.inboxMentions = !app.inboxMentions
        }

        // several accounts: their rooms in one list (dodoradio's idea), each
        // marked with its account's colour unless that is switched off
        TextSwitch {
            objectName: "merged-view"
            visible: rustrx.accounts.length > 1
            //% "All accounts in one list"
            text: qsTrId("rustrx-la-merged-view")
            //% "The tabs show the rooms and people of every account together. A room opens in its own account."
            description: qsTrId("rustrx-la-merged-view-hint")
            checked: rustrx.mergedView
            automaticCheck: false
            onClicked: rustrx.mergedView = !rustrx.mergedView
        }

        TextSwitch {
            objectName: "colour-accounts"
            visible: rustrx.accounts.length > 1 && rustrx.mergedView
            //% "Colour-coded accounts"
            text: qsTrId("rustrx-la-colour-accounts")
            //% "Each account gets a colour, and its rooms carry it."
            description: qsTrId("rustrx-la-colour-accounts-hint")
            checked: rustrx.colourAccounts
            automaticCheck: false
            onClicked: rustrx.colourAccounts = !rustrx.colourAccounts
        }

        //% "General appearance & behaviour"
        SectionHeader { text: qsTrId("rustrx-se-general") }

        TextSwitch {
            objectName: "reopen-last"
            //% "Reopen the last chat"
            text: qsTrId("rustrx-la-reopen-last")
            //% "Rustrx starts in the room or chat that was open when it was closed."
            description: qsTrId("rustrx-la-reopen-last-hint")
            checked: app.reopenLast
            automaticCheck: false
            onClicked: app.reopenLast = !app.reopenLast
        }

        TextSwitch {
            objectName: "portrait-only"
            //% "Lock to portrait"
            text: qsTrId("rustrx-la-portrait-only")
            //% "Rustrx stays upright when the phone turns. Pictures and videos still turn with it, and so does everything while a slide-out keyboard is open."
            description: qsTrId("rustrx-la-portrait-only-hint2")
            checked: app.portraitOnly
            automaticCheck: false
            onClicked: app.portraitOnly = !app.portraitOnly
        }

        // off: a ring is its notification only, Rustrx stays where it is
        // (the author's opt-out of the full-screen ring)
        TextSwitch {
            objectName: "force-call-ui"
            //: settings switch; off: an incoming call rings as its notification only
            //% "Force Call UI in front on incoming calls"
            text: qsTrId("rustrx-la-force-call-ui")
            //% "When off, an incoming call shows only its notification. When on, the Call UI is forced in front of other running apps when a call comes in."
            description: qsTrId("rustrx-la-force-call-ui-hint")
            checked: app.settings.forceCallUi
            automaticCheck: false
            onClicked: app.settings.forceCallUi = !app.settings.forceCallUi
        }

        // other apps' music pauses while a call rings or runs (the
        // author's ask, 11-20; harbour-rustrx.qml holdMusic)
        TextSwitch {
            objectName: "pause-music"
            //: settings switch: other apps' music pauses during a call
            //% "Pause music during calls"
            text: qsTrId("rustrx-la-pause-music")
            //: under the switch Pause music during calls
            //% "Music and other players pause while a call rings or runs, and play again after it. Only what Rustrx paused plays again."
            description: qsTrId("rustrx-la-pause-music-hint")
            checked: app.settings.pauseMusicInCalls
            automaticCheck: false
            onClicked: app.settings.pauseMusicInCalls = !app.settings.pauseMusicInCalls
        }

        // Cinny's monochrome mode (0.9.3 I3): app.monochrome, the colours
        // turn into shades of the highlight at their sources
        // (app.senderColours, accountColour, okColour, favStarColour)
        TextSwitch {
            objectName: "monochrome"
            //: settings switch: every accent colour in shades of the ambience's highlight colour
            //% "Monochrome"
            text: qsTrId("rustrx-la-monochrome")
            //% "Names, accounts, checks and stars in shades of the ambience's highlight colour. Warnings and calls keep their colours."
            description: qsTrId("rustrx-la-monochrome-hint")
            checked: app.monochrome
            automaticCheck: false
            onClicked: app.monochrome = !app.monochrome
        }

        // what is sent and saved, and what Rustrx keeps on this phone
        //% "Storage & bandwidth"
        SectionHeader { text: qsTrId("rustrx-se-storage-bandwidth") }

        TextSwitch {
            objectName: "downscale"
            //% "Send smaller pictures"
            text: qsTrId("rustrx-la-downscale")
            //% "Photos larger than 2048 pixels are scaled down before sending."
            description: qsTrId("rustrx-la-downscale-hint")
            checked: rustrx.downscaleImages
            automaticCheck: false
            onClicked: rustrx.downscaleImages = !rustrx.downscaleImages
        }

        // re-encoded in the phone (src/Media.cpp shrinkVideo); the original
        // goes when that fails or the video is small enough already
        ChoiceBox {
            objectName: "video-tier"
            //% "Send smaller videos"
            label: qsTrId("rustrx-la-video-tier")
            //% "Smaller videos are sent as WebM. iPhone apps do not play WebM in the chat, they show it as a file."
            description: qsTrId("rustrx-la-video-tier-hint")
            value: Math.max(0, Math.min(4, rustrx.videoTier))
            choices: [
                //% "Original"
                { value: 0, text: qsTrId("rustrx-me-video-original") },
                //% "Large"
                { value: 1, text: qsTrId("rustrx-me-video-large") },
                //% "Medium"
                { value: 2, text: qsTrId("rustrx-me-video-medium") },
                //% "Small"
                { value: 3, text: qsTrId("rustrx-me-video-small") },
                //% "Tiny"
                { value: 4, text: qsTrId("rustrx-me-video-tiny") }
            ]
            onChosen: rustrx.videoTier = value
        }

        // received media into Pictures, Videos, Music, Documents or
        // Downloads by itself, opt in (doctorflynt's wish, 0.8.7); only
        // what comes after it went on, never one's own (the core's
        // auto_save.rs, src/SaveFolder.h); never a kind the opening check
        // refuses (Media::autoSaved): those only by hand (0.8.8, item 21)
        TextSwitch {
            objectName: "auto-save"
            //: settings switch: what others send is saved on the phone by itself
            //% "Save received media"
            text: qsTrId("rustrx-la-auto-save")
            //: under the switch Save received media
            //% "Pictures, videos, sounds and documents from others go to Pictures, Videos, Music, Documents or Downloads, from now on. Not saved: files over 20 MB, and kinds the phone's apps should not open, such as HEIC or TIFF pictures, archives and installers; Save in a message's menu still keeps those. Where pictures wait for a tap, they are saved once loaded. A room's page can say otherwise."
            description: !rustrx.restrictedMode ? qsTrId("rustrx-la-auto-save-hint") : qsTrId("rustrx-la-not-in-restricted")
            // restricted mode: off, greyed and saying so; the choice kept
            // for after (the core saves nothing then, auto_save.rs)
            enabled: !rustrx.restrictedMode
            checked: app.settings.autoSave && !rustrx.restrictedMode
            automaticCheck: false
            onClicked: app.settings.autoSave = !app.settings.autoSave
        }

        // the core's search index (search_index.rs): new messages always,
        // older ones of encrypted rooms by the backfill this switch turns
        // off, per account (kept in its store); none without the store's
        // key (an index of one run, no backfill)
        TextSwitch {
            objectName: "search-index"
            visible: settings.storage.index_on_disk === true
            //: settings switch: older messages of encrypted rooms are loaded into the search index while charging on Wi-Fi
            //% "Index older encrypted messages"
            text: qsTrId("rustrx-la-search-index")
            //: under the switch Index older encrypted messages
            //% "While the phone charges on Wi-Fi, older messages of encrypted rooms are loaded and added to an encrypted index on this phone, so the search finds them. New messages are indexed as they come. The search finds whole words in the index."
            description: qsTrId("rustrx-la-search-index-hint")
            checked: settings.storage.index_backfill !== false
            automaticCheck: false
            onClicked: rustrx.command({ cmd: "search_index", backfill: !checked })
        }

        DetailItem {
            //% "Messages and keys"
            label: qsTrId("rustrx-la-storage-store")
            value: settings.storage.store !== undefined ? Format.formatFileSize(settings.storage.store) : "…"
        }
        DetailItem {
            //% "Pictures and files"
            label: qsTrId("rustrx-la-storage-media")
            value: settings.storage.media_files !== undefined
                   ? Format.formatFileSize(settings.storage.media_files + (settings.storage.media_cache || 0)) : "…"
        }
        DetailItem {
            //: Settings, Storage: the size of the search index on this phone
            //% "Search index"
            label: qsTrId("rustrx-la-storage-index")
            value: settings.storage.search_index !== undefined ? Format.formatFileSize(settings.storage.search_index) : "…"
        }
        DetailItem {
            visible: settings.storage.index_on_disk === true
            //: Settings, Storage: the date back to which every encrypted room's messages are in the search index
            //% "Indexed back to"
            label: qsTrId("rustrx-la-storage-index-back")
            //: Settings, Storage, Indexed back to: every encrypted room's whole history is in the index
            //% "The first message"
            readonly property string allText: qsTrId("rustrx-la-storage-index-all")
            //: Settings, Storage, Indexed back to: no older message indexed yet
            //% "Not yet"
            readonly property string noneText: qsTrId("rustrx-la-storage-index-none")
            value: settings.storage.index_all === true ? allText
                   : settings.storage.index_back_to ? Format.formatDate(new Date(settings.storage.index_back_to), Formatter.DateMedium)
                   : noneText
        }
        PageButton {
            objectName: "clear-media"
            //% "Clear pictures and files"
            text: qsTrId("rustrx-bt-clear-media")
            //% "They are fetched again when a room shows them."
            hint: qsTrId("rustrx-la-clear-media-hint")
            onClicked: {
                var core = rustrx
                //% "Clearing the cached pictures and files"
                settings.remorse.execute(qsTrId("rustrx-re-clear-media"), function () { core.command({ cmd: "clear_media" }) })
            }
        }

        Item { width: 1; height: Theme.paddingLarge }
    }

    VerticalScrollDecorator { }
}
