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
.pragma library

// The composer's ":" emoji, "#" room and "/" command completers
// (Composer.qml): what is
// being typed, and what matches it. Plain functions, so tests/ can run
// them under node.

// what is typed up to the cursor, with the word the keyboard is still
// composing: Silica's text has that word in it already, but the cursor
// stands before it (the editor's own text is without it), so ":smil"
// typed with word prediction was ":" alone (0.8.6, the author's find)
function typedBefore(text, editorText, cursor) {
    var composing = Math.max(0, text.length - editorText.length)
    return text.slice(0, cursor + composing)
}

// ":" and at least two more letters, at the start or after a space, up to
// the cursor ("12:30" and "https://" are no emoji): the letters, or null
var emojiMinLetters = 2
function emojiQuery(before) {
    var m = /(?:^|\s):([^\s:]+)$/.exec(before)
    return m && m[1].length >= emojiMinLetters ? m[1] : null
}

// "#" and any letters, at the start or after a space: the letters ("" for
// "#" alone), or null
function roomQuery(before) {
    var m = /(?:^|\s)#([^\s#]*)$/.exec(before)
    return m ? m[1] : null
}

// "/" at the start of the message and any letters, nothing after them
// yet: the letters, lowercase ("" for "/" alone), or null ("//" sends a
// "/", and once a space follows, the command is chosen)
function commandQuery(before) {
    var m = /^\/([a-z]*)$/i.exec(before)
    return m ? m[1].toLowerCase() : null
}

// the commands (commands.js table) whose name starts with the query, in
// the table's order; offered(c) says which this user may use here
function commandMatches(query, table, offered, limit) {
    var out = []
    for (var i = 0; i < table.length && out.length < limit; i++) {
        var c = table[i]
        if (c.name.indexOf(query) === 0 && (!offered || offered(c))) out.push(c)
    }
    return out
}

// the emoji names (emoji-names.js's text) as [emoji, name] pairs, made once
var parsed = null
var parsedFrom = null
function emojiTable(text) {
    if (parsedFrom !== text) {
        parsed = []
        var lines = text.split("\n")
        for (var i = 0; i < lines.length; i++) {
            var at = lines[i].indexOf(" ")
            if (at > 0) parsed.push([lines[i].slice(0, at), lines[i].slice(at + 1)])
        }
        parsedFrom = text
    }
    return parsed
}

// how well a name matches: 0 it starts with the query, 1 a word of it
// does, 2 the query is inside, -1 no match
function rank(name, q) {
    var at = name.indexOf(q)
    if (at < 0) return -1
    if (at === 0) return 0
    var c = name.charAt(at - 1)
    if (c === " " || c === "_" || c === "-" || c === ":") return 1
    return name.indexOf(" " + q) > 0 || name.indexOf("_" + q) > 0 ? 1 : 2
}

// the best matches, best rank first and in their order within it
function best(scored, limit) {
    scored.sort(function (a, b) { return a.rank - b.rank || a.order - b.order })
    var out = []
    for (var i = 0; i < scored.length && out.length < limit; i++) out.push(scored[i].item)
    return out
}

// the emoji whose name matches: the custom ones of the packs first (by
// shortcode), then Unicode's ("_" in the query is a space, as in
// shortcodes). Each { emoji } (Unicode) or { shortcode, mxc } (custom),
// with its name.
function emojiMatches(query, namesText, packs, limit) {
    var q = query.toLowerCase()
    var spaced = q.replace(/_/g, " ")
    var custom = [], scored = [], seen = {}, n = 0
    for (var i = 0; i < (packs || []).length; i++) {
        var images = packs[i].images || []
        for (var j = 0; j < images.length; j++) {
            var img = images[j]
            if (!img.emoticon || !img.shortcode || seen[img.shortcode]) continue
            var r = rank(img.shortcode.toLowerCase(), q)
            if (r < 0) continue
            seen[img.shortcode] = true
            custom.push({ rank: r, order: n++, item: { shortcode: img.shortcode, mxc: img.mxc, name: ":" + img.shortcode + ":" } })
        }
    }
    var out = best(custom, limit)
    if (out.length >= limit) return out
    var table = emojiTable(namesText)
    for (var k = 0; k < table.length; k++) {
        var s = rank(table[k][1], spaced)
        if (s >= 0) scored.push({ rank: s, order: k, item: { emoji: table[k][0], name: table[k][1] } })
    }
    return out.concat(best(scored, limit - out.length))
}

// what a picked emoji puts in the text: the character, or ":shortcode:"
// (the message makes that the picture, Composer.emotesIn)
function emojiText(s) {
    return s.emoji !== undefined ? s.emoji : ":" + s.shortcode + ":"
}

// the rooms whose name or address matches, from { room_id, name, alias }:
// what goes into the text is the address, else the name
function roomMatches(query, rooms, limit) {
    var q = query.toLowerCase()
    var scored = []
    for (var i = 0; i < rooms.length; i++) {
        var r = rooms[i]
        var name = String(r.name || ""), alias = String(r.alias || "")
        var text = alias || name
        if (!text) continue
        var a = rank(name.toLowerCase(), q)
        var b = alias ? rank(alias.toLowerCase().replace(/^#/, ""), q) : -1
        var got = a < 0 ? b : b < 0 ? a : Math.min(a, b)
        if (got < 0) continue
        scored.push({ rank: got, order: i, item: { room_id: r.room_id, name: name || alias, text: text, info: alias && name ? alias : "" } })
    }
    return best(scored, limit)
}

// the picked ones (people or rooms) whose text is still in the message
function stillIn(text, picked) {
    var out = []
    for (var i = 0; i < picked.length; i++)
        if (text.indexOf(picked[i].name) >= 0) out.push(picked[i])
    return out
}

// the mention chips over the field (0.9.3 B1): each picked person whose
// name is still in the text, once, in the order they were picked
function chips(text, picked) {
    var out = [], seen = {}
    var still = stillIn(text, picked || [])
    for (var i = 0; i < still.length; i++) {
        if (seen[still[i].user_id]) continue
        seen[still[i].user_id] = true
        out.push(still[i])
    }
    return out
}

// where name stands in text as a mention: [start, end) of each place it
// stands on its own (the text's start or a space before it, no letter or
// digit after it)
function places(text, name) {
    var out = []
    if (!name || !name.length) return out
    var at = text.indexOf(name)
    while (at >= 0) {
        var end = at + name.length
        var before = at === 0 ? "" : text.charAt(at - 1)
        var after = end < text.length ? text.charAt(end) : ""
        if ((before === "" || /\s/.test(before)) && !/[0-9A-Za-z\u00C0-\u024F]/.test(after)) out.push([at, end])
        at = text.indexOf(name, end)
    }
    return out
}

// the text without that mention (a chip's x): every place the name stands
// goes, with the space after it, as one unit: { text, cursor }
function removeMention(text, name, cursor) {
    var p = places(text, name)
    for (var i = p.length - 1; i >= 0; i--) {
        var start = p[i][0], end = p[i][1]
        if (text.charAt(end) === " ") end++
        text = text.slice(0, start) + text.slice(end)
        if (cursor > start) cursor = Math.max(start, cursor - (end - start))
    }
    return { text: text, cursor: cursor }
}

// a single character deleted inside a picked name (Backspace at its end,
// Delete at its start): the whole name goes, with the space after it, as
// one unit. { text, cursor,
// user_id, name } or null for any other change
function deletedInto(oldText, newText, picked) {
    if (newText.length !== oldText.length - 1) return null
    var i = 0
    while (i < newText.length && newText.charAt(i) === oldText.charAt(i)) i++
    if (oldText.slice(i + 1) !== newText.slice(i)) return null
    for (var k = 0; k < (picked || []).length; k++) {
        var p = places(oldText, picked[k].name)
        for (var j = 0; j < p.length; j++) {
            if (i < p[j][0] || i >= p[j][1]) continue
            var start = p[j][0]
            var rest = oldText.slice(p[j][1])
            if (rest.charAt(0) === " ") rest = rest.slice(1)
            return { text: oldText.slice(0, start) + rest, cursor: start, user_id: picked[k].user_id, name: picked[k].name }
        }
    }
    return null
}

// a mention put in at the cursor (a tap on a sender's name), written as the
// "@" list writes one, "name ", with a space before it where the text
// before the cursor does not end in one: { text, cursor }
function mentionAt(text, cursor, name) {
    var before = text.slice(0, cursor)
    var put = (before.length && !/\s$/.test(before) ? " " : "") + name + " "
    return { text: before + put + text.slice(cursor), cursor: cursor + put.length }
}
