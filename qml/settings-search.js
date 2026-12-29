// SPDX-License-Identifier: GPL-3.0-or-later
.pragma library

// The settings search (pages/settings/SettingsSearchPage.qml, the author's
// spec of 12-01, after Android's): every word typed must begin a word of
// the setting's name, its description, hints and choices, or its place
// (tab, sub-page, section), in upper or lower case alike. "Priv" finds the
// whole Privacy tab, "chat" all of App > Chat view.

// the words of a text, split at spaces and punctuation (any script's
// letters stay); a %1 and markup left out
function words(text) {
    return String(text || "").toLowerCase().replace(/<[^>]*>/g, " ").replace(/%\d/g, " ")
        .split(/[\s.,;:!?()\[\]{}"'\/\\+*=&|<>@#%~\u201c\u201d\u201e\u2019\u00ab\u00bb\u2026\u2013\u2014-]+/)
        .filter(function (w) { return w.length > 0 })
}

// item: { label, texts: [], place: [] } as shown, translated, and
// `english`, the same texts in English (the index's en): English words find
// a setting in every language (the author, 12-29), results stay translated
function haystack(item) {
    return words([item.label].concat(item.texts || [], item.place || [], [item.english || ""]).join(" "))
}

function matches(item, query) {
    var typed = words(query)
    if (typed.length === 0) return true
    var have = haystack(item)
    for (var i = 0; i < typed.length; i++) {
        var found = false
        for (var j = 0; j < have.length && !found; j++)
            found = have[j].indexOf(typed[i]) === 0
        if (!found) return false
    }
    return true
}

// the items that match, in the order of the pages
function filter(items, query) {
    return items.filter(function (it) { return matches(it, query) })
}
