// SPDX-License-Identifier: GPL-3.0-or-later
.pragma library

// The poll history's list (PollHistoryPage). Plain functions, so tests/
// can run them under node.

// The core's polls (newest first) as the page lists them: the open ones,
// then the ended ones, each still newest first; each a copy with its
// `section` ("open" or "ended") and `header` on the first of a section
// (its section line, as the members list draws them).
function shelved(polls) {
    var open = [], ended = []
    for (var i = 0; i < polls.length; i++) {
        var p = polls[i]
        if (!p || !p.event_id) continue
        var copy = {}
        for (var k in p) copy[k] = p[k]
        copy.section = p.ended === true ? "ended" : "open"
        ;(p.ended === true ? ended : open).push(copy)
    }
    if (open.length) open[0].header = true
    if (ended.length) ended[0].header = true
    return open.concat(ended)
}

// all votes of a poll's answers
function total(answers) {
    var t = 0
    for (var i = 0; i < answers.length; i++) t += answers[i].count || 0
    return t
}
