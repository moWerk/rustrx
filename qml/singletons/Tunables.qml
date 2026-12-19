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
pragma Singleton
import QtQuick 2.6

// The app's tuned numbers in one place (import Rustrx 1.0, then Tunables.x).
// Registered in main.cpp for both engines. Bare factors and milliseconds
// only: no Theme or Screen here, so Service.qml's engine (the stand-in has
// no window) does not pull in Silica. The call sites multiply.
// Its own directory: in qml/ it would also be a plain type of the directory
// that harbour-rustrx.qml and Service.qml see, next to the singleton.
QtObject {
    // text and emoji sizes, as factors of the size named in each comment
    // Twemoji in messages, reactions and quotes, of the text it sits in
    readonly property real emojiScale: 1.25
    // Twemoji in lists (room names and previews, members, thread roots);
    // smaller than emojiScale today, which may not be meant
    readonly property real emojiScaleList: 1.2
    // custom emote height in messages, of fontSizeMedium (sent to C++)
    readonly property real emoteScale: 1.25
    // a message of emoji only: its emoji at this many times the text size
    // (Element draws them at 48 px beside 15 px text)
    readonly property real bigEmojiScale: 2.5
    // a long message shows this many lines until "Show more" (0.9.1)
    readonly property int foldLines: 15
    // the floating date badge stays this long after the chat stopped, then fades
    readonly property int dateBadgeHideMs: 1000
    // a picture in an emoji grid cell, of iconSizeMedium
    readonly property real emojiGlyphScale: 0.75
    // preview text, state icons and cover labels, of fontSizeSmall
    readonly property real metaTextScale: 0.8
    // the read check mark in a room row, of fontSizeSmall (a tad over metaTextScale)
    readonly property real readCheckScale: 0.85
    // room name in a row, of fontSizeMedium
    readonly property real roomNameScale: 1.1
    // unread badge digits, of fontSizeExtraSmall
    readonly property real badgeTextScale: 0.9
    // tab titles once crowdedTabCount tabs are shown, of fontSizeMedium
    readonly property real crowdedTabScale: 0.9
    readonly property int crowdedTabCount: 4

    // pictures and bubbles
    // a room picture inside its slot (list row, room header), of the slot
    readonly property real avatarScale: 0.9
    // how the room list rounds its pictures: "layer" (a layer with RoundMask
    // per row), "texture" (RoundMaskTexture on the Image's own texture, no
    // offscreen pass), "provider" (pre-rounded by image://rxavatar, a plain
    // Image), "off" (square, for measuring). dconf debugAvatarRounding
    // overrides it for A/B runs on the phones
    readonly property string avatarRounding: "layer"
    // air above and below a room row, of (itemSizeMedium - iconSizeLarge)
    readonly property real roomRowMarginFactor: 1.5
    // image and video bubbles, of the screen width
    readonly property real mediaMaxWidth: 0.6
    // height over width when an event carries no size
    readonly property real mediaFallbackAspect: 0.75
    // a picture, sticker or GIF larger than this by the size its event
    // states is not fetched whole by itself, only at a tap (audit FFI-3)
    readonly property real mediaAutoLoadMaxBytes: 20 * 1024 * 1024
    // quote bar and mention bar, in pixels
    readonly property int barWidth: 2
    // quote background, black at this opacity
    readonly property real quoteShade: 0.1
    // code in a message (the author's spec, 12-05): its box, its text
    // (whatever the ambience) and its font (installed on the phones)
    readonly property color codeBackground: "#101010"
    readonly property color codeColour: "#ffffff"
    readonly property string codeFont: "Liberation Mono"
    // the code's colours by kind (0.9.3 B2, code-blocks.js highlight), on
    // the near-black box whatever the ambience: keywords, strings,
    // comments, numbers, a diff's added and removed lines
    readonly property string codeKeyword: "#c678dd"
    readonly property string codeString: "#98c379"
    readonly property string codeComment: "#7f848e"
    readonly property string codeNumber: "#d19a66"
    readonly property string codeAdded: "#98c379"
    readonly property string codeRemoved: "#e06c75"
    // preview cards (join, space), opacity of highlightBackgroundColor
    readonly property real cardOpacity: 0.3
    // emoji picker background, opacity of highlightDimmerColor
    readonly property real panelOpacity: 0.9
    // the pane behind the main page's open menus: the rooms behind show
    // just a little (the author's pick on the phone, 0.93 since 0.9)
    readonly property real menuPaneOpacity: 0.93
    // emoji picker height before the keyboard's is known, of the page's height
    readonly property real emojiPanelPortrait: 0.36
    readonly property real emojiPanelLandscape: 0.5
    // the fewest columns in the emoji grid
    readonly property int emojiMinColumns: 6
    // a link on the Account tab scrolls down to its section this fast
    readonly property int sectionScrollMs: 400
    // a tab just switched to lays out this long before it scrolls
    readonly property int tabSettleMs: 300
    // a settings search result lit on its page: fading in, held, fading
    // out (the author's spec: about a second, as Android's)
    readonly property int searchLightInMs: 150
    readonly property int searchLightMs: 1000
    readonly property int searchLightOutMs: 400
    // a copied recovery key leaves the clipboard after this, if still there
    readonly property int clipboardKeyMs: 120000
    // its colour when every safeguard is in place (the theme has no green)
    readonly property color securityComplete: "#3ecf6e"
    // image viewer: largest pinch zoom, double tap zoom
    readonly property real imageMaxZoom: 6
    readonly property real imageTapZoom: 2.5
    // a swipe down on the whole picture leaves it (the author's spec, as
    // Jolla Gallery): past this share of the page's height, or let go
    // faster than imageLeaveFlick (pixels a second, times Theme.pixelRatio);
    // the picture fades as it goes down, to imageLeaveFade at that share;
    // short of both it goes back up in imageSpringBackMs
    readonly property real imageLeaveShare: 0.25
    readonly property real imageLeaveFlick: 1000
    readonly property real imageLeaveFade: 0.3
    readonly property int imageSpringBackMs: 200

    // favourite glow (Settings: highlight favourites)
    // row band opacity at rest, plus this much at the top of a breath
    readonly property real favGlowBase: 0.03
    readonly property real favGlowAmp: 0.09
    // one half of a breath
    readonly property int favGlowPulseMs: 1500
    // breaths when a glowing favourite comes into sight, then the glow holds
    // still at favGlowRest of a breath's height (0: its low, 1: its peak;
    // the author: at rest it sits in the lowest 5 %, barely to be seen;
    // under favSparkleFrom the sparkle rests unlit)
    readonly property int favGlowBreaths: 5
    readonly property real favGlowRest: 0.05
    // the star's sparkle shows in the breath's last quarter
    readonly property real favSparkleFrom: 0.75
    readonly property string favStarColor: "#ffd54a"
    readonly property string favSparkleColor: "#fff4b8"
    // the filter icon blinks while its menu is out (the author's wish,
    // 11-16: a hint that a tap on it closes the menu): from full to this
    // opacity and back, each way this long
    readonly property real filterBlinkLow: 0.3
    readonly property int filterBlinkMs: 600
    // "Pause music during calls": the music plays again this long after the
    // call ended (or the ring, unanswered), so answering does not let it
    // play between the ring and the call
    readonly property int musicBackDelayMs: 2000
    // the ringback's cycle while our call rings (harbour-rustrx.qml): its
    // 1 s tone (qml/sounds/ringback.wav) every this many ms, the European
    // ringing tone's 1 s on, 4 s off
    readonly property int ringbackCycleMs: 5000
    // the call page's hang up ignores taps this long after the screen comes
    // back from dark at the ear: a deliberate one is never this quick, a
    // cheek or a finger lowering the phone is (VoipPage.qml)
    readonly property int hangupAfterEarMs: 1000

    // counts and limits
    // a reply's quote tapped: older pages loaded at most to find the original
    readonly property int jumpMaxPages: 10
    // a room opening: older pages loaded at most to find its unread line
    readonly property int readSeekPages: 10
    // search in the room: the most results listed
    readonly property int searchMaxResults: 200
    // search across rooms: characters kept before a long message's first
    // match, so its two lines show the match
    readonly property int messageSearchLead: 30
    // the original's highlight fades in this long (and stays three times it)
    readonly property int jumpFlashMs: 400
    // members offered while typing an @mention
    readonly property int mentionSuggestions: 5
    // emoji offered while typing ":" and a name (rooms after "#" take the
    // mentions' number)
    readonly property int emojiSuggestions: 5
    // rows of suggestions shown above the message field before the list scrolls
    readonly property int suggestionRowsShown: 7
    // people offered in the invite dialog while typing
    readonly property int inviteContactsMax: 8
    // lines of a quoted message
    readonly property int quoteLines: 3
    // most lines of the room list preview (the Settings menu lists 1 to 3 by hand)
    readonly property int previewLinesMax: 3
    // shortest filter or search term
    readonly property int minSearchChars: 2
    // shortest room address to look up
    readonly property int minJoinChars: 3
    // joining by part of a name also searches this server's public
    // directory, the biggest one, besides the own server's
    readonly property string bigDirectoryServer: "matrix.org"
    // shortest key export passphrase
    readonly property int minPassphrase: 8
    // most used emoji kept for the picker's top row and the reactions
    readonly property int recentEmojiCount: 5
    // from this count on the cover shows thousands as "K"
    readonly property int coverKiloFrom: 1000
    // Matrix power levels (the core uses the same, commands.rs)
    readonly property int powerModerator: 50
    readonly property int powerAdmin: 100

    // timing, in milliseconds
    // the "3m" age labels tick
    readonly property int ageTickMs: 60000
    // page stack not ready yet: try again after this long
    readonly property int retryIntervalMs: 300
    // a chat effect stopped (ChatEffect.halt) is unloaded after this long:
    // a few frames, so the render thread has let go of its animators
    readonly property int effectUnloadMs: 100
    // a pending room waits a little longer per try
    readonly property int pendingRoomPollMs: 500
    // tries before giving up (40 x 300 ms = 12 s, 40 x 500 ms = 20 s)
    readonly property int retryMaxTries: 40
    // the first start's prototype notice, once the stack is still
    readonly property int noticeDelayMs: 600
    // another account: the switch waits this long for the pages that went
    readonly property int accountSwitchMs: 100
    // after a new login, the offer to verify waits this long after the last
    // change of the encryption state (it settles over the first syncs)
    readonly property int verifyNoticeDelayMs: 3000
    // a verification that waits on the other side this long gets the
    // hint what to do there (0.8.8, item 24); the emoji steps sooner, as
    // the SDK cancels them 60 s after the other side's last step
    readonly property int verifyHintMs: 60000
    readonly property int verifySasHintMs: 20000
    // the QR scanner reads a picture of the viewfinder this often, at most
    // this wide (wider ones cost time on the UI thread and read no better)
    // a QR login's rendezvous lives this long from the moment the code is
    // shown (Synapse's MSC4108 sessions: 60 s, not extended by use, not
    // configurable); the scan, the digits and the browser's confirmation
    // all have to fit
    readonly property int qrValidSeconds: 60
    // the accounts' colours in the merged view, by account key (keys stay
    // with an account for its life): mid tones that read on light and dark
    // ambiences alike
    readonly property var accountColours: ["#3fa7d6", "#e0457b", "#f2a541", "#59c3a7", "#a77ce8", "#e8743b", "#8fbf3f", "#d65db1"]
    readonly property int qrScanMs: 350
    readonly property int qrScanWidth: 720
    // nothing read for this long: the QR scanner searches the focus anew
    // on the middle and holds it this long (0.8, the author's find)
    readonly property int qrRefocusMs: 3000
    readonly property int qrRefocusHoldMs: 1500
    // the QR scanner asks for droid's barcode scene; false to compare
    readonly property bool qrBarcodeExposure: true
    // camera focus: a tapped point holds this long (stock: 5 s), and the
    // shutter waits this long at most for a focus lock (a fixed-focus
    // front camera may never answer)
    readonly property int tapFocusResetMs: 5000
    readonly property int focusLockMs: 2500
    // a video taken in the app stops by itself after this long (0.8.9;
    // debugVideoMaxSecs shortens it for tests)
    readonly property int videoMaxSecs: 600
    // a received video that shows nothing this long after it was handed to
    // the player is taken as one the phone cannot play (a decoder that
    // stalls: HEVC 10-bit on the C2, 12-04) and says so
    readonly property int videoStallMs: 10000
    // the start sound plays this long before the recording starts, so it
    // is not in the video (stock's startRecordTimer)
    readonly property int recordStartDelayMs: 200
    // draft save and server probe after the last keystroke
    readonly property int typingDebounceMs: 800
    // search as you type; shorter than typingDebounceMs
    readonly property int searchDebounceMs: 400
    // send typing=false after this long without a key
    readonly property int typingIdleMs: 4000
    // a room just opened counts as opening this long
    readonly property int roomOpenGraceMs: 6000
    // a message menu closes before the composer gets the focus back
    readonly property int menuCloseMs: 350
    // read receipts from the open room, one per this long at most
    readonly property int markReadMs: 1500
    // the chat moved: what is on screen is looked at this much later
    readonly property int readScanMs: 400
    // the emoji panel slides in and out
    readonly property int panelSlideMs: 250
    // the main page's menus slide out from under the tabs and back this fast
    readonly property int menuSlideMs: 200
    // the chat's place is put back once the keyboard is still: the first
    // wait, then the wait after each of its steps
    readonly property int anchorFirstMs: 300
    readonly property int anchorStepMs: 150
    // the composer's pill for a photo or video just taken looks again this
    // often whether it is still new (Keys::kNewMediaAgeMs; the author, 12-19)
    readonly property int newMediaCheckMs: 10000
    // the wake job holds the device awake this long
    readonly property int wakeHoldMs: 20000
    // a notification's reply waits this long for its account's login,
    // then the user is told it was not sent (Service.qml, src/ReplyWait.h)
    readonly property int replyLoginWaitMs: 30000
    // live location (components/LiveShare.qml): the position is read this
    // often while a share runs; a wake waits this long for a fresh fix
    // (one made up to liveFixSlackMs before the wake counts), and this long
    // for the core's answer to the position sent
    readonly property int livePositionMs: 5000
    readonly property int liveFixWaitMs: 20000
    readonly property int liveFixSlackMs: 10000
    readonly property int liveSendHoldMs: 15000
    // shortest notification expiry (a ringing call)
    readonly property int ringMinMs: 5000
    // how long the call page shows why a call ended
    readonly property int voipEndShownMs: 2000
    // the app-wide error line stays this long (a tap closes it sooner);
    // longer than a notice, it is read rather than glanced at
    readonly property int errorNoticeMs: 6000
    // the app lock's "Lock after 30 sec idle": Rustrx locks again after
    // this long out of front (harbour-rustrx.qml; the switch's text says 30)
    readonly property int appLockGraceMs: 30000
    // the longest raw reason shown after "... did not work."
    readonly property int errorReasonChars: 120
    // the sync mark on the account picture waits this long, so a short
    // drop does not flicker
    readonly property int offlineMarkDelayMs: 3000
    // addresses and names kept on Add room or contact, per account
    readonly property int searchHistoryMax: 10
    // a members list asks for its rows' presence (sliding sync brings none)
    // only in rooms up to this many members; above, only what is known shows
    readonly property int presenceAskMembers: 50
    // other servers' directories kept on the join page, per account
    readonly property int directoryServersMax: 5
    // a thread's spinner gives up after this long without its messages
    readonly property int threadLoadMs: 15000
}
