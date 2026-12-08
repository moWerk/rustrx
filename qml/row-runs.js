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

// What a timeline row shows besides itself, from its neighbours (rows
// newest first: index + 1 is the older one; TimelineModel.runRow gives
// { kind, sender, type, ts }). Plain functions for tests/.

// "N hours later" above a message (nheko's): more than an hour since the
// message before it on the same day. A day's divider between the two says
// it already, the unread line is looked past. older(i): the row i steps
// older, or null. Whole hours, 0 for none
var hourMs = 3600000
function gapHours(self, older) {
    if (!self || self.kind !== "event") return 0
    for (var i = 1; i <= 2; i++) {
        var o = older(i)
        if (!o) return 0
        if (o.kind === "readmarker") continue
        if (o.kind !== "event") return 0
        var gap = self.ts - o.ts
        return gap > hourMs ? Math.floor(gap / hourMs) : 0
    }
    return 0
}

// A run of removed messages one after another shows as one line (Element
// X's): { count, shown } for the row, count the run's length (1: alone, a
// row as before), shown whether this row is the one that stands for it
// (the newest of the run, lowest index); the rest are hidden. at(row): the
// row, or null. A day's divider or anything else ends a run. A run the
// reader opened (a row of it "open", TimelineModel.openRun) shows each
// message: count 1, shown, as a removed message alone.
var maxRun = 500
function removedRun(row, at) {
    var self = at(row)
    if (!removed(self)) return { count: 0, shown: true }
    var newer = 0, older = 0, open = self.open === true, r
    while (newer < maxRun && removed(r = at(row - newer - 1))) { newer++; open = open || r.open === true }
    while (older < maxRun && removed(r = at(row + older + 1))) { older++; open = open || r.open === true }
    if (open) return { count: 1, shown: true }
    return { count: newer + older + 1, shown: newer === 0 }
}
function removed(r) {
    return !!r && r.kind === "event" && r.type === "redacted"
}

// The floating date badge (DateBadge.qml): the time of the topmost row in
// view, or of the next newer one when that row has none (the unread line,
// the timeline's start); 0 when none is found within a few rows. Rows
// newest first, so newer is a lower index; top -1 (nothing there) is 0.
function dayAt(top, at) {
    for (var i = top, n = 0; i >= 0 && n < 4; i--, n++) {
        var r = at(i)
        if (r && r.ts > 0) return r.ts
    }
    return 0
}
