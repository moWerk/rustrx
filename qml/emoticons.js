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

// "Replace emoticons with emoji" (Settings > App, off by default): a typed
// ":)" becomes 🙂 once a space or a new line follows it, as Element's
// autoReplaceEmoji does. Only a whole word is replaced (start of the text
// or white space before it), never inside inline code or a code block, so
// "http://" or "ID:D" stay as they are. Plain functions for tests/.

var table = {
    ":)": "🙂", ":-)": "🙂",
    ":(": "🙁", ":-(": "🙁",
    ":D": "😄", ":-D": "😄",
    ";)": "😉", ";-)": "😉",
    ":P": "😛", ":p": "😛", ":-P": "😛", ":-p": "😛",
    ":o": "😮", ":O": "😮", ":-o": "😮", ":-O": "😮",
    ":'(": "😢",
    ":|": "😐", ":-|": "😐",
    ":/": "😕", ":-/": "😕",
    ":*": "😘", ":-*": "😘",
    "<3": "❤️", "</3": "💔",
    "xD": "😆", "XD": "😆"
}

// inside code: an odd number of ``` before, or (outside blocks) of a
// backtick (written as \u0060: ES5 has no template literals, and the
// tests look for the character)
var tick = "\u0060"
var fence = tick + tick + tick
function inCode(before) {
    var fences = before.split(fence)
    if ((fences.length - 1) % 2 === 1) return true
    var ticks = fences.join("").split(tick).length - 1
    return ticks % 2 === 1
}

// text just changed and the cursor stands after a space or a line break:
// { text, cursor } with the emoticon before it replaced, or null
function replaced(text, cursor) {
    var t = String(text || "")
    if (cursor < 2 || cursor > t.length) return null
    var after = t.charAt(cursor - 1)
    if (after !== " " && after !== "\n") return null
    var end = cursor - 1
    var start = end
    while (start > 0 && !/\s/.test(t.charAt(start - 1))) start--
    var word = t.slice(start, end)
    if (!table.hasOwnProperty(word)) return null
    if (inCode(t.slice(0, start))) return null
    var emoji = table[word]
    return { text: t.slice(0, start) + emoji + t.slice(end), cursor: cursor - word.length + emoji.length }
}
