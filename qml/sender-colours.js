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
.import "markup.js" as Markup

// The sender cues of group rooms (MessageDelegate): each person's colour,
// from their Matrix ID and the ambience, and where a run of one sender's
// messages starts. The colour is the person's wherever their name shows
// (quotes, read by, typing, mentions, members, the direct chat's header). Plain ES5 functions (Qt 5.6), so tests/ can run them
// under node.

// how many colours there are; a person keeps theirs everywhere
var slots = 10
// the palette's saturation at least, so a grey ambience still gives colours
var minSaturation = 0.45
// the lightness the names keep on the ambience's background, a band on a
// dark one and on a light one: a highlight as pale as most dark ambiences'
// (0.77 in Flow) made every hue the same pastel
var darkMin = 0.55
var darkMax = 0.68
var lightMin = 0.28
var lightMax = 0.45
// a pause longer than this starts a new run
var runGapMs = 5 * 60 * 1000

// FNV-1a, 32 bits, over the UTF-8 bytes: the same on every device. Only
// arithmetic on whole numbers below 2^53 and bit operations on bytes: Qt
// 5.6's compiled JavaScript turns a number above 2^31 into a wrong int32
// for ^, << and >>> (the C2 gave most IDs one slot, 12-03). The xor
// touches the low byte only; the multiply by the prime (2^24 + 403) is
// the low byte times 2^24 (the rest leaves 32 bits) plus h * 403
function fnv1a(text) {
    var bytes = unescape(encodeURIComponent(String(text)))
    var h = 2166136261
    for (var i = 0; i < bytes.length; i++) {
        var low = h % 256
        h = h - low + (low ^ bytes.charCodeAt(i))
        h = ((h % 256) * 16777216 + h * 403) % 4294967296
    }
    return h
}

function slotOf(userId, n) {
    return fnv1a(userId) % (n || slots)
}

// r, g, b in 0..1 to [h, s, l] in 0..1
function rgbToHsl(r, g, b) {
    var max = Math.max(r, g, b), min = Math.min(r, g, b)
    var l = (max + min) / 2
    if (max === min) return [0, 0, l]
    var d = max - min
    var s = l > 0.5 ? d / (2 - max - min) : d / (max + min)
    var h
    if (max === r) h = (g - b) / d + (g < b ? 6 : 0)
    else if (max === g) h = (b - r) / d + 2
    else h = (r - g) / d + 4
    return [h / 6, s, l]
}

function hueToRgb(p, q, t) {
    if (t < 0) t += 1
    if (t > 1) t -= 1
    if (t < 1 / 6) return p + (q - p) * 6 * t
    if (t < 1 / 2) return q
    if (t < 2 / 3) return p + (q - p) * (2 / 3 - t) * 6
    return p
}

function hex2(v) {
    var s = Math.round(Math.max(0, Math.min(1, v)) * 255).toString(16)
    return s.length < 2 ? "0" + s : s
}

// [h, s, l] to "#rrggbb" (StyledText's <font color> takes it as it is)
function hslToHex(h, s, l) {
    var r, g, b
    if (s === 0) {
        r = g = b = l
    } else {
        var q = l < 0.5 ? l * (1 + s) : l + s - l * s
        var p = 2 * l - q
        r = hueToRgb(p, q, h + 1 / 3)
        g = hueToRgb(p, q, h)
        b = hueToRgb(p, q, h - 1 / 3)
    }
    return "#" + hex2(r) + hex2(g) + hex2(b)
}

// n colours at the highlight's saturation and lightness, their hues evenly
// round the wheel and half a step off the highlight's own; light: the
// ambience is light (Theme.DarkOnLight). r, g, b: the highlight, 0..1
function palette(r, g, b, light, n) {
    n = n || slots
    var hsl = rgbToHsl(r, g, b)
    var s = Math.max(hsl[1], minSaturation)
    var l = light ? Math.max(lightMin, Math.min(hsl[2], lightMax)) : Math.max(darkMin, Math.min(hsl[2], darkMax))
    var out = []
    for (var k = 0; k < n; k++) {
        var h = hsl[0] + (k + 0.5) / n
        out.push(hslToHex(h - Math.floor(h), s, l))
    }
    return out
}

// monochrome (Settings > App, 0.9.3 I3): n shades of the highlight
// itself, its hue and saturation, the lightness in even steps across a
// band readable on the ambience (lighter ones on a dark ambience, darker
// on a light one)
var monoShades = 4
var monoDark = [0.55, 0.85]
var monoLight = [0.22, 0.46]
function shades(r, g, b, light, n) {
    n = n || monoShades
    var hsl = rgbToHsl(r, g, b)
    var band = light ? monoLight : monoDark
    var out = []
    for (var k = 0; k < n; k++)
        out.push(hslToHex(hsl[0], hsl[1], band[0] + (band[1] - band[0]) * (n > 1 ? k / (n - 1) : 0)))
    return out
}

// the colour of a person: their slot in the palette; none without an ID
function colourOf(userId, colours) {
    return userId && colours && colours.length ? colours[slotOf(userId, colours.length)] : ""
}

// a name as StyledText in its person's colour, escaped; without an ID (or
// colours) escaped only, in the label's own colour
function styledName(name, userId, colours) {
    var c = colourOf(userId, colours)
    return c ? "<font color=\"" + c + "\">" + Markup.escaped(name) + "</font>" : Markup.escaped(name)
}

// names[i] in the colour of ids[i], joined by ", " (read by): a name
// without its ID stays in the label's colour
function styledNames(names, ids, colours) {
    var out = []
    for (var i = 0; names && i < names.length; i++)
        out.push(styledName(names[i], ids ? ids[i] : "", colours))
    return out.join(", ")
}

// the person a link names: "@user:server" from a matrix.to link
// (https://matrix.to/#/@user:server, its "@" and ":" percent-encoded or
// not, "?via=" after it) or a matrix: URI (matrix:u/user:server); "" for
// any other link (a room, an alias, an event, a web page)
function linkedUser(href) {
    var h = String(href || "").replace(/&amp;/g, "&")
    var m = /^https?:\/\/matrix\.to\/#\/([^?\/]+)(?:[?].*)?$/i.exec(h)
    var id
    if (m) {
        try { id = decodeURIComponent(m[1]) } catch (e) { return "" }
    } else {
        m = /^matrix:u\/([^?\/]+)(?:[?].*)?$/i.exec(h)
        if (!m) return ""
        try { id = "@" + decodeURIComponent(m[1]) } catch (e) { return "" }
    }
    return /^@[^:\s]+:\S+$/.test(id) ? id : ""
}

// styled text that starts with a name (escaped, as TimelineModel's thread
// line "name: text"): that name in its person's colour; as it was when it
// does not start so
function colourLead(html, name, userId, colours) {
    var s = String(html || ""), lead = Markup.escaped(name), c = colourOf(userId, colours)
    if (!c || !lead.length || s.indexOf(lead) !== 0) return s
    return "<font color=\"" + c + "\">" + lead + "</font>" + s.slice(lead.length)
}

var mentionLink = /<a href="([^"]*)">([\s\S]*?)<\/a>/g

// a message's rendered HTML (TimelineModel renderHtml: every link as
// <a href="...">) with each link to a person (a mention pill) in their
// colour: the text inside the link wrapped in <font>, so StyledText draws
// it in that colour and the link stays one to tap
function colourMentions(html, colours) {
    var s = String(html || "")
    if (!colours || !colours.length || (s.indexOf("matrix.to/#/") < 0 && s.indexOf("matrix:u/") < 0)) return s
    return s.replace(mentionLink, function (whole, href, inner) {
        var c = colourOf(linkedUser(href), colours)
        return c ? "<a href=\"" + href + "\"><font color=\"" + c + "\">" + inner + "</font></a>" : whole
    })
}

// whether newer continues older's run: both messages (kind "event", not a
// membership or state line), the same sender, at most gapMs apart. Any
// other row between them (a day, the unread line) breaks it. Rows:
// { kind, sender, type, ts } or null
function continues(older, newer, gapMs) {
    if (!older || !newer) return false
    if (older.kind !== "event" || newer.kind !== "event") return false
    if (isLine(older.type) || isLine(newer.type)) return false
    if (!older.sender || older.sender !== newer.sender) return false
    // either way: a local echo's time is this phone's, the next one's the server's
    return Math.abs((newer.ts || 0) - (older.ts || 0)) <= (gapMs === undefined ? runGapMs : gapMs)
}

function isLine(type) {
    return type === "membership" || type === "state"
}
