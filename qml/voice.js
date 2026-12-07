// SPDX-License-Identifier: GPL-3.0-or-later
.pragma library

// Voice messages: the speed toggle's steps. Plain functions, so tests/
// can run them under node.

// the speeds the toggle goes through, then back to the first
var rates = [1, 1.25, 1.5, 2]

// the step nearest to a stored speed (one written by an older version,
// or by hand into dconf)
function nearestRate(rate) {
    var r = Number(rate)
    if (!(r > 0)) return rates[0]
    var best = rates[0]
    for (var i = 1; i < rates.length; i++)
        if (Math.abs(rates[i] - r) < Math.abs(best - r)) best = rates[i]
    return best
}

// the toggle's next step
function nextRate(rate) {
    var i = rates.indexOf(nearestRate(rate))
    return rates[(i + 1) % rates.length]
}
