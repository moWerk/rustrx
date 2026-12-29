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
import Nemo.Configuration 1.0
import Rustrx 1.0
import "../names.js" as Names

// The user's settings: the look in dconf, and what another app could turn
// against the user in Rustrx's own file (PrivateSettings, audit SEC1: every
// app may read and write dconf). The pages use the names below. The app and
// Service.qml each make one (two engines; both hear every change).
QtObject {
    // appearance
    // avatar corners: the radius in percent of the side, 0 square, 50 a
    // circle. roundAvatars is the old switch, read once (off: square)
    property alias avatarCorners: look.avatarCorners
    property alias roundAvatars: look.roundAvatars
    // the chat's text size in percent, 40 to 120 in steps of 10, 100 as
    // Theme has it (App > Chat view; app.chatScale)
    property alias chatTextSize: look.chatTextSize
    property alias showReadBy: look.showReadBy
    // how the readers show where showReadBy is on: "text" (the time line's
    // names), "avatars" (pictures beside the bubble) or "both"
    property alias readMarkers: look.readMarkers
    property alias highlightFavs: look.highlightFavs
    // monochrome (0.9.3 I3): people's and accounts' colours, the green
    // checks and the yellow stars in shades of the ambience's highlight
    property alias monochrome: look.monochrome
    // full-screen effects for /confetti and the like (RoomPage, ChatEffect)
    property alias chatEffects: look.chatEffects
    // how many lines of the last message the room list shows (1 to 3)
    property alias previewLines: look.previewLines
    // the room list's tabs
    property alias separateLists: look.separateLists
    property alias separateFavs: look.separateFavs
    property alias separateSpaces: look.separateSpaces
    // mentions in the inbox's row over the lists (0.9, on by default; off:
    // only invitations and requests to join are there)
    property alias inboxMentions: look.inboxMentions
    // GIFs in the chat move by themselves while in view (else at a tap),
    // and play once unless looping is on (App > Chat view; the author, 0.8)
    property alias gifAutoplay: look.gifAutoplay
    property alias gifLoop: look.gifLoop
    // joins, leaves, invitations, profile changes and the room's name,
    // picture and topic stay out of the chat (App > Chat view), from the
    // next opening of a room; kicks and bans stay
    property alias hideChanges: look.hideChanges
    // a ring brings the call page to the front, starts Rustrx for it and
    // goes over the lock screen; off: the ring is its notification only
    // (App > General appearance & behaviour; the author's opt-out). Read by every process
    property alias forceCallUi: look.forceCallUi
    // other apps' music pauses while a call rings or runs, and plays again
    // after it (App > General appearance & behaviour; the author's ask, 11-20)
    property alias pauseMusicInCalls: look.pauseMusicInCalls
    // the message menu's entries in order, "more" the line before those on
    // its More… page; "" the default (menu-order.js, App > Chat view)
    property alias messageMenuOrder: look.messageMenuOrder
    // a hardware keyboard's send key: "" Enter is a new line, "enter" Enter
    // sends while the slide-out keyboard is open, "shift" Shift+Enter
    // sends then, "ctrl" Ctrl+Enter sends
    // (App > Chat view; src/ComposerKeys.h)
    property alias sendKey: look.sendKey
    // 0.9.1 messaging (App): typed messages go with markdown (off: as
    // typed); messages show their formatting (off: their plain text); ":)"
    // and the like become emoji while typing; a double tap reacts with ❤️
    // instead of replying
    property alias sendMarkdown: look.sendMarkdown
    property alias formattedMessages: look.formattedMessages
    property alias emojiReplace: look.emojiReplace
    property alias doubleTapReact: look.doubleTapReact
    // emoji as Twemoji pictures; off: the phone's emoji font (App > Chat view)
    property alias twemoji: look.twemoji
    // which kinds "Hide joins, leaves and changes" hides (hidden-kinds.js,
    // space-separated), and each room's own choice over it ({ roomId:
    // "show" | "hide" }, JSON; the room's page)
    property alias hideKinds: look.hideKinds
    property alias roomHideChanges: look.roomHideChanges
    // the kind of tab the main page was left on
    property alias lastTabKind: look.lastTabKind
    // the camera page opens a room's camera in the mode it was left in
    // (photo or video, 0.8.9)
    property alias cameraVideo: look.cameraVideo
    // voice messages play at this speed (the toggle on their player,
    // voice.js steps), kept across starts
    property alias voiceRate: look.voiceRate

    // privacy
    property alias sendReceipts: own.sendReceipts
    // a room counts as read once its newest messages were on screen; when
    // off, opening it is enough
    property alias readWhenShown: own.readWhenShown
    // a room notification's reply field and its favourite emoji buttons
    property alias notifyReply: look.notifyReply
    property alias notifyReactions: look.notifyReactions
    // a notification when someone joins a room one moderates (opt out)
    property alias notifyJoins: look.notifyJoins
    // those emoji buttons, space separated (three at most: they share one
    // row with Reply and Mark as read)
    property alias notifyEmoji: look.notifyEmoji
    property alias sendTyping: own.sendTyping
    property alias typingHint: look.typingHint
    property alias typingIndicatorAboveInput: look.typingIndicatorAboveInput
    // shown as online to others (presence); off: offline, always
    property alias showOnline: own.showOnline
    // what others see: "auto" (online while Rustrx is in front, else away;
    // offline while showOnline is off), "online", "unavailable", "offline"
    property alias presenceMode: own.presenceMode
    // chat names and senders in notifications and on the cover
    property alias chatDetails: own.chatDetails
    // invitations from people we share no room with: a banner and their
    // picture; off: quiet in the list, no picture
    property alias strangerInvites: own.strangerInvites
    // invitations' pictures (Privacy); off: not fetched, not shown. In step
    // with the account data's MSC4278 invite_avatars (harbour-rustrx.qml)
    property alias inviteAvatars: own.inviteAvatars
    // pictures and videos fetched by themselves in a chat: "always",
    // "private" (direct chats and invite-only rooms), "never" (a tap
    // fetches one); App > Chat view, app.mediaLoadsIn
    property alias mediaAutoload: own.mediaAutoload
    // received pictures, videos, sounds and files saved into the phone's
    // folders by themselves, from when it went on (App > Storage & bandwidth; a
    // room's own choice on its page beats it; the core's auto_save.rs)
    property alias autoSave: own.autoSave
    // when it last went on (ms; src/Rustrx.cpp sets it): only what came
    // after is saved
    property alias autoSaveSince: own.autoSaveSince
    // the app lock: the phone's own security code or fingerprint when
    // Rustrx opens (Privacy > Screen; harbour-rustrx.qml, src/AppLock.h)
    property alias appLock: own.appLock
    // and again after 30 s out of front (the sub-switch)
    property alias appLockIdle: own.appLockIdle
    // the accounts whose notifications this phone does not show (a JSON
    // list of user IDs; App > Notifications, service.accountSilent)
    property alias silentAccounts: own.silentAccounts
    // the ring's and a message's sound, "" the phone's (Settings > Sounds),
    // and the rooms' own as JSON (Service.toneFor)
    property alias ringtone: own.ringtone
    property alias messageTone: own.messageTone
    property alias roomTones: own.roomTones
    // a link's preview card, fetched by the server: "off", "unencrypted"
    // (rooms without encryption only), "everywhere"; Privacy,
    // app.linkPreviewsIn (the core checks it again)
    property alias linkPreviews: own.linkPreviews
    // restricted mode (Privacy; MSC4153): rustrx.restrictedMode follows it
    // and rebuilds the clients (src/Rustrx.cpp applyRestricted)
    property alias restrictedMode: own.restrictedMode

    // when Rustrx is closed: "push", "background" or "off"; "" until chosen
    property alias closedMode: own.closedMode
    property alias closedModeWithPush: own.closedModeWithPush
    // notifications: the message itself or only a count, and the stand-in's line
    property alias notifyText: own.notifyText
    property alias showBackgroundLine: look.showBackgroundLine

    // start in the chat that was open when the app was closed
    property alias reopenLast: own.reopenLast
    // every page upright, whatever the phone's rotation (pictures and videos still turn)
    property alias portraitOnly: look.portraitOnly
    property alias lastRoom: own.lastRoom
    // whose it is (the account's key)
    property alias lastRoomAccount: own.lastRoomAccount

    // the emoji used, as JSON {emoji: count}
    property alias emojiCounts: look.emojiCounts
    property alias prototypeNoticeSeen: look.prototypeNoticeSeen
    // the page about a phone without sailfish-secrets was agreed to
    property alias secretsNoticeSeen: own.secretsNoticeSeen
    // the one notice before the first call (CallNotice)
    property alias callNoticeSeen: own.callNoticeSeen
    // the accounts the key backup line was shown to (JSON list of user IDs)
    property alias backupNoticeSeen: own.backupNoticeSeen

    // Rustrx's own file; the defaults are in src/PrivateSettings.cpp
    property QtObject ownFile: PrivateSettings { id: own }

    // dconf: every property here is the key of the same name under the
    // path, and its value here is the default while the key is unset. Add
    // no property here that is not a key.
    property QtObject dconfGroup: ConfigurationGroup {
        id: look
        path: Names.dconfPath

        property int avatarCorners: 50
        property int chatTextSize: 100
        property bool roundAvatars: true
        property bool showReadBy: true
        property string readMarkers: "both"
        property bool highlightFavs: true
        property bool monochrome: false
        property bool chatEffects: true
        property int previewLines: 1
        property bool separateLists: true
        property bool separateFavs: true
        property bool separateSpaces: true
        property bool inboxMentions: true
        property bool gifAutoplay: true
        property bool gifLoop: false
        property bool hideChanges: false
        property bool forceCallUi: true
        property bool pauseMusicInCalls: true
        property string messageMenuOrder: ""
        property string sendKey: ""
        property bool sendMarkdown: true
        property bool formattedMessages: true
        property bool emojiReplace: false
        property bool doubleTapReact: false
        property bool twemoji: true
        property string hideKinds: "joins invites knocks profiles room"
        property string roomHideChanges: "{}"
        property string lastTabKind: "rooms"
        property bool cameraVideo: false
        property real voiceRate: 1
        property bool notifyReply: true
        property bool notifyReactions: true
        property bool notifyJoins: true
        property string notifyEmoji: "👍 😀 👎"
        property bool typingHint: true
        property bool typingIndicatorAboveInput: false
        property bool showBackgroundLine: true
        property bool portraitOnly: false
        property string emojiCounts: "{}"
        property bool prototypeNoticeSeen: false
    }
}
