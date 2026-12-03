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
             "send_file", "get_media"}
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
    assert "state_text(" in arm and "event_type()" in arm
    prof = ser[ser.index("TimelineItemContent::ProfileChange(p) =>"):]
    prof = prof[:prof.index("TimelineItemContent::OtherState")]
    assert "profile_change_text(" in prof and "changed their profile" not in prof
    t = code(ROOT / "core/src/core/timeline.rs")
    task = t[t.index("async fn timeline_task("):]
    task = task[:task.index("\n    }\n")]
    assert "changes_room_settings(" in task and "event_handler_drop_guard" in task
    assert re.search(r"self\.room_settings\(room_id\.as_str\(\)\)", task)
    sel = task[task.index("tokio::select! {"):]
    assert "_ = settings => {}" in sel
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
    instead of on movementStarted; a fifth paginate_back sender; the room
    search paging on without its searchMaxPages check."""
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
    # the only senders: pageSoon (every maybePaginate), the seek, a jump,
    # and the room search's pages, which that page caps
    senders = [m.start() for m in re.finditer(r'cmd: "paginate_back"', page)]
    places = [page.index("id: pageSoon"), page.index(_qml_function(page, "position")),
              page.index(_qml_function(page, "tryJump")), page.index(_qml_function(page, "searchOlder"))]
    assert len(senders) == 4 and all(any(p <= s < p + 1500 for p in places) for s in senders)
    search = read("qml/pages/RoomSearchPage.qml")
    paged = search[search.index("onPaginated:"):][:400]
    assert "pagesDone >= Tunables.searchMaxPages" in paged and "++page.pagesDone" in paged
    assert re.search(r"readonly property int searchMaxPages: [1-9][0-9]?\b", read("qml/singletons/Tunables.qml"))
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
    assert own == stored - {"searchHistory"}, own ^ stored
    group = settings[settings.index("ConfigurationGroup {"):]
    in_dconf = set(re.findall(r"property \w+ (\w+):", group))
    assert not in_dconf & stored
    path = re.search(r'dconfPath = "([^"]+)"', read("qml/names.js")).group(1)
    assert f'"{path}/"' in read("src/DconfOld.h")
    assert "searchHistory" in code(ROOT / "qml/pages/SearchPage.qml")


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
    done = j[j.index("Component.onCompleted:"):].split("\n")[0]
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
        assert 'd.reason === "%s") return qsTrId(' % r in words, r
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
    Planted-bug: a bare rustrx.openRoom(roomId) in RoomPage; openRoomAt
    without the setting; only IsEncrypted::Yes set; the invited signal
    emitted without the gate."""
    page = code(ROOT / "qml/pages/RoomPage.qml")
    opens = re.findall(r"rustrx\.openRoom(At)?\(([^)]*)\)", page)
    assert len(opens) >= 5 and any(at for at, _ in opens), opens
    assert all(args.endswith("app.settings.hideChanges") for _, args in opens), opens
    assert "rustrx.openRoom(roomId)" not in page
    assert '{"hide_changes", hideChanges}' in read("src/Rustrx.cpp")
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
    assert 'onAccepted: rustrx.command({ cmd: "delete_device", device_id: deviceId' in devices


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
    assert "header: Column" not in room and room.index("SearchField {") < room.index("SilicaListView {")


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
    assert re.search(r"property real voiceRate: 1", read("qml/harbour-rustrx.qml"))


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
    assert "pageStack.replace(filePicker)" in pick and "rustrx.sendFile(" in pick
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
    assert "service.loggedInLabel(rustrx.accountKey)" in code(ROOT / "qml/harbour-rustrx.qml")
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
    assert tap.index("} else if (isMedia || isFile) {") < tap.index("} else if (!plainLine) {") < tap.index("msg.turnDetails()")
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
    sizes = set(re.findall(r"font\.pixelSize: (Theme\.\w+)", block))
    assert sizes == {"Theme.fontSizeExtraSmall"}, sizes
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
    assert 'qsTrId("rustrx-me-save")' in menu and "rustrx.exportMedia(page.roomId, slide.eventId)" in menu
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
