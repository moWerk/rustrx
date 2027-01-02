# SPDX-License-Identifier: GPL-3.0-or-later
"""Static checks over the whole tree: the wiring between the three
languages, names that must agree across files, and the Qt 5.6 traps that
cost builds before. They read the sources the way the compilers and the
QML engine will, without building anything.

Each test says which bug it exists to catch ("Planted-bug:"); it was
trusted only after failing against that bug planted on purpose."""

import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def files(*globs):
    out = []
    for g in globs:
        out += sorted(p for p in ROOT.glob(g) if "twemoji" not in p.parts)
    return out


QML = files("qml/**/*.qml")
QML_JS = QML + files("qml/**/*.js")
CPP = files("src/*.cpp", "src/*.h")
RUST = files("core/src/**/*.rs")


def code(path):
    """A file's text without its // comments (a :// in a URL is kept)."""
    out = []
    for line in path.read_text(encoding="utf-8").splitlines():
        cut = re.search(r"(?<!:)//", line)
        out.append(line[:cut.start()] if cut else line)
    return "\n".join(out)


def snake(name):
    return re.sub(r"(?<!^)([A-Z])", r"_\1", name).lower()


# --- commands: UI -> core ---

def protocol_commands():
    """The command names the core accepts: protocol.rs's enum, snake_case
    (serde tag "cmd", rename_all snake_case)."""
    src = read("core/src/protocol.rs")
    body = src[src.index("pub(crate) enum Command"):]
    body = body[:body.index("\n}\n")]
    return {snake(v) for v in re.findall(r"^    ([A-Z][A-Za-z]+)\b", body, re.M)}


def sent_commands():
    """Every command name the QML and the C++ send, with where."""
    sent = {}
    for p in QML_JS + CPP:
        s = p.read_text(encoding="utf-8")
        names = re.findall(r'\bcmd\s*:\s*"([a-z_]+)"', s)
        names += re.findall(r'\{\s*"cmd"\s*,\s*"([a-z_]+)"', s)
        for n in names:
            sent.setdefault(n, set()).add(p.relative_to(ROOT).as_posix())
    return sent


# accepted by the core but sent by nothing in the UI, each with its reason
UNSENT_ALLOWED = {
    "refresh_rooms": "for tests through tools/test/dev.sh (kept by the 0.4.6 audit)",
    "dev_ring": "TEST ONLY: a made-up ring through tools/test/dev.sh (DevHook.h)",
}


def test_every_sent_command_exists_in_the_protocol():
    """Planted-bug: rename "leave_room" in RoomDelegate.qml to "leave"; the
    core would answer with an error event that nothing shows."""
    unknown = {n: sorted(w) for n, w in sent_commands().items()
               if n not in protocol_commands()}
    assert not unknown


def test_every_protocol_command_is_sent_or_listed():
    """A command nothing sends is dead code in the core, or a feature whose
    UI went missing. Planted-bug: delete the "mark_read" send in QML."""
    unsent = protocol_commands() - set(sent_commands())
    assert unsent == set(UNSENT_ALLOWED), unsent


def test_the_command_list_is_the_documented_contract():
    """Adding or removing a command is a reviewed act: update this list
    and docs/PROTOCOL.md with it. Planted-bug: add a variant to the enum."""
    doc = read("docs/PROTOCOL.md")
    missing = sorted(n for n in protocol_commands() if f"`{n}`" not in doc)
    assert not missing


# --- events: core -> UI ---

def emitted_events():
    out = {}
    for p in RUST:
        for n in re.findall(r'"ev"\s*:\s*"([a-z_]+)"', p.read_text(encoding="utf-8")):
            out.setdefault(n, set()).add(p.relative_to(ROOT).as_posix())
    return out


def handled_events():
    """The names Rustrx::onEvent dispatches on."""
    return set(re.findall(r'type\s*==\s*QLatin1String\("([a-z_]+)"\)', read("src/Rustrx.cpp")))


def test_every_emitted_event_is_handled():
    """Planted-bug: rename "paginated" in the core; the chat would never
    learn that older messages came."""
    assert not set(emitted_events()) - handled_events()


def test_every_recovery_key_emitter_sends_the_field_the_ui_reads():
    """The dialog reads "recovery_key"; a reset that sent "key" showed an
    empty recovery key. Planted-bug: send "key" in recovery_reset."""
    ui = read("src/Rustrx.cpp")
    assert 'ev.value("recovery_key")' in ui
    emits = [m for f in RUST for m in re.findall(r'json!\(\{"ev": "recovery_key"[^}]*\}', f.read_text())]
    assert emits
    for e in emits:
        assert '"recovery_key": ' in e[len('json!({"ev": "recovery_key"'):], e


def test_every_handled_event_is_emitted():
    """A handler for an event the core never sends is a renamed event or
    dead code. Planted-bug: rename the "rooms" dispatch in Rustrx.cpp."""
    assert not handled_events() - set(emitted_events())


def test_every_event_is_documented():
    """Planted-bug: emit a new event without a row in docs/PROTOCOL.md."""
    doc = read("docs/PROTOCOL.md")
    assert not sorted(n for n in emitted_events() if f"`{n}`" not in doc)


def test_the_protocol_version_agrees():
    """Planted-bug: bump PROTO in consts.rs only."""
    core = re.search(r"pub\(crate\) const PROTO\w*\s*:\s*\w+\s*=\s*(\d+)", read("core/src/consts.rs"))
    ui = re.search(r"\bkProto\s*=\s*(\d+)", read("src/Keys.h"))
    assert core and ui and core.group(1) == ui.group(1)


# --- QML -> C++ ---

def rustrx_members():
    h = read("src/Rustrx.h")
    names = set(re.findall(r"Q_PROPERTY\(\s*[\w:<>]+\s*\*?\s*(\w+)\s", h))
    names |= set(re.findall(r"Q_INVOKABLE\s+[\w:<>]+\s*[*&]?\s*(\w+)\s*\(", h))
    for section in re.findall(r"(?:signals|public slots):(.*?)(?=\n\s*(?:private|protected|public)\b|\Z)", h, re.S):
        names |= set(re.findall(r"\b(\w+)\s*\(", section))
    return names


def test_qml_uses_only_what_rustrx_has():
    """QML reads an undefined property as undefined and calls of an
    undefined method throw only when reached. Planted-bug: rename
    Q_INVOKABLE markRead in Rustrx.h."""
    members = rustrx_members()
    missing = {}
    for p in QML:
        for n in re.findall(r"(?<![\w-])rustrx\.([a-zA-Z_]\w*)", p.read_text(encoding="utf-8")):
            if n not in members:
                missing.setdefault(n, set()).add(p.name)
    assert not missing


def test_core_alias_is_bound_where_used():
    """Remorse callbacks run after their menu is gone, so they keep
    `core = rustrx` in a local. Planted-bug: drop that local in one file."""
    bad = [p.name for p in QML
           if "core.command(" in p.read_text(encoding="utf-8")
           and "core = rustrx" not in p.read_text(encoding="utf-8")]
    assert not bad


# --- names defined in one place ---

def test_tunables_used_are_defined():
    """Planted-bug: rename a property in Tunables.qml; its users would get
    undefined, which multiplies to NaN without an error."""
    defined = set(re.findall(r"\bproperty\s+\w+\s+(\w+)", read("qml/singletons/Tunables.qml")))
    used = set()
    for p in QML:
        used |= set(re.findall(r"\bTunables\.(\w+)", code(p)))
    assert not used - defined


def test_keys_used_are_defined():
    """Planted-bug: rename a constant in Keys.h (the compiler catches it too;
    this keeps the failure readable without the SDK)."""
    defined = set(re.findall(r"\b(k[A-Z]\w*)\s*(?:\[\]|=)", read("src/Keys.h")))
    used = set()
    for p in CPP:
        used |= set(re.findall(r"Keys::(k[A-Z]\w*)", p.read_text(encoding="utf-8")))
    assert not used - defined


def key_value(name):
    m = re.search(name + r'\s*\[\]\s*=\s*"([^"]+)"', read("src/Keys.h"))
    assert m, name
    return m.group(1)


def test_bus_names_agree_with_the_packaging():
    """The app's bus name and the push connector's name are written in the
    D-Bus activation files too. Planted-bug: rename kService in Keys.h."""
    bus, path, iface = key_value("kBusName"), key_value("kObjectPath"), key_value("kInterface")
    assert "Name=" + bus in read("dbus/net.mowerk.harbour_rustrx.service")
    desktop = read("harbour-rustrx.desktop")
    assert "X-Maemo-Service=" + bus in desktop
    assert "X-Maemo-Object-Path=" + path in desktop
    assert "X-Maemo-Method=" + iface + "." in desktop
    connector = re.search(r'kConnectorName\s*=\s*"([^"]+)"', read("src/UnifiedPush.cpp")).group(1)
    assert "Name=" + connector in read("dbus/" + connector + ".service")
    assert (ROOT / "systemd" / key_value("kStandInUnit")).exists()
    assert (ROOT / "systemd" / key_value("kOpenUnit")).exists()
    assert "background" == key_value("kBackgroundFlag")
    assert "/" + key_value("kBackgroundFlag") in read("systemd/harbour-rustrx.service")



def test_units_started_through_path_units():
    """The sandbox asks for the stand-in and the app by writing a request
    file in its config folder; a path unit for each starts the fixed unit
    (least privilege). Each path unit watches the file Keys.h names, starts the unit Keys.h names, is
    installed, wanted by the session, started on install and stopped on
    uninstall. Planted-bug: AppLaunch back in the profile; a path unit
    watching another file; StartUnit called again; no start in %post."""
    desktop = read("harbour-rustrx.desktop")
    perms = re.search(r"^Permissions=(.*)$", desktop, re.M).group(1).split(";")
    assert "AppLaunch" not in perms, perms
    for f in ("src/Handover.cpp", "src/main.cpp", "src/Rustrx.cpp", "src/Keys.h"):
        assert "systemd1" not in read(f) and "StartUnit" not in read(f), f
    folder = "%h/.config/net.mowerk/harbour-rustrx/"
    assert "ConditionPathExists=" + folder + key_value("kBackgroundFlag") in read("systemd/harbour-rustrx.service")
    spec = read("rpm/harbour-rustrx.spec")
    pro = read("harbour-rustrx.pro")
    install = spec[spec.index("\n%install\n"):spec.index("\n%pre\n")]
    files = spec[spec.index("\n%files\n"):]
    post = re.search(r"^%post\n(.*?)\n\n", spec, re.S | re.M).group(1)
    preun = re.search(r"^%preun\n(.*?)\n\n", spec, re.S | re.M).group(1)
    for path, request, unit in (("kStandInPathUnit", "kStandInRequest", "kStandInUnit"),
                                ("kOpenPathUnit", "kOpenRequest", "kOpenUnit")):
        name = key_value(path)
        text = read("systemd/" + name)
        assert re.search(r"^PathModified=" + re.escape(folder + key_value(request)) + "$", text, re.M), name
        assert re.search(r"^Unit=" + re.escape(key_value(unit)) + "$", text, re.M), name
        assert re.search(r"^WantedBy=post-user-session.target$", text, re.M), name
        assert "systemd/" + name in pro, name
        assert re.search(r"^ln -s \.\./%s %%\{buildroot\}%%\{_userunitdir\}/post-user-session\.target\.wants/%s$"
                         % (re.escape(name), re.escape(name)), install, re.M), name
        assert re.search(r"^%%\{_userunitdir\}/post-user-session\.target\.wants/%s$" % re.escape(name), files, re.M), name
        assert re.search(r"^%%\{_userunitdir\}/%s$" % re.escape(name), files, re.M), name
        start = re.search(r"^systemctl-user start (.*) >/dev/null", post, re.M).group(1).split()
        stop = re.search(r"^ *systemctl-user stop (.*) >/dev/null", preun, re.M).group(1).split()
        assert name in start and name in stop, name
    assert "systemctl-user daemon-reload" in post
    # only on an uninstall, not on an update
    assert '[ "$1" = 0 ]' in preun


def test_irreversible_actions_under_danger_zone():
    """What cannot be undone stands under the "Danger Zone" header at the
    end of its page (the author): the leave buttons, Log out now, Reset
    encryption, New recovery key, and lowering one's own role. The role box
    is one Component, loaded in place for others and under the header for
    oneself. Planted-bug: a button moved back above the header; the role
    box written out twice; the own-role Loader above the header."""
    header = 'qsTrId("rustrx-se-danger-zone")'
    for rel, ids in (("qml/pages/RoomInfoPage.qml", ["rustrx-me-leave-space-rooms", "rustrx-me-leave-space", "rustrx-me-leave-room"]),
                     ("qml/pages/settings/AccountTab.qml", ["rustrx-bt-log-out-now", "rustrx-bt-deactivate"]),
                     ("qml/pages/settings/EncryptionPage.qml", ["rustrx-bt-reset-identity", "rustrx-bt-new-recovery-key"])):
        text = code(ROOT / rel)
        at = text.index(header)
        for i in ids:
            assert text.index('qsTrId("%s")' % i) > at, (rel, i)
    user = code(ROOT / "qml/pages/UserPage.qml")
    assert user.count("ChoiceBox {") == 1
    assert user.count('qsTrId("rustrx-re-self-demote")') == 1
    assert user.count("sourceComponent: roleChoice") == 2
    own = re.search(r"Loader \{\s*id: ownRole\s*width: parent.width\s*active: !!page.info.is_self", user)
    assert own and own.start() > user.index(header)
    assert re.search(r"Loader \{\s*id: otherRole\s*width: parent.width\s*active: !page.info.is_self", user)


# --- translations ---

def test_every_qstrid_has_its_text_directly_above():
    """sailfishapp_i18n_idbased takes the English text from the //% line
    right above a qsTrId; an id used in several places needs it above one
    of them. Without it the id itself shows in the UI. Planted-bug: put a
    blank line between a //% and its only qsTrId."""
    defined, used = set(), {}
    for p in QML + CPP:
        lines = p.read_text(encoding="utf-8").splitlines()
        for i, line in enumerate(lines):
            for tid in re.findall(r'q[st]TrId\("([^"]+)"', line):
                used.setdefault(tid, f"{p.name}:{i + 1}")
                # lupdate takes it from above the statement, which may
                # begin a line or two higher; a blank line ends the search
                for back in lines[max(0, i - 3):i][::-1]:
                    if not back.strip():
                        break
                    if back.strip().startswith("//%"):
                        defined.add(tid)
                        break
    assert not {t: w for t, w in used.items() if t not in defined}


def test_translation_file_is_in_step():
    """translations/harbour-rustrx.ts is what a translator starts from.
    Planted-bug: add a qsTrId without running lupdate."""
    ts = set(re.findall(r'<message id="([^"]+)"', read("translations/harbour-rustrx.ts")))
    used = set()
    for p in QML + CPP:
        s = p.read_text(encoding="utf-8")
        used |= set(re.findall(r'q[st]TrId\("([^"]+)"', s))
    assert not used - ts, sorted(used - ts)[:20]
    assert not ts - used, sorted(ts - used)[:20]


def test_no_property_shares_a_name_with_an_id():
    """An id wins over a property of the same name in its file: a
    `property string age` on the Label with `id: age` made its text the
    Label itself ("Label_QMLTYPE_20...") in every room row (0.8.0-7).
    Planted-bug: give a property the name of an id in the same file."""
    bad = []
    for p in QML:
        s = p.read_text(encoding="utf-8")
        ids = set(re.findall(r"^\s*id:\s*(\w+)", s, re.M))
        # an alias may name the item it points at (property alias button: button)
        props = set(re.findall(r"^\s*(?:readonly\s+)?(?:default\s+)?property\s+(?!alias\b)[\w<>.]+\s+(\w+)", s, re.M))
        bad += ["%s: %s" % (p.name, n) for n in sorted(ids & props)
                # the page's handle on the composer in its list header, a
                # component of its own where the id is the composer's
                if (p.name, n) not in {("RoomPage.qml", "composer"), ("ThreadPage.qml", "composer")}]
    assert not bad, bad


def test_lupdate_takes_every_text():
    """The build runs lupdate itself: a //% it cannot attach to its
    qsTrId (another member before it on the line, a function in its
    arguments) leaves the id without English, and the phone shows the
    raw id (rustrx-se-debug-log, "Members (%n)"). The committed .ts hides
    it. Planted-bug: put `id: x;` before a `text: qsTrId(...)` under a //%."""
    import shutil, subprocess, tempfile
    tool = shutil.which("lupdate-qt5") or shutil.which("lupdate")
    if not tool:
        pytest.skip("no lupdate")
    with tempfile.TemporaryDirectory() as d:
        out = subprocess.run([tool, "qml", "src", "-ts", d + "/x.ts"], cwd=ROOT,
                             capture_output=True, text=True)
    bad = [l for l in (out.stdout + out.stderr).splitlines()
           if "Discarding unconsumed meta data" in l or "has no source" in l]
    assert not bad, bad


def test_counted_texts_have_english_plurals():
    """A text with %n shows the English of the .ts when no translation
    is installed; without its two forms it read "1 members". The .ts
    needs language="en" too, or lrelease drops the second form.
    Planted-bug: empty one numerusform, or remove the language."""
    ts = read("translations/harbour-rustrx.ts")
    assert re.search(r'<TS [^>]*\blanguage="en"', ts)
    counted = set()
    for p in QML + CPP:
        counted |= set(re.findall(r'q[st]TrId\("([^"]+)",\s*[^\s)]', p.read_text(encoding="utf-8")))
    bad = []
    for tid in sorted(counted):
        m = re.search(r'<message id="%s"( numerus="yes")?>(.*?)</message>' % re.escape(tid), ts, re.S)
        forms = re.findall(r"<numerusform>([^<]+)</numerusform>", m.group(2)) if m and m.group(1) else []
        if len(forms) != 2:
            bad.append(tid)
    assert not bad, bad


# --- Qt 5.6 (Sailfish OS) traps ---

ES5_TRAPS = [
    (r"=>", "arrow function"),
    (r"\?\.", "optional chaining"),
    (r"\?\?", "nullish coalescing"),
    (r"`", "template literal"),
    (r"\blet\s", "let"),
]


@pytest.mark.parametrize("pattern,what", ES5_TRAPS)
def test_qml_javascript_is_es5(pattern, what):
    """Qt 5.6's V4 engine is ES5: newer syntax is a parse error on the phone
    that the host's qmllint accepts. Planted-bug: one arrow function."""
    hits = []
    for p in QML_JS:
        for i, line in enumerate(p.read_text(encoding="utf-8").splitlines(), 1):
            code = line.split("//")[0] if "//" in line and "://" not in line else line
            # inside a plain string it is text (settings-index.js's English
            # words: "let", a backtick), not syntax
            code = re.sub(r'"(?:[^"\\]|\\.)*"', '""', code)
            if re.search(pattern, code):
                hits.append(f"{p.name}:{i}")
    assert not hits, what


def test_no_default_property_list():
    """Qt 5.6 cannot parse `default property list<T>`. Planted-bug: one."""
    hits = [p.name for p in QML if re.search(r"default\s+property\s+list<", code(p))]
    assert not hits


SILICA_PRIVATE_ALLOWED = {"MainPage.qml", "SettingsPage.qml", "MediaPage.qml"}  # TabView paging; see the hints file


def test_silica_private_only_where_allowed():
    """Private Silica API changes without notice between releases.
    Planted-bug: import it in another page."""
    users = {p.name for p in QML if "Sailfish.Silica.private" in p.read_text(encoding="utf-8")}
    assert users <= SILICA_PRIVATE_ALLOWED


# --- the reviewer's map ---

def test_every_source_file_is_in_the_review_hints():
    """review-and-architecture-hints.md is the map a reviewer reads first.
    Planted-bug: add a core module without naming it there."""
    hints = read("review-and-architecture-hints.md")
    missing = []
    for p in RUST + CPP + files("qml/*.qml", "qml/*.js", "qml/components/*.qml", "qml/singletons/*.qml"):
        if p.stem not in hints:
            missing.append(p.relative_to(ROOT).as_posix())
    assert not missing


LICENCE_EXEMPT = {
    "qml/emoji-data.js": "generated from Unicode data, its own licence note",
    "qml/emoji-names.js": "generated from Unicode data, its own licence note",
}


def test_every_source_file_has_a_licence_header():
    """The GPL header block of the other files (or an SPDX line) in the
    first lines. Planted-bug: a new file without one."""
    missing = []
    for p in RUST + CPP + QML_JS + files("tests/*.py", "tools/**/*.sh", "tools/*.py", "core/*.sh"):
        rel = p.relative_to(ROOT).as_posix()
        head = "".join(p.read_text(encoding="utf-8").splitlines(True)[:12])
        if rel not in LICENCE_EXEMPT and "GNU General Public License" not in head \
                and "SPDX-License-Identifier" not in head:
            missing.append(rel)
    assert not missing


def test_qmllint():
    """qmllint parses every QML file (with a newer Qt than the phone's; the
    ES5 and list<T> tests above cover what it lets through). Planted-bug:
    an unbalanced brace in one page."""
    import shutil
    import subprocess
    lint = shutil.which("qmllint-qt5") or shutil.which("qmllint")
    if not lint:
        pytest.skip("no qmllint")
    r = subprocess.run([lint] + [str(p) for p in QML], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr


# --- text from other people ---

def test_labels_default_to_plain_text():
    """Silica's Label renders AutoText by default, so a remote display name
    with a tag became StyledText and fetched its <img> (audit I1).
    Planted-bug: remove _defaultLabelFormat from the window."""
    assert re.search(r"_defaultLabelFormat:\s*Text\.PlainText", read("qml/harbour-rustrx.qml"))


def test_one_escaping_helper():
    """One source for escaping remote text into StyledText (markup.js);
    a hand-written copy forgot `>` or a field before (audit I4).
    Planted-bug: an inline .replace(/&/g, "&amp;") in a delegate."""
    copies = [p.name for p in QML_JS
              if p.name != "markup.js" and 'replace(/&/g' in code(p)]
    assert not copies


def test_external_links_go_through_one_gate():
    """Links from messages and servers are handed to other apps only by
    app.openExternal, which refuses file:, data: and the like (audit I3,
    I6, I7). Our own exported file is the one exception.
    Planted-bug: Qt.openUrlExternally(link) in a page."""
    hits = []
    for p in QML:
        for i, line in enumerate(code(p).splitlines(), 1):
            if "Qt.openUrlExternally(" in line:
                hits.append(f"{p.name}:{i}: {line.strip()}")
    allowed = [h for h in hits if h.startswith("harbour-rustrx.qml") and "Qt.openUrlExternally(url)" in h
               or 'Qt.openUrlExternally("file://" + path.split("/").map(encodeURIComponent).join("/"))' in h]
    assert hits == allowed and len(allowed) == 2, hits


# --- audits ---

def test_every_audit_has_its_ledger_and_is_listed():
    """docs/audits: a narrative and a .findings.json per audit, each in the
    index. Planted-bug: add an audit without its ledger."""
    import json
    folder = ROOT / "docs" / "audits"
    index = (folder / "README.md").read_text(encoding="utf-8")
    narratives = [p for p in folder.glob("*.md") if p.name != "README.md"]
    assert narratives
    for p in narratives:
        ledger = p.with_suffix(".findings.json")
        assert ledger.exists(), p.name
        data = json.loads(ledger.read_text(encoding="utf-8"))
        assert data["findings"] and all("id" in f and "status" in f for f in data["findings"])
        assert p.name in index, p.name


def test_dev_hook_takes_only_the_test_commands():
    """The dev D-Bus hook runs core commands for tests: only those on its
    allowlist (src/DevHook.h, audit S4; before, a refused list, audit I9),
    which must be real commands and none that hands over keys or the
    session, ends it, or sends or fetches files. Rustrx::dev checks it
    before anything runs. Planted-bug: export_keys on the allowlist.
    Planted-bug: the check dropped from Rustrx::dev."""
    src = read("src/DevHook.h")
    block = re.search(r"QMap<QString, QStringList> commands\{(.*?)\};", src, re.S)
    assert block
    allowed = set(re.findall(r'\{ "([a-z_]+)", \{', block.group(1)))
    # dev_ring: TEST ONLY, a made-up ring (the core refuses it without the flag too)
    assert allowed == {"call_start", "refresh_rooms", "dev_ring"}
    assert allowed <= protocol_commands()
    never = {"export_keys", "import_keys", "logout", "delete_device", "login_password",
             "login_sso", "login_oauth", "login_qr", "qr_check_code", "recovery_recover",
             "recovery_enable", "recovery_reset", "identity_reset", "push_set", "push_remove",
             "send_file", "get_media",
             # 0.9.1: every other device logged out; a room's key dropped
             "delete_other_devices", "discard_room_key"}
    assert not allowed & never
    dev = read("src/Rustrx.cpp")
    dev = dev[dev.index("QString Rustrx::dev("):]
    dev = dev[:dev.index("\n}\n")]
    assert "DevHook::refusal(req, token)" in dev
    assert dev.index("DevHook::refusal(req, token)") < dev.index("command(req)")
    # the two that add an account need the flag file's text (audit IPC8)
    assert "token = QString::fromUtf8(f.read(256)).trimmed()" in dev
    assert dev.index("QFile f(flag)") < dev.index("DevHook::refusal(req, token)")


def test_state_and_profile_rows_get_words_and_levels_refresh_the_settings():
    """The C2 check of 0.8.6-4: a profile change named by the user id,
    state rows (and with them Export chat and Select text, which take the
    row's body) as "m.room.power_levels changed", and the "/" list on old
    permissions after a role change. Planted-bug: the event type back in
    the body, or the levels handler left out of timeline_task's select."""
    ser = code(ROOT / "core/src/serialize.rs")
    arm = ser[ser.index("TimelineItemContent::OtherState(s) =>"):]
    arm = arm[:arm.index("}")]
    # the words as a kind (state_line, round 3 of the author's V1), state_text the fallback
    assert "state_line(" in arm and "event_type()" in arm
    prof = ser[ser.index("TimelineItemContent::ProfileChange(p) =>"):]
    prof = prof[:prof.index("TimelineItemContent::OtherState")]
    assert "profile_change_line(" in prof and "changed their profile" not in prof
    t = code(ROOT / "core/src/core/timeline.rs")
    task = t[t.index("async fn timeline_task("):]
    task = task[:task.index("\n    }\n")]
    assert "changes_room_settings(" in task and "event_handler_drop_guard" in task
    assert re.search(r"self\.room_settings\(room_id\.as_str\(\)\)", task)
    sel = task[task.index("tokio::select! {"):]
    assert re.search(r"_ = settings => \"settings\"", sel)
    # the transcript takes the row's body for state rows
    js = read("qml/transcript.js")
    assert re.search(r'case "membership": case "state": case "call":\s*t = head \+ "\* " \+ body', js)


def test_only_the_apps_own_copies_are_deleted_after_an_upload():
    """send_file's thumbnail and the avatar commands' picture are deleted
    after the upload only inside the folder C++ writes them to (audit
    FFI-9); the core's name for it is the app's. Planted-bug: another
    name in consts.rs, or a remove_file back at one of the four."""
    m = re.search(r'pub\(crate\) const OUTGOING_DIR: &str = "([^"]+)";', read("core/src/consts.rs"))
    assert m and m.group(1) == key_value("kOutgoingDir")
    for f, n in (("core/src/core/timeline.rs", 1), ("core/src/core/rooms.rs", 2), ("core/src/core/account.rs", 1)):
        assert code(ROOT / f).count("checks::remove_if_made_for_sending(") == n, f
    t = code(ROOT / "core/src/core/timeline.rs")
    send = t[t.index("async fn send_file("):]
    send = send[:send.index("\n    }\n")]
    assert "remove_file(&tp)" not in send


def test_core_events_parse_outside_the_lock_and_throw_nothing():
    """Rustrx::eventCallback, C++ under Rust frames: its body inside
    CoreEvent::guarded (audit FFI-12), the parse through CoreEvent::parsed
    (a dropped event is logged, FFI-10), and both before s_lock (FFI-7).
    Planted-bug: toVariantMap under the lock again."""
    s = code(ROOT / "src/Rustrx.cpp")
    cb = s[s.index("void Rustrx::eventCallback("):]
    cb = cb[:cb.index("\n}\n")]
    assert "CoreEvent::guarded(" in cb
    assert "toVariantMap" not in cb and "fromJson" not in cb
    assert cb.index("CoreEvent::parsed(raw)") < cb.index("QMutexLocker lock(&s_lock)")


def test_names_live_in_one_place():
    """The bus name, object path and interface are written once in Keys.h
    (and in the packaging files checked above); QML asks rustrx for them.
    The core's app id and Element Call address live in consts.rs.
    Planted-bug: the bus name as a literal in Service.qml."""
    for p in QML_JS:
        text = code(p)
        for literal in (key_value("kBusName"), key_value("kObjectPath"), key_value("kInterface")):
            assert f'"{literal}"' not in text, p.name
    for p in RUST:
        if p.name == "consts.rs":
            continue
        text = code(p)
        assert "net.mowerk" not in text and "call.element.io" not in text, p.name
    assert 'APP_ID: &str = "' + key_value("kInterface") + '"' in read("core/src/consts.rs")


def protocol_fields():
    """Each command's field names, from protocol.rs's enum."""
    src = read("core/src/protocol.rs")
    body = src[src.index("pub(crate) enum Command"):]
    body = body[:body.index("\n}\n")]
    body = re.sub(r"//[^\n]*", "", body)
    out = {}
    for m in re.finditer(r"^    ([A-Z][A-Za-z]+)\s*(\{(.*?)\})?,", body, re.M | re.S):
        out[snake(m.group(1))] = re.findall(r"(?<![:\w])(\w+)\s*:(?!:)", m.group(3) or "")
    return out


def test_every_field_is_documented():
    """A command's row in PROTOCOL.md names all its fields (create_room's
    last three were missing, audit I15). Planted-bug: a new field."""
    rows = [l for l in read("docs/PROTOCOL.md").splitlines() if l.startswith("| `")]
    missing = []
    for cmd, fields in protocol_fields().items():
        row = next((r for r in rows if r.split("|")[1].find(f"`{cmd}`") >= 0), "")
        missing += [f"{cmd}.{f}" for f in fields if f"`{f}" not in row]
    assert not missing


def test_sent_fields_are_the_protocol_fields():
    """Every field the QML and the C++ send with a command is one the
    command has, and none it needs is left out. The audit I15 rename of
    recovery_recover's key to recovery_key reached the core but not the
    Encryption page, so a typed recovery key failed with 'missing field'
    (the author's find, 0.7). Planted-bug: send key again there."""
    fields = protocol_fields()
    optional = {}
    src = read("core/src/protocol.rs")
    body = src[src.index("pub(crate) enum Command"):]
    body = re.sub(r"//[^\n]*", "", body[:body.index("\n}\n")])
    for m in re.finditer(r"^    ([A-Z][A-Za-z]+)\s*\{(.*?)\},", body, re.M | re.S):
        optional[snake(m.group(1))] = set(re.findall(r"(\w+)\s*:\s*Option<", m.group(2)))
    bad = []
    for p in QML_JS + CPP:
        text = code(p)
        sends = [(m.group(1), set(re.findall(r"(\w+)\s*:", m.group(0))) - {"cmd"})
                 for m in re.finditer(r'\{[^{}]*\bcmd\s*:\s*"([a-z_]+)"[^{}]*\}', text)]
        sends += [(m.group(1), set(re.findall(r'\{\s*"(\w+)"', m.group(2))))
                  for m in re.finditer(r'\{\s*\{\s*"cmd"\s*,\s*"([a-z_]+)"\s*\}((?:\s*,\s*\{\s*"\w+"[^{}]*\})*)\s*\}', text)]
        for cmd, sent in sends:
            if cmd not in fields:
                continue
            have = set(fields[cmd])
            required = have - optional.get(cmd, set())
            bad += [f"{p.name}: {cmd}.{f} unknown" for f in sorted(sent - have)]
            # a bare { cmd: ... } gets its fields further on (UserPage's moderate)
            if sent:
                bad += [f"{p.name}: {cmd}.{f} missing" for f in sorted(required - sent)]
    assert not bad


def test_every_choice_box_takes_press_and_drag():
    """Every choice box is HoldComboBox (Silica's ComboBox with the press and
    drag selection of list item menus); the metadata level in Privacy was a
    plain ComboBox since 0.6.0 and had no drag (the author's find, 0.7).
    Planted-bug: make it a ComboBox again."""
    plain = [p.name for p in QML if p.name != "HoldComboBox.qml"
             and re.search(r"^\s*ComboBox\s*\{", code(p), re.M)]
    assert not plain


def test_pages_import_the_components_they_use():
    """A page that uses one of qml/components/ (HoldComboBox, PageButton,
    ...) imports that folder; without it the page does not load on the
    phone, and qmllint does not notice. Planted-bug: drop the components
    import from PrivacyTab.qml."""
    names = {p.stem for p in files("qml/components/*.qml")}
    missing = []
    for p in QML:
        if p.parent.name == "components":
            continue
        text = code(p)
        if re.search(r'^import\s+"(\.\./)*components"', text, re.M):
            continue
        used = sorted(n for n in names if re.search(r"(?<![\w.])" + n + r"\s*\{", text))
        if used:
            missing.append(f"{p.name}: {', '.join(used)}")
    assert not missing


def test_dconf_path_in_one_place():
    """The dconf folder is written once, in names.js; Settings and the
    debug switches (DebugValue) build their keys from it (audit I16).
    Planted-bug: a ConfigurationValue with the full key in a page."""
    hits = [p.name for p in QML_JS if p.name != "names.js" and "/apps/harbour-rustrx" in code(p)]
    assert not hits


def test_element_call_origin_agrees():
    """The core opens Element Call at ELEMENT_CALL_URL; the frame script
    talks only to ORIGIN. A self-hosted Element Call set in one place only
    would break the origin check silently (audit I16).
    Planted-bug: change the host in consts.rs alone."""
    url = re.search(r'ELEMENT_CALL_URL: &str = "(https://[^/"]+)', read("core/src/consts.rs")).group(1)
    origin = re.search(r'const ORIGIN = "([^"]+)"', read("qml/call-bridge.js")).group(1)
    assert url == origin


def test_c_header_matches_the_core():
    """src/rustrx_core.h is kept by hand: every function the core exports
    is declared there, and nothing else. Planted-bug: a #[no_mangle]
    function without its declaration."""
    exported = set(re.findall(r"#\[no_mangle\]\s*pub extern \"C\" fn (\w+)", read("core/src/lib.rs")))
    declared = set(re.findall(r"\b(rustrx_\w+)\s*\(", re.sub(r"/\*.*?\*/", "", read("src/rustrx_core.h"), flags=re.S)))
    assert exported == declared, (exported ^ declared)


def test_command_fields_say_what_they_are():
    """Protocol 2: one wire name per concept (audit I15). A command field
    named only id, url, key or root meant two things before (a room or an
    alias, an mxc or a web address, a reaction or a recovery key).
    Planted-bug: rename recovery_recover's field back to key."""
    vague = {"id", "url", "key", "root"}
    allowed = {("react", "key")}   # a reaction's key is the spec's own name
    bad = [f"{cmd}.{f}" for cmd, fields in protocol_fields().items() for f in fields
           if f in vague and (cmd, f) not in allowed]
    assert not bad


def test_notification_actions_reach_a_method():
    """A notification's button calls a D-Bus method on Rustrx by name; a
    name that is no Q_SCRIPTABLE method does nothing, silently.
    Planted-bug: rename markRoomRead in Rustrx.h."""
    scriptable = set(re.findall(r"Q_SCRIPTABLE\s+\w+\s+(\w+)\s*\(", read("src/Rustrx.h")))
    called = set(re.findall(r'\baction\(\s*[^,()]+,\s*"(\w+)"', code(ROOT / "qml/Service.qml")))
    assert called and not called - scriptable, called - scriptable


QT56_MISSING = [
    (r"\bRegularExpressionValidator\b", "RegularExpressionValidator (Qt 5.14): RegExpValidator"),
    (r"\bQt\.labs\.", "Qt.labs modules the phone may not have"),
]


@pytest.mark.parametrize("pattern,what", QT56_MISSING)
def test_qml_types_the_phone_has(pattern, what):
    """The phone's Qt is 5.6; the host's qmllint knows newer types.
    Planted-bug: a RegularExpressionValidator in a page."""
    hits = [p.name for p in QML if re.search(pattern, code(p))]
    assert not hits, what


def _qml_function(text, name):
    """The body of a QML JavaScript function, up to its closing brace at
    the function's own indent."""
    m = re.search(r"^( *)function " + name + r"\(.*?\{\n(.*?)^\1\}", text, re.S | re.M)
    assert m, name
    return m.group(2)


def test_room_reads_only_what_was_shown():
    """The room page marks read only what was on screen: the scan is gated
    (opened at the unread line, in front, the app active, the room in the
    timeline), receipts leave only through one place, and that place does
    not check the app state, so a receipt waiting as the app goes to the
    cover still goes out. Opening at the newest end before the unread line
    had come marked a room with 30 unread read.
    Planted-bugs: drop `positioned` from readingNow; send from scanRead
    before the gate; check Qt.application in sendReceipt."""
    page = read("qml/pages/RoomPage.qml")
    gate = _qml_function(page, "readingNow")
    # app.mainActive: Qt.application.active, but not while the call window
    # over the lock screen is the active one (harbour-rustrx.qml)
    for need in ("positioned", "!readHeld", "PageStatus.Active", "inTimeline", "app.mainActive"):
        assert need in gate, need
    assert "Qt.application.active" in read("qml/harbour-rustrx.qml").split("property bool mainActive:")[1].split("\n\n")[0]
    scan = _qml_function(page, "scanRead")
    assert scan.index("!readingNow()) return") < scan.index("readTo(")
    send = _qml_function(page, "sendReceipt")
    assert "Qt.application" not in send
    senders = [m.start() for m in re.finditer(r"app\.markRead\(", page)]
    allowed = [page.index(_qml_function(page, f)) for f in ("sendReceipt", "moveLine")]
    assert len(senders) == 3 and all(any(a <= s < a + 900 for a in allowed) for s in senders)



def test_room_pages_back_by_itself_only_a_few_times():
    """Older pages the room page asks for without a finger on the chat (at
    the top as a page lands, the top reached by itself) are capped and
    counted again only from a touch; the unread seek and a jump are capped
    by Tunables. Every page goes through one of those three places, so none
    can run on until the room's beginning by itself (audit C1).
    Planted-bugs: drop the autoPageMax check; reset autoPages per page
    instead of on movementStarted; a fourth paginate_back sender (the room
    search's own paging went in 0.9.4: its date run is the core's)."""
    page = read("qml/pages/RoomPage.qml")
    gate = _qml_function(page, "maybePaginate")
    idle = gate[gate.index("if (!list.moving)"):]
    for need in ("autoPages >= autoPageMax", "PageStatus.Active", "Qt.application.active", "++autoPages"):
        assert need in idle, need
    assert idle.index("autoPages >= autoPageMax") < idle.index("++autoPages") < idle.index("pageSoon.start()")
    assert re.search(r"readonly property int autoPageMax: [1-9]\b", page)
    resets = re.findall(r"^\s*(.*)autoPages = 0", page, re.M)
    assert len(resets) == 2 and any("onMovementStarted" in r for r in resets), resets
    assert "jumpPages >= Tunables.jumpMaxPages" in _qml_function(page, "tryJump")
    assert "seekPages < Tunables.readSeekPages" in _qml_function(page, "position")
    # the only senders: pageSoon (every maybePaginate), the seek, a jump
    senders = [m.start() for m in re.finditer(r'cmd: "paginate_back"', page)]
    places = [page.index("id: pageSoon"), page.index(_qml_function(page, "position")),
              page.index(_qml_function(page, "tryJump"))]
    assert len(senders) == 3 and all(any(p <= s < p + 1500 for p in places) for s in senders)
    assert "paginate_back" not in read("qml/pages/RoomSearchPage.qml")
    assert "moreLater" in page and "page.maybePaginate(true)" in page[page.index("id: moreLater"):][:200]

def _signals(header):
    """The signals a C++ class offers QML: its signals and its NOTIFYs."""
    s = read(header)
    names = set(re.findall(r"NOTIFY\s+(\w+)", s))
    for block in re.findall(r"\bsignals:(.*?)(?:\n\s*(?:public|private|protected)\b|\n};)", s, re.S):
        names |= set(re.findall(r"void\s+(\w+)\s*\(", block))
    return names


def test_connections_handle_signals_of_their_target():
    """A Connections block handles only signals of its target: rustrx, the
    call engine (rustrx.voip, also as VoipPage's page.call), the models
    (rustrx.rooms and the like) and Qt.application. One-line blocks count
    too. Planted-bug: a block inserted in the middle of another one
    (Service.qml 2026-11-19: the call's Connections took over
    onPushNotification, onCallAnswered and five more, and the service
    silently stopped notifying)."""
    model = {"dataChanged", "rowsInserted", "rowsRemoved", "rowsMoved", "modelReset", "layoutChanged",
             "modelAboutToBeReset", "rowsAboutToBeRemoved", "rowsAboutToBeInserted"}
    rooms = _signals("src/RoomModel.h") | model
    timeline = _signals("src/TimelineModel.h") | model
    voip = _signals("src/Voip.h")
    known = {"rustrx": _signals("src/Rustrx.h"), "rustrx.voip": voip, "page.call": voip,
             "rustrx.rooms": rooms, "rustrx.people": rooms, "rustrx.spaces": rooms, "rustrx.all": rooms,
             "rustrx.timeline": timeline, "rustrx.thread": timeline,
             "voice": _signals("src/VoiceRecorder.h"),
             "Qt.application": {"activeChanged", "stateChanged", "aboutToQuit"}}
    bad = []
    seen = set()
    for p in QML:
        lines = p.read_text(encoding="utf-8").split("\n")
        i = 0
        while i < len(lines):
            line = lines[i]
            if re.match(r"\s*Connections\s*\{", line):
                # one line: Connections { target: x; onY: ... }
                if line.count("{") == line.count("}"):
                    m = re.search(r"target:\s*([\w.]+)", line)
                    target = m.group(1) if m else None
                    handlers = [(i + 1, h[0].lower() + h[1:]) for h in re.findall(r"\bon([A-Z]\w*)\s*:", line)]
                    j = i
                else:
                    depth, j, target, handlers = 0, i, None, []
                    while j < len(lines):
                        depth += lines[j].count("{") - lines[j].count("}")
                        if j > i and depth == 1:
                            m = re.match(r"\s*target:\s*([\w.]+)\s*$", lines[j])
                            if m:
                                target = m.group(1)
                            m = re.match(r"\s*on([A-Z]\w*)\s*:", lines[j])
                            if m:
                                handlers.append((j + 1, m.group(1)[0].lower() + m.group(1)[1:]))
                        if depth == 0 and j > i:
                            break
                        j += 1
                if target in known:
                    seen.add(target)
                    for line_no, sig in handlers:
                        if sig not in known[target]:
                            bad.append(f"{p.name}:{line_no} on{sig[0].upper()}{sig[1:]} for {target}")
                i = j
            i += 1
    assert not bad, bad
    # the parser reaches every kind it knows (a parser that finds nothing passes too)
    assert {"rustrx", "rustrx.voip", "page.call", "rustrx.rooms", "voice", "Qt.application"} <= seen, seen

def test_every_translation_has_its_source_text():
    """Each message in the .ts carries the English text (the //% line);
    without it the id itself shows on screen. Planted-bug: the //% above
    an element instead of its text: binding (LoginPage's "Other ways to
    log in" showed "rustrx-se-other-ways" since 0.4.7)."""
    ts = read("translations/harbour-rustrx.ts")
    empty = re.findall(r'<message id="([^"]+)"[^>]*>\s*<source>\s*</source>', ts)
    assert not empty, empty[:20]


def test_notification_buttons_fit_one_row_in_every_shipped_language():
    """lipstick puts a notification's buttons in one row only while all of
    them fit, and stacks every one of them otherwise. The English Reply and
    Mark as read (and three emoji) take 871 of the Jolla Phone 2026's 972
    px, so a shipped translation's two labels may be no longer than the
    English ones. Planted-bug: German "Als gelesen markieren", which
    stacked the buttons on the jp26 (the author, 12-15)."""
    ids = ["rustrx-me-notification-reply", "rustrx-me-notification-read"]
    english = sum(len(re.search(rf'<message id="{i}">\s*<source>([^<]*)</source>', read("translations/harbour-rustrx.ts")).group(1)) for i in ids)
    pro = read("harbour-rustrx.pro")
    shipped = re.findall(r"translations/(harbour-rustrx-[\w-]+\.ts)", pro)
    assert shipped
    long = {}
    for ts in shipped:
        text = read(f"translations/{ts}")
        labels = [re.search(rf'<message id="{i}">.*?<translation[^>]*>([^<]*)</translation>', text, re.S).group(1) for i in ids]
        if sum(len(t) for t in labels) > english:
            long[ts] = labels
    assert not long, long


def test_qml_that_uses_tunables_imports_them():
    """Tunables is a singleton of the Rustrx module: a file that uses it
    imports Rustrx 1.0, or every binding to it fails at run time.
    Planted-bug: VoipPage without the import (its closing moment was a
    ReferenceError on the phone, qmllint does not see it)."""
    missing = [p.name for p in QML if "Tunables." in code(p) and not re.search(r"^import Rustrx 1\.0", read(p.relative_to(ROOT).as_posix()), re.M)]
    assert not missing, missing


def test_pulse_restarts_when_the_call_rule_changes(tmp_path):
    """The spec's %pre and %post, run with sh against a stand-in /etc and
    /run: PulseAudio (which reads the policy rules at start) is restarted
    when the call rule first arrives or its content changed, and never on
    an update that leaves it as it was, nor where the owner kept an edited
    one (rpm writes .rpmnew then). Audit P-RPM. Planted-bug: the old
    scripts (a restart only on the first install)."""
    import subprocess
    spec = read("rpm/harbour-rustrx.spec")
    pre = re.search(r"^%pre\n(.*?)\n\n", spec, re.S | re.M).group(1)
    post = re.search(r"^%post\n(.*?)\n\n", spec, re.S | re.M).group(1)
    (tmp_path / "etc/pulse/xpolicy.conf.d").mkdir(parents=True)
    (tmp_path / "run").mkdir()
    rule = tmp_path / "etc/pulse/xpolicy.conf.d/harbour-rustrx-xpolicy.conf"
    assert "systemctl-user try-restart pulseaudio.service >/dev/null 2>&1" in post

    def script(s):
        s = s.replace("/etc/pulse", f"{tmp_path}/etc/pulse").replace("/run/", f"{tmp_path}/run/")
        return s.replace("systemctl-user try-restart pulseaudio.service >/dev/null 2>&1",
                         "echo try-restart pulseaudio.service")

    def install(content):
        out = subprocess.run(["sh", "-c", script(pre)], capture_output=True, text=True).stdout
        if content is not None:
            rule.write_text(content)
        out += subprocess.run(["sh", "-c", script(post)], capture_output=True, text=True).stdout
        assert not list((tmp_path / "run").iterdir())   # the markers go
        return "try-restart pulseaudio.service" in out

    assert install("rule 1")
    assert not install("rule 1")
    assert install("rule 2")
    assert not install("rule 2")
    assert not install(None)


def test_private_settings_out_of_dconf():
    """The settings other apps must not reach (audit SEC1) are aliases of
    PrivateSettings in Settings.qml, each one a key of PrivateSettings.cpp,
    and none of them is a key in the dconf group any more; DconfOld reads
    the folder names.js names.
    Planted-bug: sendReceipts declared in the ConfigurationGroup again."""
    settings = code(ROOT / "qml/components/Settings.qml")
    own = set(re.findall(r"property alias (\w+): own\.\1\b", settings))
    stored = set(re.findall(r'\{ "(\w+)", ', read("src/PrivateSettings.cpp")))
    # kept by their own pages (search) or by C++ (callMics, Rustrx.cpp for
    # CallRoute), never shown as settings
    assert own == stored - {"searchHistory", "directoryServers", "callMics"}, own ^ stored
    group = settings[settings.index("ConfigurationGroup {"):]
    in_dconf = set(re.findall(r"property \w+ (\w+):", group))
    assert not in_dconf & stored
    path = re.search(r'dconfPath = "([^"]+)"', read("qml/names.js")).group(1)
    assert f'"{path}/"' in read("src/DconfOld.h")
    assert "searchHistory" in code(ROOT / "qml/pages/SearchPage.qml")
    assert "directoryServers" in code(ROOT / "qml/pages/JoinPage.qml")


def test_every_ring_end_says_whether_it_was_answered():
    """A ring that stops says how (Service.stopRinging's second argument):
    unanswered posts the room line held while it rang, answered or
    declined here drops it. Only ringCall, a new ring for the room, leaves
    it out (the held line stays held). Planted-bug: the expiry's
    stopRinging without it (the messages that came while it rang never
    show)."""
    calls = re.findall(r"\bstopRinging\(([^()]*(?:\([^()]*\)[^()]*)*)\)", code(ROOT / "qml/Service.qml"))
    one = [c for c in calls if "," not in c]
    # the definition and ringCall's replacement
    assert one == ["roomId"], one
    assert any(c.endswith(", true") for c in calls) and any(c.endswith(", false") for c in calls)


def test_missed_calls_are_quiet_and_never_a_room_line():
    """A missed call is the phone app's own notification
    (x-nemo.call.missed.conf): its category's values, installed like the
    other two; an earlier process's missed call is taken over as one,
    before its tap (openAccountRoom, as a room line's) makes it a room
    line. Planted-bug: the takeover's category check after the room
    lines' (a missed call turned into the room's message line)."""
    conf = read("notificationcategories/x-harbour-rustrx.missed.conf").split()
    assert conf == ["app_icon=icon-lock-missed-call", "x-nemo-display-on=true", "x-nemo-priority=120",
                    "x-nemo-feedback=call_exists"], conf
    assert "notificationcategories/x-harbour-rustrx.missed.conf" in read("harbour-rustrx.pro")
    assert "notificationcategories/x-harbour-rustrx.*.conf" in read("rpm/harbour-rustrx.spec")
    s = code(ROOT / "qml/Service.qml")
    take = s[s.index("function takeOverOld()"):]
    take = take[:take.index("\n    }\n")]
    assert '"x-harbour-rustrx.missed"' in take
    assert take.index('"x-harbour-rustrx.missed"') < take.index("ringOf(") < take.index("roomNotifications[k] =")
    assert 'category: "x-harbour-rustrx.missed"' in s


def test_calls_go_through_the_relay_by_default():
    """Relay-only calls are on by default (the author, audit 0.8.4 NET-8),
    and only a switch the user flipped is stored, so everyone who never
    touched it gets the new default. Planted-bug: the default left false,
    or the setting written at start."""
    keys = read("src/Keys.h")
    assert re.search(r"kVoipRelayOnlyDefault\s*=\s*true;", keys)
    rx = read("src/Rustrx.cpp")
    assert "m_settings.value(QLatin1String(Keys::kVoipRelayOnly), Keys::kVoipRelayOnlyDefault)" in rx
    # written in its setter alone
    assert rx.count("setValue(QLatin1String(Keys::kVoipRelayOnly)") == 1
    setter = rx[rx.index("void Rustrx::setCallsRelayOnly"):]
    assert "setValue(QLatin1String(Keys::kVoipRelayOnly)" in setter[:setter.index("\n}\n")]


def test_a_notification_reply_goes_to_the_app():
    """The text typed into a notification's Reply goes to the app's own bus
    name, never the push connector's, which another app may hold (audit
    0.8.4 IPC2); Mark as read and the emoji not while it does.
    Planted-bug: viaPush back on the reply action."""
    s = code(ROOT / "qml/Service.qml")
    reply = re.findall(r'action\("reply",[^\n]*', s)
    assert reply and all("viaPush" not in r for r in reply), reply
    via = re.search(r"var viaPush = ([^\n]*)", s).group(1)
    assert "!rustrx.push.blocked" in via, via


def test_rings_only_where_the_room_rings():
    """A call rings only where the room's "Ring me in this room" is on
    (0.8.5; before it rooms of two, audit 0.8.4 NET-4): the Element Call
    handler, the sync's classic invites and the push-woken process's all
    ask room_rings, Voip rings by the "voip" event's ring, the room list
    seeds the switches, and the room's page shows and sets it.
    Planted-bug: `let ring = asked_ring;` in the handler.
    Planted-bug: the push path back on `item.joined_members_count` alone."""
    call = read("core/src/core/call.rs")
    assert "let ring = asked_ring && self.room_rings(&room.client(), room.room_id().as_str(), room.joined_members_count()).await\n" in call
    assert "let ring = ev.is_invite() && self.room_rings(&room.client()" in call
    # and not while the account's Calls switch (.m.rule.call) is off
    assert call.count("&& calls_ring(&room.client()).await;") == 2
    assert '"ring": ring,' in call and '"joined_members"' not in call
    assert ("let ring = ev.is_invite() && self.room_rings(&client, room_id.as_str(), item.joined_members_count).await\n"
            "                                    && super::call::calls_ring(&client).await;") in read("core/src/core/push.rs")
    assert 'const bool quiet = !ev.value("ring").toBool();' in read("src/Voip.cpp")
    assert "kRingMaxMembers" not in read("src/Keys.h")
    assert re.search(r"RING_MAX_MEMBERS: u64 = 2;", call)
    sync = read("core/src/core/sync.rs")
    assert sync.count("self.ring_seed(&client, ") == 3
    page = code(ROOT / "qml/pages/RoomInfoPage.qml")
    assert 'cmd: "get_room_ring"' in page and 'cmd: "set_room_ring"' in page
    assert 'qsTrId("rustrx-sw-ring-room")' in page


def test_too_long_mark_agrees():
    """The html role's mark for a message too long to draw (audit UC1) is
    the same string in TimelineModel.h and both places of the delegate
    that show the text in its place. Planted-bug: a typo in one of them
    (the bare mark is drawn as nothing: an empty bubble)."""
    mark = re.search(r'kTooLong = "([^"]+)"', read("src/TimelineModel.h")).group(1)
    s = code(ROOT / "qml/components/MessageDelegate.qml")
    assert s.count('"' + mark + '"') == 2, mark
    assert 'qsTrId("rustrx-la-too-long")' in s


def test_links_from_other_apps_look_up_only_at_the_button():
    """A matrix: or matrix.to link from another app (the pending link at
    start, a link over D-Bus) opens the join page without a lookup until
    Look up (audit IPC7); links tapped in the app look up at once.
    Planted-bug: one of the two entries without `true`, or the join page
    looking up in Component.onCompleted whatever lookFirst says."""
    s = code(ROOT / "qml/harbour-rustrx.qml")
    calls = re.findall(r"openMatrixUri\(([^()]*)\)", s)
    assert calls.count("uri, true") == 2, calls
    assert "lookFirst: outside === true" in s
    j = code(ROOT / "qml/pages/JoinPage.qml")
    # its first lines: the address case comes first (0.9 added a search)
    done = "\n".join(j[j.index("Component.onCompleted:"):].split("\n")[:2])
    assert "if (!lookFirst) look()" in done, done
    assert 'qsTrId("rustrx-bt-look-up")' in j and "onClicked: page.look()" in j


def test_a_room_opened_by_another_apps_link_reads_only_after_a_touch():
    """A joined room opened by a link from another app sends no read
    receipt before the first press or flick on its chat (audit IPC7): the
    flag goes from openMatrixUri through showRoom (its retry too, and a
    room already open) to the page, both receipt paths wait for it, and
    the touch lets reading start at once. Planted-bug: readOnArrival or
    scanRead without the gate, the retry dropping the flag, or touched()
    not reading what is shown."""
    s = code(ROOT / "qml/harbour-rustrx.qml")
    assert "showRoom(id, outside === true)" in s
    assert "app.showRoom(app.pendingRoom, app.pendingRoomHeld)" in s
    show = s[s.index("function showRoom(roomId, held)"):]
    show = show[:show.index("\n    }\n")]
    assert show.count("pendingRoomHeld = held") == 2, show
    assert "pendingRoomHeld = false" in show and "receiptHeld: held" in show
    assert "open.holdUntilTouch()" in show
    r = code(ROOT / "qml/pages/RoomPage.qml")
    arrival = r[r.index("function readOnArrival()"):]
    arrival = arrival[:arrival.index("\n    }\n")]
    assert "!receiptHeld" in arrival.split("queueReceipt")[0], arrival
    scan = r[r.index("function scanRead()"):]
    assert "if (receiptHeld || !readingNow()) return" in scan[:scan.index("\n    }\n")]
    touched = r[r.index("function touched()"):]
    touched = touched[:touched.index("\n    }\n")]
    assert "receiptHeld = false" in touched and "readOnArrival()" in touched, touched
    assert "page.touched()" in r[r.index("onMovementStarted:"):].split("\n")[0]
    area = r[r.index("enabled: page.receiptHeld"):]
    assert "onPressed: { mouse.accepted = false; page.touched() }" in area.split("\n    }")[0]


def test_every_refusal_of_the_core_is_worded_by_the_login_page():
    """Each `reason` checks.rs sets has its own text in loginErrorText, so
    no refusal falls back to the core's message (for login_interrupted,
    NET-10, that would be text another app chose; the core sends a fixed
    one, but the page must not rely on it). Planted-bug: the
    login_interrupted line gone, or its text missing from the .ts."""
    reasons = re.findall(r'reason: "([a-z_]+)"', read("core/src/core/checks.rs"))
    assert "login_interrupted" in reasons, reasons
    s = code(ROOT / "qml/harbour-rustrx.qml")
    words = s[s.index("function loginErrorText("):]
    words = words[:words.index("\n    }\n")]
    for r in reasons:
        # the user's own Cancel in the browser is worded as nothing (0.9.4 C3)
        shown = 'return ""' if r == "browser_cancelled" else "return qsTrId("
        assert 'd.reason === "%s") %s' % (r, shown) in words, r
    ts = read("translations/harbour-rustrx.ts")
    assert '<message id="rustrx-la-login-interrupted">' in ts


def test_large_files_load_only_at_a_tap():
    """A picture, sticker or GIF above Tunables.mediaAutoLoadMaxBytes by
    its event is not fetched whole by itself (audit FFI-3): each of the
    three automatic full fetches waits for the tap. Planted-bug: one of
    requestPicture, the failed thumbnail's fallback or fetchGif without
    the largeWaits guard."""
    s = code(ROOT / "qml/components/MessageDelegate.qml")
    request = s[s.index("function requestPicture()"):]
    request = request[:request.index("\n    }\n")]
    assert 'else if (msgType !== "video" && !largeWaits) rustrx.getMedia(roomId, eventId, false)' in request
    gif = s[s.index("function fetchGif()"):]
    gif = gif[:gif.index("\n    }\n")]
    assert "|| largeWaits) return" in gif
    fallback = s[s.index("thumbFailed = true"):]
    assert fallback.split("\n")[1].strip().startswith("if (!(model.media_path && model.media_path.length) && !msg.largeWaits)")
    full = re.findall(r"getMedia\(roomId, eventId, false\)", s)
    # the three guarded ones, the tap's loadLarge, audio's tap
    assert len(full) == 5, full
    assert "mediaAutoLoadMaxBytes: 20 * 1024 * 1024" in read("qml/singletons/Tunables.qml")
    ts = read("translations/harbour-rustrx.ts")
    assert '<message id="rustrx-la-large-file">\n        <source>Large file, tap to load</source>' in ts


def test_the_stand_in_never_pushes_the_app_out():
    """A stand-in that finds Rustrx's bus name held (the app runs: the unit
    restarted, the session's start) leaves at once with exit 0, before any
    wait for the name or any call to its holder; the unit restarts on
    failure only, so this never loops (C2, 0.8.4-14: it waited 10 s, then
    "did not make way"). Planted-bug: the stand-in waits for the name."""
    s = code(ROOT / "src/main.cpp")
    held = s[s.index("if (!bus.registerService(kService)) {"):]
    stand = held.index("if (standIn) {")
    assert stand < held.index("waitForNameToGo(bus)") and stand < held.index('"activateWith"')
    branch = held[stand:held.index("}", stand)]
    assert "return 0;" in branch, branch
    unit = read("systemd/harbour-rustrx.service")
    assert re.search(r"^Restart=on-failure$", unit, re.M), unit


def test_notification_rules_and_hidden_changes_are_wired():
    """Settings > App > Notifications and "Hide joins, leaves and changes"
    (0.8.6): the room page opens with the setting, the default is set for
    encrypted and unencrypted rooms (the SDK keeps a rule for each), and
    the Invitations switch keeps Rustrx's own invitation notification away.
    Every open of the room's timeline takes it: the first, the reopen
    after a room above, a left room's history, back from a date, and the
    open at a date (openRoomAt).
    Every open of the room's timeline takes its hidden kinds (0.9.2:
    app.hiddenKinds, the setting's kinds or the room's own choice).
    Planted-bug: a bare rustrx.openRoom(roomId) in RoomPage; openRoomAt
    without the setting; only IsEncrypted::Yes set; the invited signal
    emitted without the gate."""
    page = code(ROOT / "qml/pages/RoomPage.qml")
    opens = re.findall(r"rustrx\.openRoom(At)?\(([^)]*)\)", page)
    assert len(opens) >= 5 and any(at for at, _ in opens), opens
    # the regex stops at the first ")": the call's own
    assert all(args.endswith("app.hiddenKinds(roomId") for _, args in opens), opens
    assert "rustrx.openRoom(roomId)" not in page
    assert '{"hide", hide}' in read("src/Rustrx.cpp")
    rooms = read("core/src/core/rooms.rs")
    assert "for encrypted in [IsEncrypted::Yes, IsEncrypted::No]" in rooms
    cpp = read("src/Rustrx.cpp")
    gate = cpp.index('notificationRules.value(QStringLiteral("invites"))')
    assert cpp.index("emit invited(roomId, roomName, inviter, direct, known, a->key);") > gate
    assert "if (!rule.isValid() || rule.isNull() || rule.toBool())" in cpp


def _blocks(text, opener):
    """The text of each `opener {` ... `}` block, matched by braces."""
    out = []
    for m in re.finditer(r"\b" + re.escape(opener) + r"\s*\{", text):
        depth, i = 0, m.end() - 1
        while i < len(text):
            depth += {"{": 1, "}": -1}.get(text[i], 0)
            if depth == 0:
                break
            i += 1
        out.append(text[m.start():i + 1])
    return out


def test_no_dialog_handler_is_made_in_a_context_menu():
    """A list item's context menu made from a Component is destroyed once
    it closes (Silica's ViewItem), so a handler connected in one of its
    entries died with it: Rename device never sent rename_device (0.8.6,
    the author's find on the jp26). The dialog sends its command itself.
    Planted-bug: connect dialog.accepted in DeviceList's Rename entry again."""
    bad = []
    for p in QML:
        for block in _blocks(code(p), "ContextMenu"):
            if re.search(r"\.(accepted|rejected|done)\.connect\(", block):
                bad.append(p.name)
    assert not bad
    devices = code(ROOT / "qml/components/DeviceList.qml")
    assert 'onAccepted: rustrx.command({ cmd: "rename_device", device_id: deviceId' in devices
    # the dialogs send it themselves, for one device or (0.9.1) every other
    assert len(re.findall(r'onAccepted: rustrx\.command\(others \? \{ cmd: "delete_other_devices"[^\n]*\n'
                          r'\s*: \{ cmd: "delete_device", device_id: deviceId', devices)) == 2


def test_no_search_field_in_a_list_header():
    """A list is a focus scope: a SearchField in its header lost the focus
    when the results came (the room search took one letter only, 0.8.6;
    Members before it), unless the list has no current item. Planted-bug:
    RoomSearchPage's field back in the list's header without the guard."""
    bad = []
    for p in QML:
        text = code(p)
        for view in _blocks(text, "SilicaListView") + _blocks(text, "ListView"):
            headers = _blocks(view, "header:")
            if any("SearchField" in h for h in headers) and not re.search(
                    r"onCurrentIndexChanged:\s*if \(currentIndex !== -1\) currentIndex = -1", view):
                bad.append(p.name)
    assert not bad
    room = code(ROOT / "qml/pages/RoomSearchPage.qml")
    # since 0.9.4 the list's header holds the busy status of a search back
    # to a date, never the field
    assert not any("SearchField" in h for h in _blocks(room, "header:"))
    assert room.index("SearchField {") < room.index("SilicaListView {")


def test_undisclosed_poll_hides_its_counts_until_it_ends():
    """The author's wish (0.8.6): an undisclosed poll shows no counts and
    no bars while it is open, one's own mark still; the core sends the
    kind as `disclosed`, a timeline role. Planted-bug: the count label
    without the gate."""
    md = code(ROOT / "qml/components/MessageDelegate.qml")
    assert "readonly property bool pollCountsShown: model.disclosed !== false || pollEnded" in md
    assert "text: msg.pollCountsShown ? modelData.count : \"\"" in md
    poll = md[md.index("model: msgType === \"poll\""):md.index("rustrx-la-poll-ended")]
    assert poll.count("msg.pollCountsShown") == 2, poll
    assert re.search(r"visible: msg\.pollCountsShown\s*\n\s*width: parent\.width \* \(msg\.pollTotal", poll)
    # the own mark stays whatever the kind
    assert '(modelData.mine ? "✓ " : "") + modelData.text' in poll
    assert '"disclosed"' in read("src/TimelineModel.cpp")
    assert 'put(o, "disclosed", poll_disclosed(&r.kind));' in read("core/src/serialize.rs")


def test_voice_messages_get_their_speed_toggle():
    """The speed toggle shows on a voice message only: the core marks it
    (`voice`), the model has the role, the delegate reads it and binds the
    player's rate. Planted-bug: leave "voice" out of TimelineModel's role
    names (the toggle never shows, nothing fails)."""
    assert re.search(r'put\(o, "voice", true\)', read("core/src/serialize.rs"))
    roles = read("src/TimelineModel.cpp")
    names = roles[roles.index("const char *names[]"):]
    assert '"voice"' in names[:names.index("};")]
    deleg = read("qml/components/MessageDelegate.qml")
    assert "model.voice === true" in deleg
    assert re.search(r"playbackRate:\s*msg\.voice \? app\.voiceRate : 1", deleg)
    # kept in dconf, read back as the nearest step (voice.js, tests/test_voice.py)
    assert re.search(r"property real voiceRate: 1", read("qml/components/Settings.qml"))
    assert "readonly property real voiceRate: Voice.nearestRate(cfg.voiceRate)" in read("qml/harbour-rustrx.qml")


def test_held_media_load_only_at_a_tap():
    """"Load pictures and videos automatically" set to Never or private rooms
    only holds a picture or video, its thumbnail too, until a tap: every
    automatic fetch checks `held`, and the tap loads before it opens a page
    (0.8.7). Planted-bug: requestPicture or fetchGif without the held guard,
    or the held branch after the video one (a tap opened the video page)."""
    s = code(ROOT / "qml/components/MessageDelegate.qml")
    request = s[s.index("function requestPicture()"):]
    request = request[:request.index("\n    }\n")]
    assert "if (held) return" in request
    gif = s[s.index("function fetchGif()"):]
    gif = gif[:gif.index("\n    }\n")]
    assert "|| held ||" in gif
    tap = s[s.index("function tapped()"):]
    assert tap.index("} else if (held) {") < tap.index('} else if (msgType === "video") {')
    assert "onHeldChanged: if (!held) requestPicture()" in s
    # each page hands the setting to its rows
    for page in ("RoomPage.qml", "ThreadPage.qml"):
        assert "mediaAutoload: page.mediaLoads" in code(ROOT / "qml/pages" / page), page


def test_emoji_crop_square_goes_after_its_dialog():
    """The crop dialog's ImageMetadata watches the square it wrote and reads
    it again when the file goes while the dialog lives ("Failed to read
    image data", 0.8.7 C2). So addEmojiFrom keeps the file, and the flow
    drops it only after crop.destroy(). Planted-bug: remove it in
    addEmojiFrom again, or call dropEmojiCrop before the destroy."""
    media = code(ROOT / "src/Media.cpp")
    add = media[media.index("void Media::addEmojiFrom("):]
    add = add[:add.index("\n}\n")]
    assert "QFile::remove" not in add
    drop = media[media.index("void Media::dropEmojiCrop("):]
    drop = drop[:drop.index("\n}\n")]
    assert "EmojiPicture::isCropFile" in drop and "Qt::QueuedConnection" in drop
    app = code(ROOT / "qml/harbour-rustrx.qml")
    clean = app[app.index("var cleanUp = function"):]
    clean = clean[:clean.index("\n        }\n")]
    assert clean.index("crop.destroy()") < clean.index("rustrx.dropEmojiCrop(props.path)")


def test_location_row_shows_the_place_not_the_body():
    """A place's row shows the coordinates from its geo: URI, not the event's
    text (clients put the raw URI or their own words there; 0.8.7 C2 showed
    "geo:...;u=25000"); a live location, without a URI, keeps its text.
    Planted-bug: model.body first again."""
    s = code(ROOT / "qml/components/MessageDelegate.qml")
    assert re.search(r'if \(msgType === "location"\) return \(Markup\.placeText\(model\.geo_uri\) \|\| model\.body \|\| ""\)', s)


def test_room_pulley_has_three_entries_and_files_in_the_picker():
    """The author's 0.8.7 spec: three push-up entries (media or file,
    photo or video, voice; four is already a long thumb's way), the file
    picker a row on the media page, and the camera's video mode only for
    a room, its recording sent as the photo is. Planted-bug: put "Send a
    file" back in the pulley, drop the Files row, or offer the video mode
    when taking a profile picture."""
    s = code(ROOT / "qml/pages/RoomPage.qml")
    menu = s[s.index("PushUpMenu {"):s.index("footer: Item {")]
    assert menu.count("MenuItem {") == 3
    ids = re.findall(r'qsTrId\("([^"]+)"\)', menu)
    assert ids == ["rustrx-me-attach-media-or-file", "rustrx-me-send-media-or-file",
                   "rustrx-me-attach-photo-or-video", "rustrx-me-take-photo-or-video",
                   "rustrx-me-attach-voice", "rustrx-me-record-voice"], ids
    choice = s[s.index("id: mediaChoice"):s.index("id: filePicker")]
    assert 'qsTrId("rustrx-la-media-files")' in choice and "page.pickFile()" in choice
    pick = s[s.index("function pickFile()"):]
    pick = pick[:pick.index("\n    }\n")]
    assert "pageStack.replace(filePicker," in pick and "rustrx.sendFile(" in pick
    # several files at once (0.9.1): one Accept goes back to the chat and
    # sends once (the picker's default went up a folder and sent again)
    assert "MultiFilePickerDialog { }" in s
    assert "_maskedAcceptDestination: page" in pick and "if (sent) return" in pick
    cam = code(ROOT / "qml/pages/CameraPage.qml")
    assert 'page.mode === "send"' in cam
    assert "page.shotIsVideo = true" in cam and "page.shotPath = path" in cam
    assert "page.captured(shotPath)" in cam


def test_several_accounts_act_and_show_as_their_own():
    """With several accounts, the pages that start a chat, a room or a
    join say which account acts, and the merged view's requests to join
    are answered and marked seen by the account each belongs to.
    Planted-bug: KnockPage answering with rustrx.command again (the shown
    account), or one of the three pages without app.actingAs()."""
    for page in ("StartChatDialog", "CreateRoomPage", "SearchPage"):
        assert "app.actingAs()" in code(ROOT / f"qml/pages/{page}.qml"), page
    assert 'serviceBridge.call("loggedInLabel", [rustrx.accountKey])' in code(ROOT / "qml/harbour-rustrx.qml")
    knocks = code(ROOT / "qml/pages/KnockPage.qml")
    assert "rustrx.mergedView ? rustrx.allKnockRequests : rustrx.knockRequests" in knocks
    assert "rustrx.commandTo(request.account, c)" in knocks
    # every command of the page goes through send(), which picks the account
    assert re.findall(r"rustrx\.command\(", knocks) == ["rustrx.command("]
    # declining, after the reason dialog: its own account too
    assert "if (account !== undefined) core.commandTo(account, c)" in knocks


def test_a_device_removal_finishes_after_the_sign_in_page():
    """A single sign-on server without an account service confirms a
    removal on its own page: the list opens it, and back in the app sends
    the removal again with the page's session, once.
    Planted-bug: drop the session from the retry, or keep `confirming`
    set (the removal sent again on every return)."""
    devices = code(ROOT / "qml/components/DeviceList.qml")
    assert "onDeviceConfirmPage: if (app.openExternal(url)) devicesColumn.confirming =" in devices
    retry = devices[devices.index("var c = devicesColumn.confirming"):]
    retry = retry[:retry.index("}")]
    assert "devicesColumn.confirming = null" in retry
    assert 'cmd: "delete_device", device_id: c.deviceId, password: "", session: c.session' in retry


def test_room_and_member_rows_use_rowtexts():
    """A5: the room list's row and the member list's row carry their two
    lines through RowTexts (styled names with emoji, the room list's
    sizes, its preview led by the state icons), as the other lists do;
    the second line's elide stays off lineCount (the _elideText binding
    loop at start) and a plain title stays plain text. The member list
    names roles as the permissions page does, capitalised.
    Planted-bug: put the Column with nameLabel back in RoomDelegate.qml,
    decide elide from lineCount in RowTexts, show the lowercase
    rustrx-la-power-admin tag again in MembersPage.qml."""
    rows = code(ROOT / "qml/components/RowTexts.qml")
    assert "lineCount" not in rows.replace("maximumLineCount", "")
    assert "elide: texts.descriptionLines > 1 ? Text.ElideRight : Text.ElideNone" in rows
    assert "texts.richText ? Text.StyledText : Text.PlainText" in rows
    room = code(ROOT / "qml/components/RoomDelegate.qml")
    assert "RowTexts {" in room and "id: nameLabel" not in room and "id: preview" not in room
    for key in ("richText: true", "titleSize: nameSize", "titleBold: hasUnread", "richDescription: true",
                "descriptionIndent:", "keepSecondLine: true", "lead: Row {"):
        assert key in room, key
    members = code(ROOT / "qml/pages/MembersPage.qml")
    assert "RowTexts {" in members and "richText: true" in members
    assert "rustrx-la-power-" not in members
    for role in ("rustrx-la-role-creator", "rustrx-la-role-admin", "rustrx-la-role-moderator"):
        assert role in members, role
    assert "rustrx-la-power-" not in read("translations/harbour-rustrx.ts")


def test_verification_page_ends_on_a_message():
    """Every way a verification ends leaves a message, not a spinner: a
    self-verification whose request never went out says why in place;
    a cancel (either side, the 10-minute timeout) and done get the Done
    button; the camera goes back to the page when the flow ends and says
    so when a code is not this verification's.
    Planted-bug: drop the verification_request_self branch of
    VerificationPage's onErrorOccurred (the page waited for good), or the
    "cancelled" check in QrScanPage's onVerification (the camera stayed
    open over a cancelled verification)."""
    page = code(ROOT / "qml/pages/VerificationPage.qml")
    assert 'cmd === "verification_request_self" && page.waiting' in page
    assert "error: page.failure" in page
    assert 'property bool finished: phase === "done" || phase === "cancelled"' in page
    done = page[page.index('text: qsTrId("rustrx-bt-done")') - 200:page.index('text: qsTrId("rustrx-bt-done")')]
    assert "visible: page.finished" in done
    scan = code(ROOT / "qml/pages/QrScanPage.qml")
    assert '(data.state === "cancelled" || data.state === "done")' in scan
    assert 'cmd === "verification_scan_qr"' in scan and "rustrx-la-qr-scan-not-verification" in scan


def test_verification_waits_say_what_to_do():
    """Each waiting step of a verification shows the spinner, and after a
    while a hint under it; the time starts again with each step, and the
    emoji steps (which the SDK cancels after a minute without the other
    side) get the shorter one (0.8.8, item 24).
    Planted-bug: drop the restart in onPhaseChanged (a step after a slow
    one showed the hint at once), or give "confirmed" verifyHintMs (the
    hint came after the SDK had cancelled)."""
    page = code(ROOT / "qml/pages/VerificationPage.qml")
    assert "busy: page.waitingOnOther" in page and "hint: page.hintText()" in page
    changed = page[page.index("onPhaseChanged:"):page.index("Timer {", page.index("onPhaseChanged:"))]
    assert "slow = false" in changed and "slowTimer.restart()" in changed
    assert re.search(r'interval: page\.phase === "sas" \|\| page\.phase === "confirmed" \? Tunables\.verifySasHintMs : Tunables\.verifyHintMs', page)
    assert "running: page.waitingOnOther && !page.slow" in page
    flow = code(ROOT / "qml/components/FlowStatus.qml")
    assert "text: status.busy && !status.error.length ? status.hint : \"\"" in flow


def test_more_page_shows_the_message_without_taps():
    """The More… page shows the message as a MessageDelegate over the
    chat's model, under a MouseArea that takes every tap (a tap on a
    reaction there would send one), and it gets the model and the row's
    settings from the row's menu; taller than the page it opens at its end.
    Planted-bug: drop the MouseArea after the ListView (the bubble's
    reactions, links and the menu answered taps), or the timeline the
    menu passes (the page showed no message)."""
    page = code(ROOT / "qml/pages/MessageActionsPage.qml")
    view = page[page.index("id: shown"):]
    assert "delegate: MessageDelegate" in view
    assert re.search(r"\n\s*MouseArea \{ anchors\.fill: parent \}", view[view.index("delegate: MessageDelegate"):])
    assert "timeline.rowOfEvent(page.info.eventId)" in page
    assert "contentY = Math.max(0, contentHeight - height)" in page
    assert "onMovementStarted: moved = true" in page
    menu = code(ROOT / "qml/components/MessageDelegate.qml")
    assert "timeline: msg.ListView.view ? msg.ListView.view.model : null" in menu


def test_a_tap_shows_details_last_and_the_thread_wins():
    """A single tap (after the double-tap wait) shows the details only for
    a row with no tap of its own: a failed message is sent again, a thread
    reply in the room opens its thread, media open. Planted-bug: put the
    details branch before the thread or failed branch, or drop the
    !plainLine guard."""
    s = code(ROOT / "qml/components/MessageDelegate.qml")
    tap = s[s.index("function tapped()"):]
    tap = tap[:tap.index("\n    }\n")]
    assert tap.index("if (failed)") < tap.index("model.thread_root && !inThread") < tap.index("msg.turnDetails()")
    # the last one: the media rows' split (tapOnContent) has its own before it
    assert tap.index("} else if (isMedia || isFile) {") < tap.index("} else if (!plainLine) {") < tap.rindex("msg.turnDetails()")
    assert "onTriggered: msg.tapped()" in s and "singleTap.stop()" in s


def test_details_turn_like_jolla_messages_and_only_then_animate():
    """Fade out 100 ms, height 100 ms, fade in 100 ms; the height's
    Behavior runs only during the turn, so pictures and reactions do not
    animate a row and the chat anchor is not fought. Planted-bug: drop the
    enabled line, or put a Behavior on the row's contentHeight."""
    s = code(ROOT / "qml/components/MessageDelegate.qml")
    turn = s[s.index("id: detailsTurn"):s.index("id: timeSlot")]
    assert re.findall(r"duration: (\d+)", turn) == ["100", "100", "100"]
    assert "ScriptAction { script: msg.showDetails = !msg.showDetails }" in turn
    slot = s[s.index("id: timeSlot"):s.index("id: stateRow")]
    assert re.search(r"Behavior on height \{\s*enabled: detailsTurn\.running\s*NumberAnimation \{ duration: 100; easing\.type: Easing\.InOutQuad \}", slot)
    assert "Behavior on contentHeight" not in s
    # the slot is as wide as what it shows: an x of its own on the Loader
    # or the time line was a binding loop that put the details off screen
    # (C2, 12-02)
    inside = s[s.index("id: timeSlot"):s.index("readonly property real markSize")]
    assert "x: parent.width - width" not in inside[inside.index("id: detailsLoader"):]
    block = s[s.index("id: detailsBlock"):s.index("id: reactionPills")]
    # the chat's text size on Theme's (Settings > App > Chat view)
    sizes = set(re.findall(r"font\.pixelSize: ([\w.]+)", block))
    assert sizes == {"fontExtraSmall"}, sizes
    # the read-by names wrap, under the same setting as the time line
    assert "app.showReadBy && model.read_by" in block and "rustrx-la-read-by" in block
    # "edited" opens the history the menu's way, its long press the menu
    assert 'actions.run("history"' in block and "LinkTaps {" in block


def test_sender_name_tap_mentions_at_the_cursor():
    """A tap on the sender's name puts a mention into the composer the @
    list's way (the person in `picked`, so the message carries it), from
    the room and the thread page; a long press there still opens the menu.
    Planted-bug: insert the name without addPicked (a plain word, no
    mention), leave a page unwired, or drop the onPressAndHold."""
    s = code(ROOT / "qml/components/MessageDelegate.qml")
    name = s[s.index("id: nameTap"):]
    name = name[:name.index("\n                        }\n")]
    assert "msg.mentionSender(model.sender" in name and "onPressAndHold: if (msg.menu) msg.openMenu()" in name
    assert "enabled: !msg.selecting" in name
    c = code(ROOT / "qml/components/Composer.qml")
    m = c[c.index("function mention(userId, name)"):]
    m = m[:m.index("\n    }\n")]
    assert "Completion.mentionAt(input.text, input.cursorPosition, name)" in m and "addPicked(userId, name)" in m
    assert "Qt.inputMethod.commit()" in m
    pick = c[c.index("function pickMention(s)"):]
    assert "addPicked(s.user_id, name)" in pick[:pick.index("\n    }\n")]
    for page in ("RoomPage.qml", "ThreadPage.qml"):
        assert "page.composer.mention(userId, name)" in code(ROOT / "qml/pages" / page), page


def test_picture_viewer_leaves_on_a_swipe_down_and_saves_from_below():
    """The picture viewer (the author, 12-02): a swipe down on a whole
    picture leaves, as Jolla Gallery; Save is in a push-up menu; a zoomed
    picture pans. Planted-bug: put the Translate on the flickable (the
    picture went at half the finger's speed on the C2), arm a zoomed
    picture or one with the menu open, take Silica's verticalVelocity for
    the flick (meaningless with every step set back) or the fastest
    window instead of the newest, pop without the
    once-only guard, leave contentY below the top after a zoom out, or
    bring back the pull-down menu."""
    s = code(ROOT / "qml/pages/ImagePage.qml")
    assert "PullDownMenu" not in s and "FullscreenContentPage" not in s
    menu = s[s.index("PushUpMenu {"):]
    menu = menu[:menu.index("\n                }\n")]
    assert 'qsTrId("rustrx-me-save")' in menu and "rustrx.exportMedia(page.roomId, slide.eventId, slide.itemNo)" in menu
    flick = s[s.index("SilicaFlickable {"):s.index("PushUpMenu {")]
    assert "topMargin: !slide.zoomed && !slide.pinching && !pushUp.active ? height : 0" in flick
    assert "transform" not in flick
    assert "if (dragging && slide.leaveArmed) slide.follow(-contentY)" in flick
    drag = flick[flick.index("onDraggingChanged:"):flick.index("onFlickStarted:")]
    assert "slide.leaveArmed = topMargin > 0" in drag
    assert "if (!slide.endDrop() || !page.leave()) springBack.start()" in drag
    assert "onFlickStarted: if (slide.drop > 0) cancelFlick()" in flick
    spring = flick[flick.index("id: springBack"):]
    spring = spring[:spring.index("}")]
    assert "target: slide" in spring and 'property: "drop"' in spring and "to: 0" in spring
    assert "duration: Tunables.imageSpringBackMs" in spring
    assert re.search(r"opacity: slide\.leaveArmed \? 1 - \(1 - Tunables\.imageLeaveFade\) \* Math\.min\(1, slide\.drop / slide\.leaveLine\) : 1", flick)
    # the pictures move, all three, by the one Translate
    assert re.search(r"Translate \{\s*id: shift\s*y: slide\.leaveArmed \? slide\.drop \+ Math\.min\(0, flick\.contentY\) : 0\s*\}", s)
    for ident in ("image", "deep", "gif"):
        assert re.search(r"id: %s\s*transform: shift" % ident, s), ident
    end = s[s.index("function endDrop()"):]
    end = end[:end.index("\n            }\n")]
    assert "verticalVelocity" not in end and "now - movedTime > 100 ? 0" in end
    # the newest window, not the fastest: a turn back up at the end stays
    assert "window >= 20 ? (drop - sampleDrop) * 1000 / window : dropSpeed" in end and "Math.max(dropSpeed" not in end
    assert "!pinching && (drop > leaveLine || speed > Tunables.imageLeaveFlick * Theme.pixelRatio)" in end
    assert "leaveLine: flick.height * Tunables.imageLeaveShare" in s
    leave = s[s.index("function leave()"):]
    leave = leave[:leave.index("\n    }\n")]
    assert "if (leaving || status !== PageStatus.Active) return false" in leave and "pageStack.pop()" in leave
    assert "if (!slide.zoomed && contentY < 0) contentY = 0" in s and "onPinchFinished: flick.settle()" in s
    pinch = s[s.index("onPinchStarted:"):s.index("onPinchUpdated:")]
    assert "slide.leaveArmed = false" in pinch and "slide.drop = 0" in pinch
    t = read("qml/singletons/Tunables.qml")
    for name, value in (("imageLeaveShare", "0.25"), ("imageLeaveFlick", "1000"),
                        ("imageLeaveFade", "0.3"), ("imageSpringBackMs", "200")):
        assert re.search(r"property (real|int) %s: %s\n" % (name, re.escape(value)), t), name


def test_picture_viewer_shows_the_picture_or_says_why_not():
    """Every picture opened on the jp26 came up as an empty page (12-03):
    the topMargin that leaves room for the swipe down arrived with the
    slide's size, and the Flickable kept its view at the new beginning,
    contentY = -topMargin, the picture a screen below. A whole picture at
    rest is put back at the top; and the page is never empty: a spinner
    while the picture decodes, a line where nothing can be drawn.
    Planted-bug: drop the guard; let it also act while dragging, while
    armed for the leave or zoomed (the swipe down and the pan stop
    working); keep the spinner to the fetch only; drop the line."""
    s = code(ROOT / "qml/pages/ImagePage.qml")
    flick = s[s.index("SilicaFlickable {"):s.index("PushUpMenu {")]
    handler = flick[flick.index("onContentYChanged:"):flick.index("onDraggingChanged:")]
    assert "if (dragging && slide.leaveArmed) slide.follow(-contentY)" in handler
    guard = handler[handler.index("else if"):]
    for cond in ("contentY < 0", "!moving", "!slide.leaveArmed", "!slide.zoomed", "!slide.pinching",
                 "!springBack.running", "!page.leaving"):
        assert cond in guard, cond
    assert "contentY = 0" in guard
    assert "readonly property bool drawn: image.status === Image.Ready || gif.status === Image.Ready || deep.status === Image.Ready" in s
    assert "readonly property bool decoding: image.status === Image.Loading || gif.status === Image.Loading" in s
    assert "readonly property bool unshown: current && fullLoaded && !drawn && !decoding" in s
    busy = s[s.index("BusyIndicator {"):]
    busy = busy[:busy.index("visible: running")]
    assert "(slide.decoding && !slide.drawn)" in busy
    note = s[s.index("Note {", s.index("BusyIndicator {")):]
    assert 'slide.unshown ? qsTrId("rustrx-la-picture-unshown")' in note
    assert 'id="rustrx-la-picture-unshown"' in read("translations/harbour-rustrx.ts")


def test_media_rows_open_on_their_content_and_show_details_below():
    """On a picture, video, sticker or file only a tap on it opens it; a
    tap on its time line shows the details as on a text message, and a
    long "read by" never widens the message (the author, 12-03: his meme
    stood off the right edge, and its details could not be reached).
    Planted-bug: take the tap's place in tapped() (the timer's, no mouse
    there) instead of at the click; ask before the failed resend; drop the
    content target; size the time line or the details by innerMax again."""
    s = code(ROOT / "qml/components/MessageDelegate.qml")
    click = s[s.index("    onClicked: {"):]
    click = click[:click.index("\n    }\n")]
    assert click.index("tapOnContent = Details.inside(tapRect(), mouse.x, mouse.y)") < click.index("singleTap.restart()")
    tapped = s[s.index("function tapped()"):]
    tapped = tapped[:tapped.index("\n    }\n")]
    split = tapped.index("if (Details.splitsTaps(msgType) && !tapOnContent)")
    assert tapped.index("msg.resend(model.txn_id)") < split < tapped.index('if (msgType === "audio")')
    branch = tapped[split:tapped.index("return", split)]
    assert "msg.openThread(model.thread_root, false)" in branch and "msg.turnDetails()" in branch
    assert "mouse." not in tapped
    assert 'Binding { target: msg; property: "tapTarget"; value: isMedia ? mediaBox.item : isGallery ? galleryBox.item : msgType === "file" ? bodyRow : null }' in s
    assert re.search(r"lineMax: Details\.lineMax\(msgType, innerMax,\s*\[mediaBox\.active \? mediaBox\.width : 0, galleryBox\.active \? galleryBox\.width : 0, "
                     r'msgType === "file" \? bodyRow\.width : 0,\s*captionBox\.active \? captionBox\.width : 0, '
                     r"quoteBox\.active \? quoteBox\.width : 0\]\)", s)
    assert "readonly property real maxWidth: inner.lineMax" in s
    state = s[s.index("id: stateRow"):]
    label = state[state.index("Label {"):]
    label = label[:label.index("truncationMode")]
    assert "inner.lineMax - stateRow.marksWidth" in label and "innerMax" not in label.replace("inner.lineMax", "")
    for ident in ("mediaBox", "captionBox", "quoteBox"):
        assert len(re.findall(r"id: %s\b" % ident, s)) == 1, ident


def test_an_empty_room_says_so_only_after_its_first_page():
    """A room the event cache had nothing of (every room once after the
    SDK 0.20's cache migration) waits for the sync and the server before
    its first rows, longer than the open grace: "No messages yet" showed
    over a room that was still loading. The note now waits for the core's
    "first_page" (or a failed open), the grace only for the offline note;
    every reopen starts waiting again, and the core sends first_page after
    the live open's first page and after a focused open.
    Planted-bug: the note gated on openGrace alone; a reopen without the
    reset; the core's emit dropped, before the page or before the rows went
    out; the signal not wired."""
    page = code(ROOT / "qml/pages/RoomPage.qml")
    note = _blocks(page, "ViewPlaceholder")[0]
    assert "page.firstPage" in note and "!online && !openGrace.running" in note, note
    assert "onFirstPage: if (roomId === page.roomId) page.firstPage = true" in page
    # each open after the first one resets the wait
    opens = [m.start() for m in re.finditer(r"rustrx\.openRoom(At)?\(", page)]
    first = page.index("Component.onCompleted")
    for at in opens:
        if first < at < page.index("}", first):
            continue
        before = page[max(0, at - 120):at]
        assert "firstPage = false" in before, page[at - 120:at + 40]
    tl = read("core/src/core/timeline.rs")
    body = tl[tl.index("pub(crate) async fn open_room"):tl.index("async fn first_page_done")]
    live = body.index("tl.paginate_backwards(first).await")
    assert body.index("self.first_page_done(seq, &rid, ok, rows_rx).await", live) > live
    assert "self.first_page_done(seq, &rid, true, rows_rx).await" in body[:live]
    # after the rows: the SDK's timeline takes a page in on its own task, so
    # the pagination ended 136 to 220 ms before its rows went out, and the
    # note showed over a room about to fill (C2, 12-02)
    done = tl[tl.index("async fn first_page_done"):]
    done = done[:done.index("\n    }\n")]
    assert done.index("rows_out.wait_for(") < done.index('"ev": "first_page"'), done
    task = tl[tl.index("pub(crate) async fn timeline_task"):]
    task = task[:task.index("let _reactions_guard")]
    assert task.index("self.emit(ev);") < task.index("rows_out.send_replace(true)"), task
    cpp = read("src/Rustrx.cpp")
    assert 'type == QLatin1String("first_page")' in cpp and "emit firstPage(" in cpp
    assert "void firstPage(const QString &roomId, bool ok);" in read("src/Rustrx.h")


def test_chat_text_size_is_one_factor_on_theme_sizes():
    """The chat text size slider (the author's spec of 12-03): one factor,
    app.chatScale, on Theme's sizes for the bubble's texts, its padding,
    the emoji in the text and the composer's text. Planted-bugs: a text in
    the bubble left at a Theme size (it does not follow the slider); the
    scale applied twice (a size from an already scaled one); the emoji in
    the text left at their size; the slider's steps not the author's."""
    d = code(ROOT / "qml/components/MessageDelegate.qml")
    row = d[d.index("id: eventRow"):d.index("id: senderPicture")]
    assert "Theme.fontSize" not in row
    assert "readonly property real pad: Math.round(Theme.paddingMedium * app.chatScale)" in row
    for name in ("fontTiny", "fontExtraSmall", "fontSmall", "fontMedium"):
        m = re.search(r"readonly property int %s: Math\.round\(Theme\.fontSize\w+ \* app\.chatScale\)" % name, d)
        assert m, name
    assert "chatScale * app.chatScale" not in d
    assert d.count("font.pixelSize: fontMedium") == 2  # the body and a caption
    w = code(ROOT / "qml/harbour-rustrx.qml")
    assert w.count("Theme.fontSizeMedium * app.chatScale * Tunables.emoteScale") == 2
    assert "readonly property real chatScale: Math.max(40, Math.min(120, Math.round(cfg.chatTextSize / 10) * 10)) / 100" in w
    c = code(ROOT / "qml/components/Composer.qml")
    assert "font.pixelSize: Math.round(Theme.fontSizeMedium * app.chatScale)" in c
    t = code(ROOT / "qml/pages/settings/AppTab.qml")
    slider = t[t.index('objectName: "chat-text-size"'):]
    slider = slider[:slider.index("TextSwitch")]
    assert "minimumValue: 40" in slider and "maximumValue: 120" in slider and "stepSize: 10" in slider
    assert re.findall(r"qsTrId\(\"rustrx-la-text-size-(\d+)\"\)", slider) == [str(n) for n in range(40, 121, 10)]
    assert "property int chatTextSize: 100" in code(ROOT / "qml/components/Settings.qml")
    # Planted-bug: the slider writes before it shows the setting: Silica
    # pulls its first value up to the minimum, and opening the App tab set
    # every chat to 40 %
    assert "onValueChanged: if (loaded && " in slider
    # Planted-bug: the body's Row sized from the text's implicit width
    # while the text took the Row's width: a binding loop at each text size
    # change (the C2 and the jp26, 12-03)
    assert "width: Math.min(body.implicitWidth + lead, innerMax)" not in d
    assert "width: Math.min(implicitWidth, innerMax - bodyRow.lead)" in d


def test_sender_cues_only_in_groups():
    """Group rooms only (the author, 12-03): direct chats show no names and
    no pictures. Planted-bugs: the cues on in a direct chat; the name on
    one's own messages; the name on every message of a run; the pages not
    saying which kind of chat they show."""
    d = code(ROOT / "qml/components/MessageDelegate.qml")
    assert 'readonly property bool senderCues: chatKind === "group" && isEvent && !plainLine' in d
    assert 'visible: !own && chatKind !== "direct" && runFirst' in d
    assert "active: senderCues && runFirst" in d
    for page in ("RoomPage.qml", "ThreadPage.qml"):
        p = code(ROOT / "qml/pages" / page)
        assert 'chatKind: page.roomInfo && page.roomInfo.is_dm === true ? "direct" : "group"' in p, page
    # the neighbours again on each count change (an older page loading):
    # the run's first and last, and 0.9.1's hour gaps; the removed runs on
    # every change of the rows (a neighbour removed in place)
    assert d.count("if (v) v.count") == 3
    assert "v.model.revision" in d


def test_names_take_their_persons_colour_everywhere():
    """One colour per person wherever a name shows (the author, 12-03),
    in every room, not only on a group's run. Planted-bugs: the sender's
    name coloured only with the group cues (a quote, the More… page or a
    thread shows it plain); the quoted person in the old fixed colour;
    the details' Matrix ID left dim; the read by names joined plain (or
    from the names, which carry no ID); the mention pills of the body or
    the quote not coloured; the thread line's sender plain."""
    d = code(ROOT / "qml/components/MessageDelegate.qml")
    assert 'readonly property string personColour: app.personColour(model.sender || "")' in d
    assert "color: nameTap.pressed ? Theme.highlightColor : personColour || Theme.secondaryHighlightColor" in d
    assert 'var whoColour = app.personColour(r.sender || "") || Theme.secondaryHighlightColor' in d
    assert '"<font color=\\"" + whoColour + "\\">" + who + "</font>"' in d
    assert "color: personColour || dimColor" in d
    assert "SenderColours.styledNames(model.read_by, model.read_by_ids, app.senderColours)" in d
    # the time line's names; the details' each with its time (0.9.1)
    assert d.count(".arg(readByNames)") == 1 and "read_by.join" not in d
    assert "SenderColours.styledName(names[i], ids[i] || \"\", app.senderColours)" in d
    # the time line switches to styled text only with names in it
    assert "textFormat: readByText && !own ? Text.StyledText : Text.PlainText" in d
    # one's own: the names after the checks, styled, cut at the line's end
    own = d[d.index("id: readerNames"):]
    own = own[:own.index("}")]
    assert "visible: own && readByText" in own and "textFormat: Text.StyledText" in own and "text: visible ? readByNames" in own
    assert "SenderColours.colourMentions(spoilersShown.length ? spoilersShown : htmlText, app.senderColours)" in d
    assert "quoted = SenderColours.colourMentions(" in d
    assert "SenderColours.colourLead(model.thread_html" in d and "threadSummary.latest_sender, app.senderColours" in d
    assert "function personColour(userId) { return SenderColours.colourOf(userId, senderColours) }" in code(ROOT / "qml/harbour-rustrx.qml")
    # the lists of people
    assert "titleColour: app.personColour(modelData.user_id)" in code(ROOT / "qml/pages/MembersPage.qml")
    assert "texts.titleColour || Theme.primaryColor" in code(ROOT / "qml/components/RowTexts.qml")
    assert "app.personColour(modelData.user_id) || Theme.primaryColor" in code(ROOT / "qml/pages/ReactionsPage.qml")
    assert 'app.personColour(modelData.user_id || "") || Theme.primaryColor' in code(ROOT / "qml/components/Composer.qml")
    u = code(ROOT / "qml/pages/UserPage.qml")
    assert 'property: "titleColor"' in u and "value: app.personColour(page.userId)" in u
    # the found-message rows (HitRow): the searches and the thread list
    assert "SenderColours.styledName(row.senderName, row.sender, app.senderColours)" in code(ROOT / "qml/components/HitRow.qml")
    threads = code(ROOT / "qml/pages/ThreadsPage.qml")
    assert "senderName: row.t.root.sender_name" in threads and "sender: row.t.root.sender" in threads
    room_search = code(ROOT / "qml/pages/RoomSearchPage.qml")
    assert "senderName: row.m.sender_name || row.m.sender" in room_search and "sender: row.m.sender" in room_search
    across = code(ROOT / "qml/pages/MessageSearchPage.qml")
    assert "senderName: model.sender_name || model.sender" in across and "sender: model.sender" in across


def test_the_ids_beside_the_names_come_from_the_core():
    """The core sends each name's ID beside it. Planted-bugs: typing
    without its ids (the typing line plain), the signal not passing them
    on; read by without read_by_ids, or the role missing (read by plain);
    the thread summary without the latest sender's ID."""
    t = read("core/src/core/timeline.rs")
    assert '"names": who, "user_ids": ids' in t
    s = read("core/src/serialize.rs")
    assert 'put(&mut o, "read_by_ids"' in s and 'put(&mut t, "latest_sender", latest.sender.as_str())' in s
    assert 'ev.value("user_ids").toStringList()' in read("src/Rustrx.cpp")
    assert "void typing(const QString &roomId, const QStringList &names, const QStringList &userIds);" in read("src/Rustrx.h")
    assert '"read_by_ids"' in read("src/TimelineModel.cpp")
    p = read("docs/PROTOCOL.md")
    assert "`user_ids` (theirs, in the same order)" in p and "`read_by_ids`" in p and "`latest_sender`" in p
    r = code(ROOT / "qml/pages/RoomPage.qml")
    assert "page.typingIds = userIds" in r
    assert 'SenderColours.styledName(typingNames[i], typingIds[i] || "", app.senderColours)' in r
    # the typing line above the field is styled text, as the header's
    line = r[r.index("id: typingLine"):]
    line = line[:line.index("wrapMode")]
    assert "textFormat: Text.StyledText" in line


def test_room_header_is_mirrored_and_coloured_in_direct_chats_only():
    """The room page's header mirrored (the author, 12-03): the picture
    left-most, the name beside it, the line under it left-aligned, in
    every room; a direct chat's name in the partner's colour, a group's in
    Silica's. Planted-bugs: the picture still at the right; the title
    still anchored right (it stays at the right edge); the description
    left right-aligned or plain text (the coloured typing names show as
    tags); the colour bound for every room (groups coloured by the empty
    ID or always) or without the pressed light; a description string not
    escaped now that the line is styled text."""
    r = code(ROOT / "qml/pages/RoomPage.qml")
    h = r[r.index("PageHeader {\n        id: header"):]
    h = h[:h.index("var dm = page.roomInfo")]
    assert "rightMargin" not in h.replace("leftMargin", "")
    assert "_titleItem.anchors.right = undefined" in h and "_titleItem.anchors.left = header.left" in h
    assert "_descriptionLabel.anchors.right = undefined" in h and "_descriptionLabel.anchors.left = header.left" in h
    assert "_descriptionLabel.horizontalAlignment = Text.AlignLeft" in h
    assert "_descriptionLabel.textFormat = Text.StyledText" in h
    assert "leftMargin: textStart" in h
    pic = h[h.index("Image {"):]
    assert "left: parent.left" in pic and "leftMargin: Theme.horizontalPageMargin" in pic and "right:" not in pic
    assert ("readonly property string partnerColour: page.roomInfo && page.roomInfo.is_dm === true"
            ' ? app.personColour(page.roomInfo.dm_user || "") : ""') in h
    assert "when: header.partnerColour.length > 0" in h
    assert "value: header.highlighted ? Theme.highlightColor : header.partnerColour" in h
    assert "titleColor:" not in h
    for tid in ("rustrx-la-left-room-read-only", "rustrx-la-cover-connecting", "rustrx-la-cover-offline", "rustrx-la-video-shrinking"):
        assert 'Markup.escaped(qsTrId("%s"' % tid in h, tid


def test_own_messages_at_the_margin_others_short_of_them():
    """No picture of one's own beside one's messages and no slot for one
    (the author, 12-03): own bubbles end at the page margin; each side
    keeps the same far gap, so others' never reach as far right as one's
    own. Planted-bugs: keep the slot for own rows (own messages pushed off
    the margin again); keep the picture on own rows; give others' bubbles
    the own side's width (a long one ends at the own right edge)."""
    d = code(ROOT / "qml/components/MessageDelegate.qml")
    row = d[d.index("id: eventRow"):d.index("id: bubble")]
    assert "readonly property real avatarSlot: senderCues && !own ? avatarSize + avatarGap : 0" in row
    assert "readonly property real farGap: Theme.itemSizeSmall" in row
    assert "readonly property real bubbleWidth: width - sideMargin - farGap - avatarSlot" in row
    bubble = d[d.index("id: bubble"):d.index("id: inner")]
    assert "x: own ? parent.width - width - sideMargin : sideMargin + parent.avatarSlot" in bubble
    av = bubble[bubble.index("id: senderAvatar"):]
    assert "active: senderCues && runFirst && !own" in av[:av.index("sourceComponent")]
    pic = d[d.index("id: senderPicture"):d.index("id: readMarkerRow")]
    assert "ownReader" not in pic


def test_sender_picture_centres_on_the_name_line():
    """The sender's picture beside a run's first bubble: its centre level
    with the name line's (the author, 12-03). Planted-bugs: the picture at
    the bubble's top (y 0, it sits above the name); the bubble's padding
    left out (the picture half a padding too high); no floor (a small text
    size pulls it above the bubble)."""
    d = code(ROOT / "qml/components/MessageDelegate.qml")
    av = d[d.index("id: senderAvatar"):]
    av = av[:av.index("sourceComponent: senderPicture")]
    assert "y: Math.max(0, Math.round(bubble.edge + (senderName.implicitHeight - size) / 2))" in av
    name = d[d.index("id: senderName"):]
    name = name[:name.index("MouseArea")]
    assert "font.pixelSize: senderCues ? fontSmall : fontExtraSmall" in name


# --- the debug log: no free text from users (Datensparsamkeit, 12-03) ---

# a field or variable that holds what a user typed or named: never in a log call
FREE_TEXT_FIELDS = {
    "display_name", "displayname", "displayName", "name", "room_name", "roomName",
    "sender_name", "senderName", "topic", "body", "formatted_body", "filename",
    "fileName", "file_name", "caption", "search_term", "searchTerm", "term", "text",
}

# log calls whose word matches but holds none of that (file, the call's
# start), each with its reason
FREE_TEXT_ALLOWED = {
    ("src/Voip.cpp", 'qWarning() << "voip: remote SDP does not parse, or is too big:" << text.size() << "bytes"'):
        "the SDP's size only",
    ("src/Handover.cpp", 'qWarning() << "stand-in: cannot write" << f.fileName() << f.errorString()'):
        "the app's own handover file",
    ("src/Handover.cpp", 'qWarning() << "background: cannot write" << f.fileName() << f.errorString()'):
        "the app's own state file",
    ("src/PrivateSettings.cpp", 'qWarning() << "settings: cannot write" << m_settings.fileName() << "; dconf kept for the next start"'):
        "the app's own settings file",
    ("src/OtherPlayers.cpp", 'qInfo().noquote() << "players: paused" << name'): "a media player's bus name",
    ("src/OtherPlayers.cpp", 'qInfo().noquote() << "players: resumed" << name'): "a media player's bus name",
    ("src/UnifiedPush.cpp", 'qInfo().noquote() << "push: distributor" << name << "taken with the user\'s yes"'):
        "the push distributor's bus name",
    ("src/UnifiedPush.cpp", 'qInfo() << "push: connector name not taken" << bus.lastError().name() << "- asking its holder"'):
        "a D-Bus error's name",
    ("core/src/core/auto_save.rs", 'info!(mode = mode.name(), "auto save: set")'):
        "the auto save mode's name",
    ("src/NotifyGate.h", 'qWarning().noquote() << "notification:" << what << "refused: from" << describe(bus, sender)'):
        "a D-Bus error's name",
}

LOG_CALLS = {
    "cpp": re.compile(r"\b(?:qInfo|qWarning|qDebug|qCritical|qCDebug|qCInfo|qCWarning)\s*\("),
    "qml": re.compile(r"\bconsole\.(?:log|warn|error|info|debug)\s*\("),
    "rust": re.compile(r"\b(?:info|debug|warn|error|trace)!\s*\("),
}


def _literal_end(s, i):
    """The index after the string literal that starts at s[i] (a quote)."""
    q = s[i]
    i += 1
    while i < len(s) and s[i] != q:
        i += 2 if s[i] == "\\" else 1
    return i + 1


def log_statements(text, lang):
    """Every log call in `text`: the call with its arguments, to its `;`
    (C++, where << chains go on after the call's parentheses) or its
    closing parenthesis (QML and Rust); literals are skipped while counting."""
    out = []
    for m in LOG_CALLS[lang].finditer(text):
        line_start = text.rfind("\n", 0, m.start()) + 1
        if text[line_start:m.start()].lstrip().startswith("//"):
            continue
        i, depth = m.end() - 1, 0
        while i < len(text):
            c = text[i]
            if c in "\"'" and not (lang == "rust" and c == "'"):
                i = _literal_end(text, i)
                continue
            if c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
                if depth == 0 and lang != "cpp":
                    i += 1
                    break
            elif c == ";" and depth == 0:
                break
            i += 1
        out.append(text[m.start():i])
    return out


def free_text_in(stmt, lang):
    """The free-text words a log statement interpolates: its code outside
    the literals, and in Rust the {captures} inside its format string."""
    words = []
    code_part = []
    i = 0
    while i < len(stmt):
        c = stmt[i]
        if c in "\"'" and not (lang == "rust" and c == "'"):
            end = _literal_end(stmt, i)
            # a field read by its name: ev.value("name"), ev["body"]
            if stmt[i + 1:end - 1] in FREE_TEXT_FIELDS:
                words.append(stmt[i + 1:end - 1])
            if lang == "rust":
                words += re.findall(r"\{([A-Za-z_][A-Za-z0-9_]*)", stmt[i:end])
            code_part.append(" ")
            i = end
            continue
        code_part.append(c)
        i += 1
    words += re.findall(r"[A-Za-z_][A-Za-z0-9_]*", "".join(code_part))
    return sorted({w for w in words if w in FREE_TEXT_FIELDS})


def test_log_scanner_finds_planted_free_text():
    """The scanner itself, against planted bugs in each language: a room
    name, a body through a {capture}, a topic as a field, a file's name in a
    << chain, a display name in console.log; and what it must let pass."""
    planted = [
        ('tracing::info!(room = %room.room_id(), name = %room.name(), "x");', "rust"),
        ('tracing::info!("sent: {body}");', "rust"),
        ('tracing::warn!(topic = ?ev.topic, "x");', "rust"),
        ('qInfo() << "upload"\n            << info.fileName() << "done";', "cpp"),
        ('console.log("member", m.displayName, "joined")', "qml"),
        ('qInfo() << "joined" << ev.value("name").toString();', "cpp"),
        ('console.log("row", row["body"])', "qml"),
        ('tracing::info!(t = %ev["topic"], "x");', "rust"),
    ]
    for stmt, lang in planted:
        found = log_statements(stmt, lang)
        assert len(found) == 1 and free_text_in(found[0], lang), (stmt, found)
    clean = [
        ('tracing::info!(room = %room_id, "the room name is not logged");', "rust"),
        ('qInfo() << "command" << cmd << "account" << key;', "cpp"),
        ('console.log("error:", cmd)', "qml"),
    ]
    for stmt, lang in clean:
        found = log_statements(stmt, lang)
        assert len(found) == 1 and not free_text_in(found[0], lang), (stmt, found)


def test_no_free_text_from_users_in_the_log():
    """No log call interpolates a display name, room name, topic, message
    body, file name, caption or search term (the author, 12-03: the best
    privacy is data not collected; ids alone are mapped at sharing). The
    scan sees the call only: a value worked out before it (ChatTrace's row
    text, once) is the reviewer's to catch. Planted-bug: log a room's
    name, `tracing::info!(name = %room.name(), ...)`, in rooms.rs."""
    hits = []
    for paths, lang in ((CPP, "cpp"), (QML_JS, "qml"), (RUST, "rust")):
        for p in paths:
            rel = p.relative_to(ROOT).as_posix()
            for stmt in log_statements(code(p), lang):
                found = free_text_in(stmt, lang)
                flat = re.sub(r"\s+", " ", stmt)
                if found and not any(r == rel and flat.startswith(start) for r, start in FREE_TEXT_ALLOWED):
                    hits.append(f"{rel}: {found}: {flat[:160]}")
    assert not hits, "\n".join(hits)


def test_allowed_free_text_words_still_exist():
    """Each allowed call is still in its file, or the allowance goes."""
    for (rel, flat), why in FREE_TEXT_ALLOWED.items():
        lang = "rust" if rel.endswith(".rs") else "cpp" if rel.startswith("src/") else "qml"
        stmts = [re.sub(r"\s+", " ", s) for s in log_statements(code(ROOT / rel), lang)]
        assert any(st.startswith(flat) for st in stmts), (rel, flat, why)


def test_a_waiting_push_notifies_at_once_and_updates_in_place():
    """A push-woken fetch that waits (a missing room key: 10-18 s on the
    jp26) posts the room's line at once without the text, and the same
    event's second push_notification updates that line in place: no second
    count; an event that shows nothing once fetched takes the line back.
    Not in a muted or mentions-only room. Since 0.9.4 (the author's B5) the
    provisional line is quiet (no preview: no banner, no sound) and the
    text brings the banner; a fetch that fails sends the quiet line again
    without "provisional", so it alerts.
    Planted-bug: the update counted again (`+ 1` back).
    Planted-bug: the provisional line with its preview (an early banner).
    Planted-bug: the provisional line in the message category (its sound).
    Planted-bug: the update without its preview (no banner at all).
    Planted-bug: no take-back on a filtered event.
    Planted-bug: the provisional one sent while the fetch is paused.
    Planted-bug: a failed fetch leaves the quiet line as it was."""
    s = code(ROOT / "qml/Service.qml")
    push = s[s.index("function notifyPush("):s.index("function retractPush(")]
    assert "var update = !!early && early.eventId === eventId" in push
    assert push.count("(update ? 0 : 1)") == 2, push
    # the quiet line's empty preview set explicitly: the plugin fills a
    # preview without a value with the title and text (9414 on the jp26)
    assert "if (provisional) {\n            noPreview(n)" in push
    service = (ROOT / "qml/Service.qml").read_text()
    helper = service[service.index("function noPreview(n)"):]
    helper = helper[:helper.index("\n    }")]
    assert 'n.previewSummary = "-"\n        n.previewSummary = ""' in helper
    assert 'n.previewBody = "-"\n        n.previewBody = ""' in helper
    assert 'update ? "" :' not in push
    # lipstick plays the category's feedback at every publish: the quiet
    # line goes in the category without one (planted: the line removed)
    assert 'n.category = "x-harbour-rustrx.silenced"' in push[push.index("if (provisional) {"):]
    assert push.index("var n = roomNote(account, roomId)") < push.index('n.category = "x-harbour-rustrx.silenced"')
    assert "x-nemo-feedback" not in read("notificationcategories/x-harbour-rustrx.silenced.conf")
    assert "onPushRetracted: service.retractPush(account, roomId, eventId)" in s
    retract = s[s.index("function retractPush("):]
    assert "if (early.created) {\n            closeNotification(account, roomId)" in retract
    core = read("core/src/core/push.rs")
    assert '"body": null,' in core and '"provisional": true,' in core
    other = core[core.index("                other => {"):]
    assert other.index("self.push_retract(provisional, &room_id, &event_id);") < other.index("return Ok(());")
    assert "let early = self.rt.spawn(self.push_provisional(" in core
    failed = core[core.index("let status = match status {"):core.index("            match status {")]
    assert 'line.remove("provisional");' in failed and "self.emit(serde_json::Value::Object(line));" in failed
    assert failed.index("self.emit(") < failed.index("return Err(e.into());")
    assert "self.emit(line.clone());\n        Some(line)" in core
    assert "matches!(mode, None | Some(RoomNotificationMode::AllMessages))" in core
    assert 'ev.value("provisional").toBool()' in read("src/Rustrx.cpp")


# --- runtime QML warnings the phones logged (0.9 clean slate, 12-05) ---

def _block_end(src, at):
    """The index after the brace block that opens at src[at]."""
    depth, quote, i = 0, None, at
    while i < len(src):
        c = src[i]
        if quote:
            if c == "\\":
                i += 2
                continue
            if c == quote:
                quote = None
        elif c in "\"'":
            quote = c
        elif c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    return len(src)


def _own_lines(obj):
    """An object's own lines (its bindings), without its children's."""
    depth, quote, cur, out = 0, None, [], []
    for i, c in enumerate(obj):
        if quote:
            if c == quote and obj[i - 1] != "\\":
                quote = None
        elif c in "\"'":
            quote = c
        elif c == "{":
            depth += 1
            continue
        elif c == "}":
            depth -= 1
            continue
        if depth == 1:
            if c == "\n":
                out.append("".join(cur))
                cur = []
            else:
                cur.append(c)
    return out


def loader_roots_reading_parent(path):
    """The bindings on parent in the root object of every Component a
    Loader shows (inline, or by its id in a sourceComponent expression)."""
    src = code(path)
    shown = set()
    for m in re.finditer(r"sourceComponent:\s*([^\n]+(?:\n\s*[?:][^\n]*)*)", src):
        shown |= set(re.findall(r"\b([a-z]\w*)\b", m.group(1)))
    out, roots = [], []
    for m in re.finditer(r"\bComponent\s*\{", src):
        start = m.end() - 1
        inner = src[start + 1:_block_end(src, start) - 1]
        named = re.match(r"\s*id:\s*(\w+)", inner)
        inline = re.search(r"sourceComponent:\s*$", src[:m.start()])
        if not inline and not (named and named.group(1) in shown):
            continue
        root = re.search(r"\b[A-Z]\w*(\.\w+)*\s*\{", inner)
        if not root:
            continue
        at = start + 1 + root.end() - 1
        roots.append(at)
    # the item written straight in: sourceComponent: Rectangle { ... }
    for m in re.finditer(r"sourceComponent:\s*[A-Z]\w*(?:\.\w+)*\s*\{", src):
        roots.append(m.end() - 1)
    for at in roots:
        for line in _own_lines(src[at:_block_end(src, at)]):
            if re.search(r"\bparent\.\w", line) and not re.search(r"\bparent\s*(\?|&&)", line):
                out.append("%s: %s" % (path.relative_to(ROOT), line.strip()))
    return out


def test_a_loaders_item_never_reads_its_parent():
    """A Loader lets go of its item (parent null) before it deletes it,
    when sourceComponent changes; a binding on parent.* in the item's root
    then threw "TypeError: Cannot read property of null" (MessageDelegate's
    rows, each time a call's chat opened). The root takes the Loader by
    its id, or guards parent. Planted-bug: eventRow's width back on
    parent.width."""
    found = []
    for p in QML:
        found += loader_roots_reading_parent(p)
    assert not found, found


def test_loader_root_scan_finds_a_planted_parent(tmp_path):
    planted = tmp_path / "Planted.qml"
    planted.write_text("Item {\n    Loader {\n        id: l\n        sourceComponent: big ? rowA\n"
                       "                            : rowB\n    }\n    Component {\n        id: rowB\n"
                       "        Column {\n            width: parent.width\n            Label { width: parent.width }\n"
                       "        }\n    }\n    Loader {\n        sourceComponent: Rectangle {\n"
                       "            height: parent.height\n        }\n    }\n}\n", encoding="utf-8")
    global ROOT
    old, ROOT = ROOT, tmp_path
    try:
        assert loader_roots_reading_parent(planted) == ["Planted.qml: width: parent.width",
                                                        "Planted.qml: height: parent.height"]
    finally:
        ROOT = old


def test_no_source_size_side_read_from_the_other():
    """sourceSize is one value: a side bound to the other side of the same
    image notifies itself (MainPage's inbox bell logged a binding loop on
    sourceSize.height at every layout). Planted-bug: the bell's
    "sourceSize.height: sourceSize.width" back."""
    found = []
    for p in QML:
        for n, line in enumerate(code(p).splitlines(), 1):
            if re.search(r"\bsourceSize\.(width|height)\s*:.*(?<![\w.])sourceSize\b", line):
                found.append("%s:%d" % (p.relative_to(ROOT), n))
    assert not found, found


def test_search_section_headers_read_no_list_model_in_a_binding():
    """MessageSearchPage's section header read hits.get(i) in its text
    binding: a ListModel row's object announced its roles on that first
    read, a binding loop on the header's text. The names come from
    SearchAll.groupNames, set before the rows. Planted-bug: the loop over
    hits.get() back in the header."""
    d = code(ROOT / "qml/pages/MessageSearchPage.qml")
    header = d[d.index("section.delegate:"):d.index("delegate: HitRow")]
    assert "hits.get(" not in header
    assert "page.groupNames[section]" in header
    show = d[d.index("function show()"):]
    show = show[:show.index("\n    }\n")]
    assert show.index("groupNames = SearchAll.groupNames(rows)") < show.index("hits.append")


def test_a_volume_key_silences_a_ring():
    """A volume key while it rings silences it, as the phone app's
    IncomingCallView does (the keys through Nemo.Policy's ScaleButton,
    only while it rings): the ring's notification goes (lipstick stops a
    feedback only then) and comes back in a category without feedback.
    Planted-bug: the silenced category keeps the ringtone. Planted-bug:
    the notification posted again without closing the ringing one (the
    ringtone plays on). Planted-bug: the keys taken outside a ring."""
    conf = read("notificationcategories/x-harbour-rustrx.silenced.conf").split()
    assert conf == ["x-nemo-priority=120"], conf
    assert "notificationcategories/x-harbour-rustrx.silenced.conf" in read("harbour-rustrx.pro")
    assert "nemo-qml-plugin-policy-qt5" in read("rpm/harbour-rustrx.spec")
    s = code(ROOT / "qml/Service.qml")
    fn = s[s.index("function silenceRing("):]
    fn = fn[:fn.index("\n    }\n")]
    assert fn.index(".close()") < fn.index("n.silenced = true") < fn.index("n.publish()"), fn
    assert '"x-harbour-rustrx.silenced"' in s
    v = code(ROOT / "qml/pages/VoipPage.qml")
    perm = v[v.index("Permissions {"):]
    perm = perm[:perm.index("\n    }\n")]
    assert 'enabled: page.callState === "incoming"' in perm and "Resource.ScaleButton" in perm
    assert "Keys.onVolumeDownPressed: silenceRing()" in v and "Keys.onVolumeUpPressed: silenceRing()" in v


def test_silent_accounts_are_private_and_gate_every_line():
    """The per-session switch's list lives in Rustrx's own file, not in
    dconf where any app could silence an account, and every kind of line
    it is about asks it first, calls too (the author, 12-07). Planted-bug:
    the alias on `look`, onPushNotification without the check, or the
    ring emitted before the check."""
    settings = read("qml/components/Settings.qml")
    assert "property alias silentAccounts: own.silentAccounts" in settings
    dconf = settings[settings.index("ConfigurationGroup {"):]
    assert "silentAccounts" not in dconf
    assert '{ "silentAccounts", QStringLiteral("[]") }' in read("src/PrivateSettings.cpp")
    service = read("qml/Service.qml")
    for handler in ("onNewMessages:", "onPushNotification:", "onInvited:", "onNewKnock:", "onMemberJoined:"):
        line = service[service.index(handler):]
        line = line[:line.index("\n        on", 1)]
        assert "accountSilent(account)" in line, handler
    # calls: dropped in C++ (Rustrx::accountSilent), and the push registration follows
    cpp = read("src/Rustrx.cpp")
    ring = cpp[cpp.index('type == QLatin1String("call_ring")'):]
    assert ring.index("accountSilent(a)") < ring.index("emit callRing(")
    voip = cpp[cpp.index("if (type == QLatin1String(\"voip\") && accountSilent(a)"):]
    assert voip.index("m.call.invite") < voip.index("m_voip->handleEvent(ev)")
    assert 'key == QLatin1String("silentAccounts")' in cpp and "applySilence();" in cpp


def test_blocking_a_device_asks_first_and_unblocking_does_not():
    """Block (the SDK's blacklist: no keys to that device) runs only after
    the row's remorse (the author's "with a confirm", 12-07); Unblock goes
    at once. Planted-bug: the command sent before the remorse, or the
    remorse skipped for Block."""
    s = code(ROOT / "qml/pages/UserPage.qml")
    fn = s[s.index("function setBlocked(blocked)"):]
    fn = fn[:fn.index("\n                    }\n")]
    first = fn.index("if (!blocked) {")
    assert fn.index("remorseAction(") > first
    after = fn[fn.index("remorseAction("):]
    assert "core.command(c)" in after
    assert fn[:fn.index("remorseAction(")].count("rustrx.command(c)") == 1  # Unblock's only


def test_the_accounts_notifications_are_on_the_account_tab():
    """The account's notification switches (this phone, the server's
    master rule, the defaults, the push rules, Keywords) are on Settings >
    Account, one section; App keeps the app-wide ones (the author, 12-07).
    Planted-bug: a push-rule switch left on the App tab."""
    account = code(ROOT / "qml/pages/settings/AccountTab.qml")
    app_tab = code(ROOT / "qml/pages/settings/AppTab.qml")
    keys = ["notify-this-phone", "account-notifications", "default-dm", "default-group", "rule-room-mention",
            "rule-user-mention", "rule-display-name", "rule-user-name", "rule-invites", "rule-calls",
            "rule-bot-notices", "keywords"]
    for k in keys:
        assert f'objectName: "{k}"' in account, k
        assert f'objectName: "{k}"' not in app_tab, k
    section = account.index('SectionHeader { text: qsTrId("rustrx-se-notifications") }')
    assert all(section < account.index(f'objectName: "{k}"') for k in keys)
    for k in ["closed-mode", "notify-reply", "notify-reactions", "notify-joins"]:
        assert f'objectName: "{k}"' in app_tab, k


def test_a_direct_chats_header_opens_the_person():
    """The author, 12-08: a tap on a direct chat's header opens the other
    person's page; in a group it opens Room info (navigateForward).
    Planted bug: always navigateForward."""
    r = read("qml/pages/RoomPage.qml")
    h = r[r.index("        // a tap on the header: in a direct chat the person's page"):]
    h = h[:h.index("        Icon {")]
    assert "page.roomInfo.is_dm === true" in h and "dm_user" in h
    assert 'Qt.resolvedUrl("UserPage.qml")' in h and "pageStack.navigateForward()" in h


def test_the_app_tab_is_sorted_by_where_a_setting_acts():
    """Settings > App in the author's sorting (12-08,
    reports/rustrx-app-settings-sorting.md): Notifications, Chat view,
    Room / Channel list, General appearance & behaviour, Storage &
    bandwidth, each in his order. Planted-bug: one control in the wrong
    section, two swapped, or a section moved."""
    t = code(ROOT / "qml/pages/settings/AppTab.qml")
    got, section = {}, None
    for m in re.finditer(r'SectionHeader \{ text: qsTrId\("([^"]+)"\) \}|objectName: "([^"]+)"', t):
        if m.group(1):
            section = m.group(1)
            got[section] = []
        else:
            got[section].append(m.group(2))
    want = {
        # ringtone and message-sound: 0.9.3 (D2), placed for the author's yes
        "rustrx-se-notifications": ["closed-mode", "push-pause", "notify-reply", "notify-reactions", "notify-emoji",
                                    "notify-joins", "ringtone", "message-sound", "background-line"],
        "rustrx-se-chat-view": ["avatar-corners", "chat-text-size", "formatted-messages", "typing-above-input",
                                "read-markers", "hide-changes", "hide-joins", "hide-invites", "hide-knocks",
                                "hide-profiles", "hide-room", "chat-effects", "gif-autoplay", "gif-loop",
                                "media-autoload", "twemoji", "double-tap-react", "emoji-replace", "send-markdown",
                                "send-key", "menu-order"],
        "rustrx-se-room-list": ["preview-lines", "highlight-favs", "separate-lists", "separate-favs",
                                "separate-spaces", "hidden-lists", "inbox-mentions", "merged-view", "colour-accounts"],
        "rustrx-se-general": ["reopen-last", "portrait-only", "force-call-ui", "pause-music", "monochrome"],
        "rustrx-se-storage-bandwidth": ["downscale", "video-tier", "auto-save", "search-index", "clear-media"],
    }
    assert list(got) == list(want)
    assert got == want
    # the old titles are gone from the tab and the translations
    ts = read("translations/harbour-rustrx.ts")
    for old in ("rustrx-se-appearance", "rustrx-se-behaviour", '"rustrx-se-storage"'):
        assert old not in t and old not in ts, old
    assert "<source>General appearance &amp; behaviour</source>" in ts
    assert "<source>Storage &amp; bandwidth</source>" in ts


def test_a_message_refused_for_unsigned_devices_offers_block():
    """The author, 12-08: a send refused because someone verified has a
    device they did not verify offers to block those devices in its menu,
    after a remorse, with the person page's set_device_blocked; one's own
    devices are left out (the core refuses them). Planted-bugs: Block
    without the remorse, the own devices offered, the item not counted
    in the menu's room, or the role missing in the model."""
    d = code(ROOT / "qml/components/MessageDelegate.qml")
    b = d[d.index("readonly property var blockable"):d.index("readonly property bool uploading")]
    assert "model.send_error_devices" in b and "all[i].user_id !== model.sender" in b
    assert 'msg.remorseAction(qsTrId("rustrx-re-block-devices", devices.length)' in b
    assert b.index("msg.remorseAction") < b.index('cmd: "set_device_blocked"')
    assert "blocked: true" in b and "room_id: room" in b
    at = d.index('qsTrId("rustrx-me-block-unverified-devices"')
    item = d[d.rindex("MenuItem {", 0, at):]
    item = item[:item.index("}") + 1]
    assert "visible: msg.blockable.length > 0" in item and "onClicked: msg.blockDevices()" in item
    assert "+ (blockable.length ? 1 : 0)" in d
    assert '"send_error_devices"' in code(ROOT / "src/TimelineModel.cpp")
    assert 'qsTrId("rustrx-la-not-sent-unsigned-device3")' in d


def test_send_anyway_and_own_devices():
    """#11 (kempertom), the author's decision 2026-12-26: a send refused
    for unverified devices can go anyway by the user's explicit choice,
    one's own devices included, after a remorse, with the core's
    send_anyway; refused only for one's own sessions, the text says so and
    the menu opens the own devices instead of "their page". Planted-bugs:
    Send anyway without the remorse; the own devices left out of it; the
    item not counted in the menu's room; the core giving Verified or Unset
    instead of Ignored (core test send_anyway_ignores); the held messages
    not sent again."""
    d = code(ROOT / "qml/components/MessageDelegate.qml")
    f = d[d.index("readonly property var refusedDevices"):d.index("function blockDevices()")]
    assert "model.send_error_devices" in f and "user_id !== model.sender" in f
    assert 'msg.remorseAction(qsTrId("rustrx-re-send-anyway")' in f
    assert f.index("msg.remorseAction") < f.index('cmd: "send_anyway"')
    at = d.index('qsTrId("rustrx-me-send-anyway")')
    item = d[d.rindex("MenuItem {", 0, at):]
    item = item[:item.index("}") + 1]
    assert "visible: msg.refusedDevices.length > 0" in item and "onClicked: msg.sendAnyway()" in item
    assert "+ (refusedDevices.length && !rustrx.restrictedMode ? 1 : 0)" in d
    assert "visible: msg.refusedFor.length > 0 && !msg.ownDevicesOnly" in d
    assert 'qsTrId("rustrx-la-not-sent-own-device")' in d and "pages/settings/DevicesPage.qml" in d
    c = code(ROOT / "core/src/core/trust.rs")
    fn = c[c.index("async fn send_anyway"):c.index("async fn verified_users_task")]
    assert "set_local_trust(send_anyway_trust())" in fn and "is_blacklisted()" in fn
    assert "QueueWedgeError::InsecureDevices" in fn and "send_handle.unwedge()" in fn
    assert '"send_anyway"' in code(ROOT / "core/src/protocol.rs")



def test_logout_closes_the_accounts_notifications():
    """mo's logout test 2026-12-29: four accounts logged out, their lines
    stayed up, and a tap on one showed the empty login page of its slot.
    A logout here (not a session the server ended, whose login page asks
    again) closes every line of the account, also an earlier process's,
    drops its entries from notified.json, and a late tap opens Rustrx as it
    is. Planted-bugs: the expired session's lines closed too; only this
    process's lines closed; another account's lines closed (prefix "1/"
    against "11/"); the stand-in's own line closed for account 0; the tap
    still showing the slot."""
    c = code(ROOT / "src/Rustrx.cpp")
    lo = c[c.index('type == QLatin1String("logged_out")'):]
    lo = lo[:lo.index("refreshMerged();")]
    assert 'a->signedOff = a->logoutReason != QLatin1String("session_expired");' in lo
    assert "m_posted.accountGone(a->key);" in lo and "emit accountLoggedOut(a->key);" in lo
    assert "a->signedOff = false;" in c[c.index('type == QLatin1String("logged_in")'):]
    o = c[c.index("void Rustrx::openAccountRoom"):]
    o = o[:o.index("\n}\n")]
    assert "if (!a || a->signedOff)" in o and o.index("return;") < o.index("requestShow(key)")
    g = code(ROOT / "src/NotifyGate.h")
    assert "void accountGone(int account) const { dropAccounts([account](int key) { return key == account; }); }" in g
    assert "return !keys.contains(key);" in g
    drop = g[g.index("void dropAccounts(Drop drop) const"):g.index("QJsonObject read() const")]
    assert "k.section(QLatin1Char('/'), 0, 0).toInt(&ok)" in drop and "if (ok && drop(key))" in drop
    assert '"rooms"' in drop and '"rings"' in drop
    # the entries of accounts gone from the phone go at the start, after the folders
    start = c[c.index('"accounts: folder"'):]
    assert start.index("startAccount(key, more.filePath") < start.index("m_posted.keepAccounts(QList<int>() << 0 << keys);")
    s = code(ROOT / "qml/Service.qml")
    assert "onAccountLoggedOut: service.closeAccount(account)" in s
    f = s[s.index("function closeAccount(account)"):s.index("function closeNotification(account, roomId)")]
    assert 'var p = account + "/"' in f
    for call in ("closeNotification(account", "closeMissed(account", "closeJoins(account", "closeVerification(",
                 "closeKnocks(account)", "stopRinging(", "standInNote.notifications()", "accountOfLine(all[i].remoteActions) === account"):
        assert call in f, call
    assert "return Number(args[0])" in f and "return 0" in f and "return -1" in f
    assert '"open"' not in f[f.index("oldMethods"):]
    # lines left by an earlier Rustrx for an account gone from the phone
    old = s[s.index("function takeOverOld()"):s.index("function ringOf(actions)")]
    assert "here[rustrx.accounts[a].key] = true" in old
    assert "if (whose >= 0 && !here[whose])" in old and old.index("!here[whose]") < old.index("keepMissed(")


def test_classic_push_wake_keeps_what_its_sync_brings():
    """Tine's lost messages (0.9.6.3): on a classic sync account a push
    takes one real sync in the woken process (push.rs sync_once), which
    moves the account's position on. Without the event cache there, that
    batch never reached the rooms, and the app, syncing on from the new
    position, never showed it. The woken process keeps the cache off only
    on sliding accounts. Planted-bugs: the builder back on
    `!push::push_wake()`; the rule giving the woken classic process no cache
    (core test a_classic_push_wake_keeps_its_sync_in_the_event_cache)."""
    s = code(ROOT / "core/src/core/session.rs")
    assert ".with_event_cache(push_event_cache(push::push_wake(), known))" in s
    assert ".with_event_cache(!push::push_wake())" not in s
    rule = s[s.index("fn push_event_cache("):]
    rule = rule[:rule.index("\n}\n")]
    assert "!push_wake || known == Some(false)" in rule
    assert "client.sync_once(settings)" in code(ROOT / "core/src/core/push.rs")

# --- 0.9.4: the fresh-user click-through's bugs ---

def test_a_verification_reaches_every_account_and_survives_a_switch():
    """0.9.4 F28: a request to an account not shown was dropped (handleEvent
    returned for every other account first) and a switch cancelled the flow
    (the page's Deactivating). Two accounts on this phone share the flow's
    id, so every follower filters by account too. Planted-bugs: the
    verification events back after `if (a != m_cur) return;`; the page's
    handlers without the account check; the page cancelling on a switch;
    the notification's tap without its account."""
    cpp = code(ROOT / "src/Rustrx.cpp")
    ev = cpp[cpp.index("void Rustrx::handleEvent("):]
    gate = ev.index("if (a != m_cur)\n        return;")
    for t in ("verification", "sas", "qr_verification"):
        at = ev.index('type == QLatin1String("%s")' % t)
        assert at < gate, t
    page = code(ROOT / "qml/pages/VerificationPage.qml")
    for h in ("onVerification", "onQrVerification", "onSas"):
        assert re.search(h + r": if \(data\.account === page\.account\)", page), h
    assert "rustrx.command(" not in page and "rustrx.commandTo(account, c)" in page
    leave = page[page.index("status === PageStatus.Deactivating"):]
    leave = leave[:leave.index("}")]
    assert "if (app.switchingAccount) app.parkVerification(account, flowId)" in leave
    app = code(ROOT / "qml/harbour-rustrx.qml")
    assert 'function verifyKey(account, flowId) { return account + "/" + flowId }' in app
    assert "app.resumeVerifications()" in app
    assert 'data.self_verification && data.account === rustrx.accountKey' in app
    svc = code(ROOT / "qml/Service.qml")
    assert 'service.action("default", "openAccountVerification", [ String(account), flowId ])' in svc
    assert "requestShow(key);\n    emit verificationRequested(flowId, key);" in cpp
    for f in ("qml/pages/UserPage.qml", "qml/pages/QrScanPage.qml"):
        assert "data.account ===" in code(ROOT / f), f


def test_add_to_space_offers_the_spaces_own_accounts_rooms():
    """0.9.4 F37: in the merged view rustrx.spaces holds every account's
    spaces; Add an existing room offered another account's. Planted-bug:
    the account filter dropped."""
    p = code(ROOT / "qml/pages/AddToSpacePage.qml")
    c = p[p.index("property var candidates"):]
    assert 'typeof r.account === "number" && r.account !== rustrx.accountKey) continue' in c


def test_a_browser_login_brings_the_app_back():
    """0.9.4 F2: after a browser login or sign-up the browser stayed in
    front on the loopback page. Planted-bugs: the flag not set for the
    account service's login, or its end not raising the window."""
    cpp = code(ROOT / "src/Rustrx.cpp")
    for f in ("void Rustrx::loginOauth(", "void Rustrx::loginSso("):
        body = cpp[cpp.index(f):]
        body = body[:body.index("\n}\n")]
        assert "m_cur->browserLogin = true;" in body, f
    acc = cpp[cpp.index("void Rustrx::handleAccountEvent("):]
    assert acc.count("browserLoginEnded(a") >= 2
    end = cpp[cpp.index("void Rustrx::browserLoginEnded("):]
    end = end[:end.index("\n}\n")]
    assert "a->browserLogin = false;" in end and "emit activateRequested();" in end
    assert end.index("standIn()") < end.index("emit activateRequested();")
    # not for a login given up here or one that timed out (planted-bug: raise
    # on every login error)
    assert 'why.startsWith(QLatin1String("login cancelled"))' in acc
    assert 'why.startsWith(QLatin1String("no login from the browser within"))' in acc
    assert "if (!raise)\n        return;" in end


def test_login_refusals_and_the_done_page():
    """0.9.4 C1-C3: a refused password in the UI's words with the keyboard
    closed, the browser's last page in the UI's words for every browser
    login, and a Cancel on the account service's page shown as nothing.
    Planted-bugs: the done page left out of one browser login, the cancel
    turned into "login cancelled" (no raise from the browser), or the
    keyboard left open."""
    app = code(ROOT / "qml/harbour-rustrx.qml")
    f = app[app.index("function loginErrorText("):app.index("function friendlyError(")]
    assert 'd.reason === "wrong_password") return qsTrId("rustrx-la-login-wrong-password")' in f
    assert 'd.reason === "browser_cancelled") return ""' in f
    assert 'return qsTrId("rustrx-la-login-done-page")' in f
    login = code(ROOT / "qml/pages/LoginPage.qml")
    reg = code(ROOT / "qml/pages/RegisterPage.qml")
    calls = re.findall(r"rustrx\.login(?:Oauth|Sso)\([^\n]*\)", login + reg)
    assert len(calls) == 3 and all(c.endswith(", app.loginDonePage())") for c in calls), calls
    err = login[login.index("onLoginError:"):login.index("onBrowserUrl:")]
    hide = err[err.index('detail.reason === "wrong_password"'):]
    assert "passwordField.focus = false" in hide and "Qt.inputMethod.hide()" in hide
    assert "passwordField.text" not in err, "the password stays to be corrected"
    cpp = code(ROOT / "src/Rustrx.cpp")
    for f in ("void Rustrx::loginOauth(", "void Rustrx::loginSso("):
        body = cpp[cpp.index(f):]
        body = body[:body.index("\n}\n")]
        assert '{"done_page", donePage}' in body, f
    rust = code(ROOT / "core/src/core/session.rs")
    assert rust.count(".response(done_page_response(done_page.as_deref()))") == 2
    assert "super::checks::cancelled_in_browser(&e)" in rust
    assert "super::checks::wrong_password(e.client_api_error_kind())" in rust


def test_login_page_notes_are_footnotes():
    """0.9.4 E1 (D3): the login page's hints were hand-made labels in
    secondaryColor; they are Note footnotes now, one look for notes. Only
    the sign-on link stays apart (an address, WrapAnywhere). Planted-bug:
    one hint back as a hand-made label."""
    login = code(ROOT / "qml/pages/LoginPage.qml")
    assert login.count("color: Theme.secondaryColor") == 1
    assert "text: page.ssoUrl" in login[login.index("color: Theme.secondaryColor"):][:200]
    for tid in ("oauth-note", "password-note", "share-log-hint", "sso-note", "create-account-any", "qr-note"):
        before = login[:login.index('qsTrId("rustrx-la-%s")' % tid)]
        assert before.rstrip().rsplit("Note {", 1)[1].count("{") == 0, tid
        assert 'kind: "footnote"' in before[before.rindex("Note {"):], tid


def test_sign_up_button_keeps_the_margins():
    """0.9.4 D1 (F3) and L3: a long server name ran the sign-up and the
    "Log in at" buttons edge to edge; the name is shortened in its middle
    to the room the sentence leaves (ButtonNameFit). Planted-bugs: a
    button's text with the whole name again, or the fit measuring the
    whole sentence with the name."""
    for page, tid, fit, name in (("RegisterPage", "rustrx-bt-register-oauth", "nameFit", "page.server.name"),
                                 ("LoginPage", "rustrx-bt-oauth", "oauthFit", "server.name")):
        p = code(ROOT / ("qml/pages/%s.qml" % page))
        assert 'qsTrId("%s").arg(%s.elidedText)' % (tid, fit) in p, page
        block = p[p.index("id: %s" % fit):]
        block = block[:block.index("}")]
        assert "name: %s" % name in block, page
        assert 'sentence: qsTrId("%s").arg("")' % tid in block, page
        assert "room: page.width - 2 * Theme.horizontalPageMargin" in block, page
    c = code(ROOT / "qml/components/ButtonNameFit.qml")
    assert "elide: Text.ElideMiddle" in c and "text: name" in c
    assert "elideWidth: room - 2 * Theme.paddingMedium - sentenceFit.advanceWidth" in c


def test_sign_up_follows_the_typed_server():
    """0.9.4 F1: after "Other" the button kept naming the server probed
    before until Enter. Planted-bugs: Other without forget(), or the
    field without its probe on leaving or after typing."""
    p = code(ROOT / "qml/pages/RegisterPage.qml")
    chosen = p[p.index("onChosen:"):]
    chosen = chosen[:chosen.index("TextField")]
    assert "page.forget()" in chosen
    field = p[p.index("id: otherField"):]
    field = field[:field.index("DetailItem")]
    assert "page.forget()" in field and "probeLater.restart()" in field
    assert "onActiveFocusChanged: if (!activeFocus" in field and "page.probe()" in field
    assert "running: (page.probing.length > 0 && !page.server.probed" in p


def test_a_new_chats_title_follows_its_name():
    """0.9.4 F27: a new chat's title stayed the person's ID until reopened.
    Planted-bug: RoomPage without its name from roomInfo."""
    room = code(ROOT / "qml/pages/RoomPage.qml")
    assert "onRoomInfoChanged: if (roomInfo && roomInfo.name && roomInfo.name !== roomName) roomName = roomInfo.name" in room
    assert room.count("onCountChanged: page.roomInfo = rustrx.roomInfo(page.roomId)") == 2


def test_the_join_page_follows_an_answered_request():
    """0.9.4 F21: the join page kept "Withdraw request" after the room let
    the user in. Planted-bug: JoinPage without answered() on the list's
    changes."""
    join = code(ROOT / "qml/pages/JoinPage.qml")
    assert "onDataChanged: page.answered()" in join and "onCountChanged: page.answered()" in join
    ans = join[join.index("function answered()"):]
    ans = ans[:ans.index("\n    }\n")]
    assert '"invited"' in ans and "look()" in ans


def test_the_join_page_opens_a_room_one_was_let_into():
    """0.9.4 C5: after a request to join was answered, the join page says
    "You are invited" but showed no Open: the Join button stayed hidden for
    a room whose rule is knock (or invite). Planted-bug: keep the rule's
    exclusion for an invited or joined state."""
    join = code(ROOT / "qml/pages/JoinPage.qml")
    btn = join[join.index("id: joinButton"):]
    wanted = btn[:btn.index("visible: wanted")]
    assert '(page.state_ === "joined" || page.state_ === "invited" || (page.rule !== "knock" && page.rule !== "invite"))' in wanted
    assert 'page.state_ !== "knocked"' in wanted and "!page.asked" in wanted


def test_the_join_page_looks_up_a_typed_address():
    """0.9.4 D11 (F22): a full address is looked up once typing stops,
    as the login page probes its server; Enter and a tapped result do it
    at once, never twice. Planted-bugs: no timer for an address; look()
    without stopping it (take() and Enter would look twice, the late one
    dropping the link's servers); a lookup for "#room:ma" half typed."""
    join = code(ROOT / "qml/pages/JoinPage.qml")
    assert "id: lookLater" in join and "interval: Tunables.typingDebounceMs" in join
    look = join[join.index("function look()"):]
    assert look[:look.index("\n    }\n")].split("\n")[1].strip() == "lookLater.stop()"
    changed = join[join.index("onTextChanged:", join.index("id: addressField")):]
    changed = changed[:changed.index("searchLater.restart()")]
    assert "lookLater.restart()" in changed and "lookLater.stop()" in changed
    lookable = join[join.index("function lookable(t)"):].split("\n")[0]
    assert 'indexOf(".") > 0' in lookable
    # room version 12 ids, no server part: an address too, looked up at once
    assert "isBareRoomId(t) ||" in lookable
    assert "/^![A-Za-z0-9_-]{43}$/" in join


def test_no_directory_switch_in_a_direct_chat():
    """0.9.4 D18 (F30): "Listed in the room directory" is hidden in a
    direct chat, unless the chat is listed (so it can be taken off).
    Planted-bug: show it in every direct chat, or hide it from a listed
    one."""
    info = code(ROOT / "qml/pages/RoomInfoPage.qml")
    sw = info[:info.index('qsTrId("rustrx-la-directory")')]
    sw = sw[sw.rindex("TextSwitch {"):]
    assert "(!info.is_dm || page.settings.directory_public === true)" in sw


def test_the_invite_dialog_guesses_an_id_on_the_own_server():
    """0.9.4 D10 (F9): a bare name is offered as @name:<own server>, a
    guess, so looked up first (check: true) like a typed ID. Planted-bug:
    invite the guess through invite(), which marks it picked (no check)."""
    info = code(ROOT / "qml/pages/RoomInfoPage.qml")
    assert "Servers.idOnOwnServer(term, rustrx.userId)" in info
    guess = info[info.index("function inviteGuess()"):]
    guess = guess[:guess.index("\n            }\n")]
    assert "picked = false" in guess and "accept()" in guess
    assert "modelData.guess ? dialog.inviteGuess() : dialog.invite(modelData.user_id)" in info
    assert "!seen[guess] && guess !== rustrx.userId && !inRoom(guess)" in info


def test_an_account_with_invitations_has_its_dot():
    """0.9.4 D19 (F25): the account list marks an account with invitations
    by the account button's dot; accounts() carries the count and changes
    with it. Planted-bug: no "invites" in accounts(), or no accountsChanged
    when only the invitations change (a stale dot)."""
    cpp = code(ROOT / "src/Rustrx.cpp")
    assert '{ "invites", a->lists->invitations() }' in cpp
    inbox = cpp[cpp.index("&RoomLists::inboxChanged, this"):]
    inbox = inbox[:inbox.index("});")]
    assert "a->invites = a->lists->invitations();" in inbox and "emit accountsChanged();" in inbox
    main = code(ROOT / "qml/pages/MainPage.qml")
    assert "visible: modelData.invites > 0" in main
    # the account button's dot lights for another account's invitations too
    assert "visible: (rustrx.otherUnread > 0 || page.otherInvites) && !rustrx.mergedView" in main
    other = main[main.index("readonly property bool otherInvites"):]
    other = other[:other.index("\n    }\n")]
    assert "!all[i].shown && all[i].logged_in && all[i].invites > 0" in other


def test_the_tone_list_only_for_a_chosen_tone():
    """0.9.4 L1: Sailfish.Ambience's ToneModel opens a database the sandbox
    refuses ("QSqlError ... out of memory", twice per room opened: the
    attached room info page has two ToneButtons). Made only for a chosen
    tone. Planted-bug: the model made in Component.onCompleted again."""
    t = code(ROOT / "qml/components/ToneButton.qml")
    assert t.count("ToneModel {}") == 1
    load = t[t.index("function loadTones()"):]
    load = load[:load.index("\n    }\n")]
    assert "ToneModel {}" in load
    assert "Component.onCompleted: if (usableFile) loadTones()" in t


def test_the_persons_page_follows_a_removal_or_ban():
    """0.9.4 F19: the person's page kept Remove and Ban after the ban.
    Planted-bugs: moderate() answering before the member's new state;
    UserPage not asking the shared rooms again."""
    rs = code(ROOT / "core/src/core/rooms.rs")
    mod = rs[rs.index("pub(crate) async fn moderate("):]
    mod = mod[:mod.index("\n    }\n")]
    assert mod.index("MembershipState::Ban") < mod.index("self.user_info(")
    assert "MODERATE_SETTLE" in mod
    user = code(ROOT / "qml/pages/UserPage.qml")
    assert "page.moderated = true" in user and 'cmd: "shared_rooms", user_id: page.userId' in user


# The classic call's player plays in the media role, so the volume keys set
# its volume, and carries a mark that CallRoute and the policy rule know it
# by. Planted-bug: the player back on "phone" or with a volume of its own
# (the keys never reach it); the mark renamed in one place only (the call
# stays on the policy's sink, or leaves the aliencall group).
def test_call_player_in_media_role_with_mark():
    voip = read("src/Voip.cpp")
    player = re.search(r'QStringLiteral\("pulsesink [^"]*?stream-properties=\\"props,([^\\]*)\\""\)', voip)
    assert player, "the far end's pulsesink not found"
    assert "volume=" not in player.group(0)
    props = dict(p.split("=(string)") for p in player.group(1).split(","))
    assert props.get("media.role") == "x-maemo"
    mark = re.search(r'kCallMark = "([^"]+)"', read("src/CallRoutePlan.h")).group(1)
    assert props.get(mark) == "far"
    rule = read("rpm/harbour-rustrx-xpolicy.conf")
    assert f'property        = {mark}@equals:"far"\ngroup           = aliencall' in rule
    assert 'property        = media.role@equals:"phone"\ngroup           = aliencall' in rule


QT_MULTIMEDIA_SOUND = re.compile(r"\b(SoundEffect|Audio|MediaPlayer|Video)\s*\{")


def test_no_qt_multimedia_sound_on_the_call_path():
    """The app's first Qt Multimedia sound object (a SoundEffect, Audio,
    MediaPlayer or Video, made even if never played) puts every stream of
    the app, the calls' too, in the audio policy's "player" group until it
    quits, where an alarm or a ringtone mutes the far end (src/CallTone.h,
    docs/CALLS.md). The main window, the service and the call pages make
    none: the ringback is a CallTone.

    Planted-bug: the ringback as a SoundEffect again."""
    call_files = [ROOT / "qml/harbour-rustrx.qml", ROOT / "qml/Service.qml"]
    call_files += [p for p in QML if re.search(r"Call|Voip", p.name)]
    found = [f"{p.relative_to(ROOT)}: {m.group(1)}" for p in call_files
             for m in QT_MULTIMEDIA_SOUND.finditer(code(p))]
    assert not found, found
    assert re.search(r"\bCallTone\s*\{", code(ROOT / "qml/harbour-rustrx.qml"))


def test_notifications_name_their_account_with_several():
    """With more than one account logged in, every notification of an
    account names it in its title, "<title> · <account>" (0.9.4 F36, the
    author's D16: lipstick shows no subtitle, so not subText); the title
    alone with one account (loggedInLabel is "" then).
    Planted-bug: titled() without the loggedInLabel check (" · " always).
    Planted-bug: one notification kind without its titled() line."""
    s = code(ROOT / "qml/Service.qml")
    fn = s[s.index("function titled("):s.index("function senderIcon(")]
    assert "var label = loggedInLabel(account)" in fn
    assert 'return label.length ? title + " \\u00b7 " + label : title' in fn
    assert "subText" not in s
    for f, acc in (("function notify(", "account"), ("function notifyInvite(", "account"),
                   ("function ringCall(", "account"), ("function notifyMissed(", "account"),
                   ("function notifyPush(", "account"), ("function notifyJoin(", "account"),
                   ("function notifyLogPosted(", "account"), ("function notifyKnock(", "account"),
                   ("function notifyVerification(", "data.account"), ("function notifyReplyFailed(", "account")):
        body = s[s.index(f):]
        body = body[:body.index("publish")]
        assert "n.summary = titled(n.summary, %s)" % acc in body, f
        assert body.index("titled(") < body.index("n.previewSummary"), f


def test_a_quiet_push_line_is_alerted_before_the_process_leaves():
    """A push-woken process that leaves while a fetch still waits (30 s
    after the last push, 2 minutes at the most) posts its quiet lines once
    more with their alert (0.9.4 B5: late, never lost).
    Planted-bug: the leave without alertProvisional.
    Planted-bug: alertProvisional without the preview (no banner)."""
    m = code(ROOT / "src/main.cpp")
    leave = m[m.index("const auto leave = [&rustrx, &service, ringing]()"):]
    leave = leave[:leave.index("};")]
    assert leave.index('invokeMethod(service.data(), "alertProvisional")') < leave.index("rustrx.leaveWithin(")
    s = code(ROOT / "qml/Service.qml")
    fn = s[s.index("function alertProvisional("):s.index("function retractPush(")]
    assert "var n = roomNote(account, roomId)" in fn and "n.previewBody = n.body" in fn
    assert "publishRoom(n, account, roomId, early.eventId)" in fn


def test_streams_in_aliencall_and_media_stays_media():
    """Qt Multimedia's own set keeps its class "player": with the class
    override (0.9.4 and 0.9.5) a voice message was a VoIP call to the
    policy, and the volume keys could not reach it (dopi04, 2026-12-20).
    Service.qml registers an aliencall set it never acquires (an acquired
    one is the VoIP call); it holds the app's group until Qt's set plays.
    Planted-bug: the set acquired (enabled: true).
    Planted-bug: another class.
    Planted-bug: the class override back in main.cpp."""
    s = code(ROOT / "qml/Service.qml")
    assert "import Nemo.Policy 1.0" in s
    perm = s[s.index("Permissions {"):]
    perm = perm[:perm.index("}\n") + 1]
    assert "enabled: false" in perm and 'applicationClass: "aliencall"' in perm
    assert "Resource.AudioPlayback" in perm
    # before anything else in Service.qml makes a resource set
    assert s.index("Permissions {") < s.index("Settings { id: cfg }")
    m = code(ROOT / "src/main.cpp")
    assert "NEMO_RESOURCE_CLASS_OVERRIDE" not in m and "kEnvResourceClass" not in m
    assert m.index("serviceComponent.create()") < m.index("SailfishApp::createView()")


# --- restricted mode (0.9.7, MSC4153) ---

def test_restricted_mode_is_handed_in_before_any_core_starts():
    """The key strategy and the decryption are fixed when a client is
    built, and rustrx_start restores at once: the flag goes in before the
    first core, in the constructor every process runs (app, stand-in, push
    wake). Planted-bug: rustrx_set_restricted after startAccount(0, ...)."""
    r = code(ROOT / "src/Rustrx.cpp")
    assert r.index("rustrx_set_restricted(restrictedMode() ? 1 : 0);") < r.index("m_cur = startAccount(0, dataDir)")
    s = code(ROOT / "core/src/core/session.rs")
    build = s[s.index("pub(crate) async fn build_client_with("):s.index("pub(crate) fn save_session(")]
    assert "let restricted = crate::restricted();" in build
    assert "room_key_strategy(restricted)" in build and "decryption_settings(restricted)" in build


def test_restricted_default_reaches_new_installs_only_and_never_locks_out():
    """The author's decision (2027-01-02, the forum poll tied; his vote):
    restricted mode is on for new installs. An install that already has a
    login when the first value is written keeps it off (main.cpp), so no
    existing user is switched over; a phone without a working Sailfish
    Secrets never starts restricted (the default is turned off at start,
    the debug log follows at once); and the switch stays usable while the
    mode is on, so it can always be turned off. Planted-bugs: the default
    for existing logins; the fallback missing or after the first core; the
    switch disabled while on."""
    assert "static const bool kRestrictedModeDefault = true;" in read("src/Keys.h")
    m = code(ROOT / "src/main.cpp")
    assert "Handover::sessionOnDisk(dataDir) ? false : Keys::kRestrictedModeDefault" in m
    assert 'privateSettings.setOnce(QStringLiteral("restrictedMode"), restricted);' in m
    r = code(ROOT / "src/Rustrx.cpp")
    fb = r.index("if (restrictedMode() && !m_haveKey) {")
    assert r.index("handStoreKeyOn();") < fb < r.index("rustrx_set_restricted(restrictedMode() ? 1 : 0);")
    block = r[fb:r.index("rustrx_set_restricted(restrictedMode() ? 1 : 0);")]
    assert 'store->setValue(QStringLiteral("restrictedMode"), false);' in block and "DebugLog::setEnabled(debugLog());" in block
    q = code(ROOT / "qml/pages/settings/PrivacyTab.qml")
    assert "enabled: rustrx.restrictedAvailable || rustrx.restrictedMode" in q


def test_restricted_mode_lives_in_rustrx_s_own_file():
    """Another app can write dconf, so the switch is a PrivateSettings key,
    its default the one constant in Keys.h, and its first value is written
    once at start (an install from before keeps it off when the default
    changes). Planted-bug: the alias on the dconf group (look.restrictedMode).
    Planted-bug: main.cpp without setOnce."""
    s = read("qml/components/Settings.qml")
    assert "property alias restrictedMode: own.restrictedMode" in s
    dconf = s[s.index("property QtObject dconfGroup"):]
    assert "restrictedMode" not in dconf
    assert '{ "restrictedMode", Keys::kRestrictedModeDefault }' in read("src/PrivateSettings.cpp")
    assert len(re.findall(r"kRestrictedModeDefault\s*=", read("src/Keys.h"))) == 1
    m = code(ROOT / "src/main.cpp")
    assert 'privateSettings.setOnce(QStringLiteral("restrictedMode"), restricted)' in m
    assert "Handover::sessionOnDisk(dataDir) ? false : Keys::kRestrictedModeDefault" in m


def test_restricted_mode_rebuilds_every_core():
    """A change reaches every account's core, which builds its client anew
    with the event cache emptied. Planted-bug: the command to the shown
    account only (command instead of commandTo in the loop). Planted-bug:
    no clear_all_rooms (relaxed copies of refused messages stay shown)."""
    r = code(ROOT / "src/Rustrx.cpp")
    fn = r[r.index("void Rustrx::applyRestricted()"):]
    fn = fn[:fn.index("\n}\n")]
    assert "rustrx_set_restricted(on ? 1 : 0)" in fn
    assert 'for (Account *a : m_accounts)\n        commandTo(a->key, { { "cmd", "set_restricted_mode" }, { "on", on } });' in fn
    assert "if (on && !restrictedAvailable())" in fn
    s = code(ROOT / "core/src/core/session.rs")
    fn = s[s.index("pub(crate) async fn set_restricted_mode("):s.index("pub(crate) async fn logout(")]
    assert 'self.store_state() != "encrypted"' in fn
    assert fn.index("take_login()") < fn.index("clear_all_rooms()") < fn.index("self.restore().await")


def test_restricted_mode_is_held_in_the_core():
    """The menus only hide what restricted mode forbids; any caller of the
    command protocol meets the core's refusal. Planted-bug: send_anyway
    without refuse_in_restricted_mode. Planted-bug: url_preview takes the
    UI's mode as it is. Planted-bug: the identity hold only in the QML."""
    t = code(ROOT / "core/src/core/trust.rs")
    fn = t[t.index("pub(crate) async fn send_anyway("):]
    fn = fn[:fn.index("let client =")]
    assert 'refuse_in_restricted_mode("send anyway")?;' in fn
    c = code(ROOT / "core/src/core/call.rs")
    fn = c[c.index("pub(crate) async fn call_start("):]
    assert fn.index("refuse_in_restricted_mode(") < fn.index("self.call_end().await")
    lp = code(ROOT / "core/src/core/link_preview.rs")
    assert "effective_mode(PreviewMode::parse(mode)" in lp and "crate::restricted())" in lp
    a = code(ROOT / "core/src/core/auto_save.rs")
    assert "if !saved(&cfg, choice, received, crate::restricted())" in a
    h = code(ROOT / "core/src/core/commands.rs")
    fn = h[h.index("pub(crate) async fn handle("):]
    assert fn.index("self.refuse_held_send(room).await?") < fn.index("match command {")
    for name in ("SendText", "SendFile", "Edit", "React", "RetrySend", "PollStart"):
        assert re.search(r"\b%s \{ room_id, \.\. \}" % name, h[h.index("fn message_room("):]), name
    assert "self.refuse_held_send(room_id).await?" in code(ROOT / "core/src/core/timeline.rs")


def test_every_forced_setting_says_so():
    """Each setting restricted mode overrides stays visible, greyed out,
    with "Not available in restricted mode." (the author, 12-29), and
    keeps the chosen value for relaxed mode. Planted-bug: the auto-save
    switch without its line. Planted-bug: the debug log switch still on."""
    line = 'qsTrId("rustrx-la-not-in-restricted")'
    for rel, key in (("qml/pages/settings/AppTab.qml", 'objectName: "auto-save"'),
                     ("qml/pages/settings/AccountTab.qml", 'objectName: "debug-log"'),
                     ("qml/pages/settings/PrivacyTab.qml", 'objectName: "metadata-level"'),
                     ("qml/pages/PrototypeNotice.qml", 'text: qsTrId("rustrx-la-prototype-keep-log")'),
                     ("qml/pages/RoomInfoPage.qml", "id: autoSaveBox")):
        s = read(rel)
        item = s[s.index(key):]
        item = item[:item.index("\n        }\n") if "\n        }\n" in item else len(item)]
        assert "enabled: " in item and "!rustrx.restrictedMode" in item, rel
        assert line in item, rel
    s = read("qml/pages/settings/PrivacyTab.qml")
    box = s[s.index('objectName: "link-previews"'):s.index('objectName: "metadata-level"')]
    assert 'rustrx.restrictedMode && value === "everywhere"' in box and line in box
    r = code(ROOT / "src/Rustrx.cpp")
    assert "return !restrictedMode() && debugLogKept();" in r
    assert "if (m_restricted)\n        return 2;" in code(ROOT / "src/Media.cpp")


def test_restricted_refusals_say_why():
    """A message refused because this phone is unverified says so and
    offers Verify this phone; a message refused for its sender's device
    names the cause; Send anyway is not offered. Planted-bug: the menu item
    without its count in menuRoom. Planted-bug: the unsigned-device line
    after the plain "Waiting for the key" one (never shown)."""
    d = read("qml/components/MessageDelegate.qml")
    assert 'readonly property bool unverifiedPhone: failed && model.send_error === "unverified_phone"' in d
    assert "+ (unverifiedPhone ? 1 : 0)" in d
    item = d[d.index("visible: msg.unverifiedPhone"):]
    assert "app.verifyThisPhone()" in item[:item.index("}")]
    assert "visible: msg.refusedDevices.length > 0 && !rustrx.restrictedMode" in d
    i = d.index('model.utd_cause === "unsigned_device"')
    assert i < d.index('if (msgType === "utd") return qsTrId("rustrx-la-utd")')
    assert '"utd_cause"' in read("src/TimelineModel.cpp")
    assert 'put(o, "utd_cause", cause)' in read("core/src/serialize.rs")


def test_an_unreadable_message_shows_a_line():
    """A message the SDK could not parse was serialized as "unknown" with
    no text, an empty row (a Beeper bridge's file without its checksum,
    12-29). The core reads such a file leniently and marks it; anything
    else is "unreadable" with a line. Planted-bug: the line without its
    `unreadable` check (every unknown kind would say it). Planted-bug: the
    roles missing in TimelineModel (QML reads undefined)."""
    s = code(ROOT / "core/src/serialize.rs")
    assert 'put(&mut o, "integrity_unchecked", true);' in s and 'None => put(&mut o, "unreadable", true),' in s
    d = read("qml/components/MessageDelegate.qml")
    assert 'if (msgType === "unknown" && model.unreadable === true) return qsTrId("rustrx-la-unreadable")' in d
    assert "visible: model.integrity_unchecked === true" in d
    m = read("src/TimelineModel.cpp")
    assert '"integrity_unchecked", "unreadable"' in m
    t = code(ROOT / "core/src/core/timeline.rs")
    assert "None if lenient.is_some() => match msgtype {" in t and "Self::fetch_unhashed(&client, c, thumb)" in t


def test_restricted_mode_says_itself_as_a_warning():
    """Restricted mode keeps the debug log off, and with it the info lines
    in the system log: which mode a process (app, stand-in, push wake) runs
    in is one warning at start, before any core, and at each switch.
    Planted-bug: the start line back at qInfo."""
    r = code(ROOT / "src/Rustrx.cpp")
    line = 'qWarning().noquote() << "restricted mode:" << (restrictedMode() ? "on" : "off");'
    assert line in r and r.index(line) < r.index("m_cur = startAccount(0, dataDir)")
    fn = r[r.index("void Rustrx::applyRestricted()"):]
    assert 'qWarning().noquote() << "restricted mode:" << (on ? "on" : "off");' in fn[:fn.index("\n}\n")]


def test_the_open_room_follows_a_rebuilt_client():
    """The room page left open under Settings kept the old client's
    timeline, which ended with it (0.9.7): after a core's restricted_mode
    the shown account's open room, and its thread, are asked again with the
    same hidden kinds. The thread's composer holds its text as the room's
    does. Planted-bug: reopenAfterRebuild not called. Planted-bug: the
    thread composer without `held`."""
    r = code(ROOT / "src/Rustrx.cpp")
    ev = r[r.index('type == QLatin1String("restricted_mode")'):]
    assert "if (a == m_cur)\n            reopenAfterRebuild();" in ev[:ev.index("} else if")]
    fn = r[r.index("void Rustrx::reopenAfterRebuild()"):]
    fn = fn[:fn.index("\n}\n")]
    assert '{ "cmd", "open_room" }, { "room_id", m_openRoomId }, { "hide", m_openHide }' in fn
    assert '{ "cmd", "open_thread" }' in fn
    assert "m_openHide = hide;" in r
    t = read("qml/pages/ThreadPage.qml")
    assert 'held: page.sendHeld ? qsTrId("rustrx-no-send-held") : ""' in t
    assert "p.sendHeld !== undefined" in t


def test_a_held_send_is_worded_by_the_window():
    """Restricted mode's refusal of a held message ("Send again", a forward)
    came as the core's English error after "Sending failed." (jp26, 12-30):
    the core marks it a send_held refusal, the bridge passes it on as its
    own signal, the window shows the composer's text. Planted-bug: the
    refusal a plain bail! again (no reason). Planted-bug: the bridge's
    check after the generic errorOccurred."""
    t = code(ROOT / "core/src/core/trust.rs")
    fn = t[t.index("pub(crate) async fn refuse_held_send("):]
    fn = fn[:fn.index("\n    }\n")]
    assert 'reason: "send_held"' in fn
    r = code(ROOT / "src/Rustrx.cpp")
    i = r.index('== QLatin1String("send_held"))\n            emit sendHeldRefused();')
    assert i < r.index("emit errorOccurred(cmd, ev.value(\"message\").toString());")
    assert 'onSendHeldRefused: Notices.show(qsTrId("rustrx-no-send-held"))' in read("qml/harbour-rustrx.qml")


def test_restricted_not_sent_reasons_offer_no_send_anyway():
    """Restricted mode has no Send anyway (the core refuses it), so a
    message held for unverified devices (one failed in relaxed mode)
    tells the restricted texts there, which leave it out; relaxed keeps the
    old ones. Planted-bug: the restricted check dropped (the Send anyway
    clause shown in restricted mode)."""
    d = read("qml/components/MessageDelegate.qml")
    own = d.index('msg.unsignedDevice && msg.ownDevicesOnly && rustrx.restrictedMode')
    other = d.index('msg.unsignedDevice && rustrx.restrictedMode && !msg.ownDevicesOnly')
    old_own = d.index('qsTrId("rustrx-la-not-sent-own-device")')
    old_other = d.index('qsTrId("rustrx-la-not-sent-unsigned-device3")')
    assert own < old_own and other < old_own and own < old_other
    assert d.index('qsTrId("rustrx-la-not-sent-own-device-restricted")') < old_own
    assert d.index('qsTrId("rustrx-la-not-sent-unsigned-device-restricted")') < old_own
