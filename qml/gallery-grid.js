// SPDX-License-Identifier: GPL-3.0-or-later
.pragma library

// A gallery message's grid (components/GalleryGrid.qml, MSC4274): how many
// across, which cell a tap is on, and the key an item's paths come under.
// Plain ES5, so tests/ can run it under node.

// one alone fills the width; two or four go two across, the rest three
function columns(count) {
    return count === 1 ? 1 : count === 2 || count === 4 ? 2 : 3
}

// the cell at x, y (the grid's coordinates) of count square cells of side
// cell with gap between them, in rows of `across`; -1 outside or between
function cellAt(x, y, count, across, cell, gap) {
    if (x < 0 || y < 0 || cell <= 0) return -1
    var step = cell + gap
    var c = Math.floor(x / step), r = Math.floor(y / step)
    if (c >= across || x - c * step >= cell || y - r * step >= cell) return -1
    var i = r * across + c
    return i < count ? i : -1
}

// the bridge's key for item i of the event (TimelineModel::galleryKey)
function key(eventId, i) {
    return eventId + "|" + i
}
