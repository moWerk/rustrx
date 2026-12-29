#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write qml/pages/settings/settings-index.js, what the settings search
lists (SettingsSearchPage.qml), from the settings pages themselves: every
item there with an objectName is one entry, keyed by it, with the text ids
it shows (its name, its description and hints, a choice box's choices) and
its place (the tab, the sub-page, the section header above it), which are
its keywords too. Nothing is typed twice: a new switch only needs its
objectName, then this script run again (tests/test_settings_search.py fails
until it is).
usage: settings-index.py [--check]"""

import html
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DIR = ROOT / "qml/pages/settings"
OUT = DIR / "settings-index.js"

# the four tabs (SettingsPage.qml's tabModel) and their titles' ids
TABS = {
    "AccountTab.qml": ("account", "rustrx-he-settings-account"),
    "PrivacyTab.qml": ("privacy", "rustrx-he-settings-privacy"),
    "AppTab.qml": ("app", "rustrx-he-settings-app"),
    "AboutTab.qml": ("about", "rustrx-he-settings-about"),
}
# the sub-pages and the tab each is opened from
PAGES = {
    "EncryptionPage.qml": "account",
    "DevicesPage.qml": "account",
    "LinkDevicePage.qml": "account",
    "KeywordsPage.qml": "app",
    "MenuOrderPage.qml": "app",
    "HiddenListsPage.qml": "app",
    "NotificationCheckPage.qml": "account",
}
# dialogs on the way of an action, not places one looks for a setting
# (and the push rules editor: its rows are the server's rules, found
# through its own row on Account)
SKIP = {"LogoutDialog.qml", "ExportWipeDialog.qml", "RecoveryKeyDialog.qml", "SettingsSearchPage.qml", "PushRulesPage.qml"}

# what a setting is; the first five must always be found by the search
REQUIRED = ("TextSwitch", "ChoiceBox", "Slider", "LinkRow", "ToneButton")
OPTIONAL = ("PageButton", "TextField", "PictureChoice")
# the properties whose texts are searched; the name is label:, text: or
# (a picture's) title:
SEARCHED = ("text", "label", "description", "hint", "placeholderText", "title")


def masked(src):
    """The source with // comments blanked and string contents replaced by
    x, so braces and colons in texts do not count; same length."""
    out, i, n = list(src), 0, len(src)
    while i < n:
        c = src[i]
        if c == '"' or c == "'":
            j = i + 1
            while j < n and src[j] != c:
                j += 2 if src[j] == "\\" else 1
            for k in range(i + 1, min(j, n)):
                if out[k] != "\n":
                    out[k] = "x"
            i = j + 1
        elif src.startswith("//", i):
            j = src.find("\n", i)
            j = n if j < 0 else j
            for k in range(i, j):
                out[k] = " "
            i = j
        else:
            i += 1
    return "".join(out)


def blocks(src, m):
    """Each object declaration `Type {` as (type, start, open, end)."""
    out = []
    for d in re.finditer(r"\b([A-Z]\w*)\s*\{", m):
        depth, j = 0, d.end() - 1
        while j < len(m):
            if m[j] == "{":
                depth += 1
            elif m[j] == "}":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        out.append((d.group(1), d.start(), d.end() - 1, j))
    return out


def own_ids(src, m, b, inner):
    """(property, id) of the block's own qsTrId texts, in order; nested
    objects and handlers (a remorse text in onClicked) left out."""
    out = []
    for t in re.finditer(r'qsTrId\("([^"]+)"', src[b[2]:b[3]]):
        at = b[2] + t.start()
        if any(o[1] < at < o[3] for o in inner):
            continue
        prop = list(re.finditer(r"\b(\w+)\s*:(?!:)", m[b[2]:at]))
        if prop and prop[-1].group(1) in SEARCHED:
            out.append((prop[-1].group(1), t.group(1)))
    return out


def entries_of(path):
    src = path.read_text(encoding="utf-8")
    m = masked(src)
    bs = blocks(src, m)
    if path.name in TABS:
        tab, tab_title = TABS[path.name]
        page_title = None
    else:
        tab = PAGES[path.name]
        tab_title = [v[1] for v in TABS.values() if v[0] == tab][0]
        h = re.search(r'PageHeader\s*\{[^}]*?title:\s*qsTrId\("([^"]+)"', src, re.S) \
            or re.search(r'^\s*title:\s*qsTrId\("([^"]+)"', src, re.M)
        page_title = h.group(1) if h else None
    # dialogs made inside a page (AccountTab's password change) are no place
    hidden = [b for b in bs if b[0] in ("Component", "ContextMenu", "PullDownMenu")]
    out, problems, section = [], [], None
    for b in bs:
        if any(h[1] < b[1] < h[3] for h in hidden):
            continue
        if b[0] == "SectionHeader":
            ids = [i for p, i in own_ids(src, m, b, []) if p == "text"]
            section = ids[0] if ids else None
            continue
        if b[0] not in REQUIRED + OPTIONAL:
            continue
        inner = [o for o in bs if b[1] < o[1] < b[3]]
        ids = own_ids(src, m, b, inner)
        name = re.search(r'^\s*objectName:\s*"([^"]*)"', src[b[2]:b[3]], re.M)
        if not any(p in ("text", "label", "title") for p, _ in ids):
            continue          # no fixed name (a note's row): nothing to find it by
        line = src.count("\n", 0, b[1]) + 1
        if not name:
            if b[0] in REQUIRED:
                problems.append("%s:%d: %s without an objectName" % (path.name, line, b[0]))
            continue
        label = [i for p, i in ids if p == "label"] or [i for p, i in ids if p == "text"] \
            or [i for p, i in ids if p == "title"]
        texts = []
        for _, i in ids:
            if i != label[0] and i not in texts:
                texts.append(i)
        place = [tab_title] + ([page_title] if page_title else []) + ([section] if section else [])
        # the item's own visible: binding (one line), so the search can leave
        # out what is hidden right now (the author, 12-02)
        own = src[b[2]:b[3]]
        for o in inner:
            own = own.replace(src[o[1]:o[3]], "")
        vis = re.search(r'^\s*visible:\s*(.+?)\s*$', own, re.M)
        when = vis.group(1) if vis else ""
        out.append({"key": name.group(1), "file": path.name, "tab": tab,
                    "place": place, "label": label[0], "texts": texts, "when": when})
    return out, problems


def build():
    entries, problems = [], []
    files = sorted(p for p in DIR.glob("*.qml") if p.name not in SKIP)
    unknown = [p.name for p in files if p.name not in TABS and p.name not in PAGES]
    problems += ["%s: a settings page the index does not know (TABS or PAGES)" % n for n in unknown]
    order = list(TABS) + list(PAGES)
    for p in sorted((p for p in files if p.name in order), key=lambda p: order.index(p.name)):
        e, pr = entries_of(p)
        entries += e
        problems += pr
    keys = [e["key"] for e in entries]
    problems += ["objectName %r used twice" % k for k in sorted({k for k in keys if keys.count(k) > 1})]
    return entries, problems


def english_texts():
    """id -> the English source text, from the English .ts (the //% texts)."""
    ts = (ROOT / "translations/harbour-rustrx.ts").read_text(encoding="utf-8")
    return {m.group(1): html.unescape(m.group(2))
            for m in re.finditer(r'<message id="([^"]+)"[^>]*>\s*<source>(.*?)</source>', ts, re.S)}


def english_of(e, en):
    """The entry's English words (its place, name, description, hints and
    choices), so a search on a phone in another language also finds it by
    English words (the author, 12-29: "hide join" on a German phone)."""
    ids = e["place"] + [e["label"]] + e["texts"]
    return re.sub(r"\s+", " ", re.sub(r"%\d", " ", " ".join(en.get(i, "") for i in ids))).strip()


def render(entries):
    def arr(xs):
        return "[" + ", ".join('"%s"' % x for x in xs) + "]"
    lines = ["// SPDX-License-Identifier: GPL-3.0-or-later",
             ".pragma library",
             "",
             "// Written by tools/settings-index.py from the settings pages: do not edit.",
             "// key: the item's objectName; file: its page; tab: its tab's kind; the",
             "// rest are text ids: place (tab, sub-page, section: also its keywords),",
             "// label (its name) and texts (its description, hints and choices); when: its",
             "// own visible: binding, evaluated by the search page where it can be;",
             "// en: the English texts of those ids, searched in every language.",
             "var entries = ["]
    en = english_texts()
    for i, e in enumerate(entries):
        lines.append('    { key: "%s", file: "%s", tab: "%s", place: %s, label: "%s", texts: %s, when: %s, en: %s }%s'
                     % (e["key"], e["file"], e["tab"], arr(e["place"]), e["label"], arr(e["texts"]),
                        json.dumps(e["when"]), json.dumps(english_of(e, en), ensure_ascii=False),
                        "," if i < len(entries) - 1 else ""))
    lines.append("]")
    return "\n".join(lines) + "\n"


def main(argv):
    entries, problems = build()
    if problems:
        print("\n".join(problems), file=sys.stderr)
        return 1
    text = render(entries)
    if "--check" in argv:
        if not OUT.exists() or OUT.read_text(encoding="utf-8") != text:
            print("%s is out of date: run tools/settings-index.py" % OUT.relative_to(ROOT), file=sys.stderr)
            return 1
        return 0
    OUT.write_text(text, encoding="utf-8")
    print("%d entries" % len(entries))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
