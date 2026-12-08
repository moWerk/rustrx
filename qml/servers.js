// SPDX-License-Identifier: GPL-3.0-or-later
.pragma library

// The login page's homeserver picker (0.9.3 G4): a short list of well-known
// public servers, each checked by hand on 2026-12-08 (its client API and
// what it offers for logins and sign-ups). The list is the author's to
// confirm; names only, the address comes from each server's .well-known.
var servers = [
    "matrix.org",
    "tchncs.de",
    "kde.org",
    "gnome.org",
    "mozilla.org",
    "unredacted.org",
    "nitro.chat"
]

// the server a typed address names: without a scheme, a path or spaces,
// lower case ("https://Matrix.org/" is "matrix.org")
function serverOf(typed) {
    var t = (typed || "").trim().toLowerCase()
    t = t.replace(/^[a-z]+:\/\//, "")
    var slash = t.indexOf("/")
    return slash >= 0 ? t.slice(0, slash) : t
}

// the picker's choice for a typed address: one of the list's, else
// "other" for anything typed, else "" (the server in the Matrix ID)
function choiceOf(typed) {
    var s = serverOf(typed)
    if (!s.length) return ""
    return servers.indexOf(s) >= 0 ? s : "other"
}
