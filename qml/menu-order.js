// SPDX-License-Identifier: GPL-3.0-or-later
.pragma library

// The order of a message's menu entries (Settings > App > Behaviour >
// Longpress option order, the author's ask, 0.8.5). "more" is the line:
// the entries above it are in the long-press menu, those below it on the
// More… page (MessageActionsPage). Stored in dconf as the keys joined by
// commas, "" for this default (so a later default reaches those who kept it).
var defaults = ["reply", "thread", "edit", "history", "endpoll", "copy", "save", "selectmany", "more",
                "quote", "select", "link", "forward", "emoji", "makeemoji", "copypicture", "uncaption", "source", "pin", "report", "remove"]

// a stored order made whole: unknown and repeated keys go, missing ones
// (an entry newer than the stored order) come in at their default place,
// after the key that precedes them by default
function parse(text) {
    var known = {}, out = [], i
    for (i = 0; i < defaults.length; i++) known[defaults[i]] = true
    var parts = String(text || "").split(",")
    for (i = 0; i < parts.length; i++) {
        var k = parts[i].trim()
        if (known[k] && out.indexOf(k) < 0) out.push(k)
    }
    for (i = 0; i < defaults.length; i++) {
        if (out.indexOf(defaults[i]) >= 0) continue
        var at = i === 0 ? 0 : out.indexOf(defaults[i - 1]) + 1
        out.splice(at, 0, defaults[i])
    }
    return out
}

function stored(order) {
    return order.join(",") === defaults.join(",") ? "" : order.join(",")
}

// one message's entries: rows(key) says how many lines a key makes for it
// (0: not for this message, it takes no place; the custom emoji: one per
// emoji). At most room lines in the menu: the entries above "more" that do
// not fit go first on the More… page, in their order.
function split(order, rows, room) {
    var direct = [], more = [], used = 0, below = false, full = false
    for (var i = 0; i < order.length; i++) {
        var k = order[i]
        if (k === "more") { below = true; continue }
        var n = rows(k)
        if (!(n > 0)) continue
        if (!below && !full && used + n <= room) {
            direct.push(k)
            used += n
        } else {
            if (!below) full = true
            more.push(k)
        }
    }
    return { direct: direct, more: more }
}

// the keys as lines: the custom emoji one line each, with the emoji
function lines(keys, emotes) {
    var out = []
    for (var i = 0; i < keys.length; i++) {
        if (keys[i] !== "emoji") { out.push({ key: keys[i], emote: null }); continue }
        for (var j = 0; j < emotes.length; j++) out.push({ key: "emoji", emote: emotes[j] })
    }
    return out
}
