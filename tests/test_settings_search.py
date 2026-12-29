# SPDX-License-Identifier: GPL-3.0-or-later
"""The settings search (the author's spec of 12-01 and 12-02): its index,
qml/pages/settings/settings-index.js, written by tools/settings-index.py
from the pages, and its matcher, qml/settings-search.js, run under node.

Planted-bugs: a new switch without an objectName (the search would not
know it); the index not written again after a change; a matcher that
finds "ivacy" inside "Privacy" or that is case-sensitive; a page without
the field or a page with entries but no way to light them."""

import html
import importlib.util
import json
import re
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
SETTINGS = ROOT / "qml/pages/settings"
NODE = shutil.which("node")

spec = importlib.util.spec_from_file_location("settings_index", ROOT / "tools/settings-index.py")
gen = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gen)


def index():
    src = (SETTINGS / "settings-index.js").read_text(encoding="utf-8")
    body = src[src.index("var entries = ") + len("var entries = "):]
    body = re.sub(r"(\{ |, )(\w+):", r'\1"\2":', body)
    return json.loads(body)


def english():
    ts = (ROOT / "translations/harbour-rustrx.ts").read_text(encoding="utf-8")
    return {m.group(1): html.unescape(m.group(2))
            for m in re.finditer(r'<message id="([^"]+)"[^>]*>\s*<source>(.*?)</source>', ts, re.S)}


def test_index_is_written_from_the_pages():
    entries, problems = gen.build()
    assert not problems, problems
    assert subprocess.run(["python3", str(ROOT / "tools/settings-index.py"), "--check"]).returncode == 0


def test_every_switch_and_choice_is_in_the_index():
    """Read apart from the generator: each TextSwitch, ChoiceBox, Slider and
    LinkRow on a settings page has an objectName that the index holds."""
    keys = {e["key"]: e for e in index()}
    missing = []
    for p in sorted(SETTINGS.glob("*.qml")):
        if p.name in gen.SKIP:
            continue
        lines = p.read_text(encoding="utf-8").splitlines()
        for i, line in enumerate(lines):
            if not re.match(r"^\s*(TextSwitch|ChoiceBox|Slider|LinkRow)\s*\{", line):
                continue
            head = "\n".join(lines[i:i + 4])
            name = re.search(r'objectName:\s*"([^"]+)"', head)
            # the notes' rows carry no fixed text of their own
            if not name and "modelData" in "\n".join(lines[i:i + 6]):
                continue
            if not name or name.group(1) not in keys or keys[name.group(1)]["file"] != p.name:
                missing.append("%s:%d" % (p.name, i + 1))
    assert not missing, missing
    assert len(keys) == len(index())


def test_entries_show_their_items_own_texts():
    tr = english()
    for e in index():
        src = (SETTINGS / e["file"]).read_text(encoding="utf-8")
        assert 'objectName: "%s"' % e["key"] in src, e["key"]
        for tid in [e["label"]] + e["texts"] + e["place"]:
            assert tid in tr, (e["key"], tid)
        assert e["place"][0] == dict(gen.TABS.values())[e["tab"]], e["key"]


def test_the_search_opens_from_the_tab_bar_and_its_entries_jump():
    # the author, 12-02: a magnifying glass in line with the tabs, as the
    # main page's filter icon, and no search field on the pages
    # (planted-bug: put the field back on a page, or drop the button)
    for name in list(gen.TABS) + list(gen.PAGES):
        src = (SETTINGS / name).read_text(encoding="utf-8")
        assert "SettingsSearchField" not in src, name
    settings_page = (ROOT / "qml/pages/SettingsPage.qml").read_text(encoding="utf-8")
    button = settings_page[settings_page.index('objectName: "settingsSearchButton"'):]
    assert 'pageStack.push(Qt.resolvedUrl("settings/SettingsSearchPage.qml"))' in button[:900]
    assert "icon-m-search" in button[:1600]
    for name in {e["file"] for e in index()}:
        src = (SETTINGS / name).read_text(encoding="utf-8")
        assert "SettingsJump {" in src and "searchJump.go(" in src, name
        if name in gen.TABS:
            assert 'settings.jumpFile !== "%s"' % name in src, name
    page = (ROOT / "qml/pages/SettingsPage.qml").read_text(encoding="utf-8")
    assert 'objectName: "settings"' in page and "function jumpTo(file, key)" in page


def shown():
    """The index as the search page builds it, in English."""
    tr = english()
    def t(i):
        return re.sub(r"%\d", "", tr[i]).strip()
    return [{"key": e["key"], "tab": e["tab"], "label": t(e["label"]),
             "texts": [t(i) for i in e["texts"]], "place": [t(i) for i in e["place"]]} for e in index()]


def run(expr, items):
    src = (ROOT / "qml/settings-search.js").read_text(encoding="utf-8").replace(".pragma library", "")
    script = src + "\nvar items = %s;\nprocess.stdout.write(JSON.stringify(%s))" % (json.dumps(items), expr)
    out = subprocess.run([NODE, "-e", script], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def keys_for(query, items):
    return [i["key"] for i in run("filter(items, %s)" % json.dumps(query), items)]


@pytest.mark.skipif(not NODE, reason="no node")
def test_a_tab_or_section_name_finds_all_it_holds():
    items = shown()
    assert set(keys_for("Priv", items)) >= {i["key"] for i in items if i["tab"] == "privacy"}
    general = {i["key"] for i in items if i["place"] == ["App", "General appearance & behaviour"]}
    assert "reopen-last" in general and set(keys_for("behav", items)) >= general
    chat = {i["key"] for i in items if i["place"] == ["App", "Chat view"]}
    assert "read-markers" in chat and set(keys_for("chat view", items)) >= chat
    assert set(keys_for("encryption", items)) >= {"restore", "reset-identity", "keys-file"}


@pytest.mark.skipif(not NODE, reason="no node")
def test_match_is_word_prefix_any_case_over_label_hints_and_choices():
    items = shown()
    assert keys_for("REOPEN", items) == ["reopen-last"]
    # a description only ("2048 pixels" is in the hint, not the name)
    assert keys_for("2048", items) == ["downscale"]
    # a choice of a choice box
    assert "send-key" in keys_for("ctrl", items)
    # every word must be found, each at the start of a word
    assert keys_for("gif loop", items) == ["gif-loop"]
    assert keys_for("ivacy", items) == []
    assert keys_for("", items) == [i["key"] for i in items]


def shown_in(rel):
    """The index as the search page builds it on a phone in the language
    of the .ts `rel` (its translation, else the English text), with the
    index's English words beside it."""
    ts = (ROOT / rel).read_text(encoding="utf-8")
    tr = {m.group(1): html.unescape(m.group(2))
          for m in re.finditer(r'<message id="([^"]+)"[^>]*>.*?<translation[^>]*>(.*?)</translation>', ts, re.S)
          if m.group(2).strip()}
    en = english()
    def t(i):
        return re.sub(r"%\d", "", tr.get(i, en[i])).strip()
    return [{"key": e["key"], "tab": e["tab"], "label": t(e["label"]), "texts": [t(i) for i in e["texts"]],
             "place": [t(i) for i in e["place"]], "english": e["en"]} for e in index()]


@pytest.mark.skipif(not NODE, reason="no node")
def test_english_words_find_a_setting_in_german():
    """On a German phone "hide join" found nothing (the author, 12-29):
    the English texts are searched too, the German still. Planted-bug:
    haystack() without item.english. Planted-bug: the index's en without
    the item's own name (only its place)."""
    items = shown_in("translations/harbour-rustrx-de.ts")
    hide = [i for i in items if i["key"] == "hide-changes"][0]
    assert "hide" not in hide["label"].lower()
    assert "hide-changes" in keys_for("hide join", items)
    assert "hide-changes" in keys_for(hide["label"].split()[0], items)
    assert "restricted-mode" in keys_for("restricted", items)
    page = (SETTINGS / "SettingsSearchPage.qml").read_text(encoding="utf-8")
    assert 'english: e.en || ""' in page
