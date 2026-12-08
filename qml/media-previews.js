// SPDX-License-Identifier: GPL-3.0-or-later
.pragma library

// The media preview setting shared with other clients (MSC4278, the
// account data io.element.msc4278.media_preview_config): the app's
// "Load pictures and videos automatically" (always, private, never) as
// the account data's media_previews (on, private, off), and which rooms
// count as private. Plain functions, so tests/ can run them under node.

// the MSC's private rooms: invite-only, knock, restricted; a direct chat
// too (Rustrx's own rule before the sync, kept)
var privateRules = ["invite", "knock", "restricted", "knock_restricted"]
function privateRoom(isDm, joinRule) {
    return isDm === true || privateRules.indexOf(joinRule) >= 0
}

// the account data's value as the app's: "" for none (the app keeps its
// own); an unknown value is off (the MSC's rule)
function autoloadOf(mediaPreviews) {
    if (mediaPreviews === null || mediaPreviews === undefined || mediaPreviews === "") return ""
    if (mediaPreviews === "on") return "always"
    if (mediaPreviews === "private") return "private"
    return "never"
}

// the app's value as the account data's
function previewsOf(autoload) {
    if (autoload === "private") return "private"
    if (autoload === "never") return "off"
    return "on"
}

// invite_avatars as the app's switch: null for none (the app keeps its own)
function avatarsOf(inviteAvatars) {
    if (inviteAvatars === null || inviteAvatars === undefined || inviteAvatars === "") return null
    return inviteAvatars === "on"
}
