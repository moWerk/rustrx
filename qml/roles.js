// SPDX-License-Identifier: GPL-3.0-or-later
.pragma library

// The role badge beside a sender's name in a group's chat (0.9.1), from
// the room's settings (the core's room_settings: `staff`, user id to
// "creator", "admin" or "moderator"; `default_role`, everyone else's).
// None at all in a room whose default level is a moderator's or more:
// there everyone would wear one (the author, 12-07). "" for no badge.
function senderRole(settings, userId) {
    if (!settings || !settings.staff) return ""
    if (settings.default_role && settings.default_role !== "member") return ""
    var role = settings.staff[userId] || ""
    return role === "member" ? "" : role
}
