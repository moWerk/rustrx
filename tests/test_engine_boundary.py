# SPDX-License-Identifier: GPL-3.0-or-later
"""Service.qml runs in an engine of its own (main.cpp's serviceEngine); the
window reaches it as `service`. A script value must not cross between the
two engines: reading one of Service's `property var` from the window hands
over the value itself, an object of Service's heap, and indexing it with a
string of the window's put that string into Service's identifier table.
The window's engine is destroyed first at quit, so the Service engine's
destructor then read the window's freed heap: the quit-time SIGSEGV of
0.9.1 (~IdentifierTable in ~ExecutionEngine, main's ~QQmlEngine of
serviceEngine). Qt 5.6 hands a QML function of Service over to the window
as Service's own function object too, so `service.isRinging(roomId)` from
the window crashed the same way (seen on the C2, 12-08): every call goes
through `serviceBridge.call(name, [args])` (src/EngineBridge.h, a
meta-call that copies). Bool, int and string properties are copied by Qt.

Planted bugs, each caught below: `service.ringing[roomId]` back in
CallPage.qml, `var r = service.ringing` back in harbour-rustrx.qml, a
new `property var` of Service read from a page, and a direct
`service.stopRinging(...)` call from a page."""

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
QML = ROOT / "qml"


def service_var_properties():
    text = (QML / "Service.qml").read_text(encoding="utf-8")
    # the root object's own properties: four spaces in
    return set(re.findall(r"^    (?:readonly )?property (?:var|variant) (\w+)", text, re.M))


def window_files():
    for path in sorted(QML.rglob("*")):
        if path.suffix in (".qml", ".js") and path.name != "Service.qml":
            yield path


def crossings(text, names):
    found = []
    for m in re.finditer(r"\bservice\.(\w+)\b(\s*\()?", text):
        if m.group(1) in names or m.group(2):
            found.append(m.group(0))
    return found


def test_service_has_var_properties_to_guard():
    names = service_var_properties()
    assert "ringing" in names and "presenceSet" in names, names


def test_the_window_reads_no_var_property_of_service():
    names = service_var_properties()
    bad = {}
    for path in window_files():
        hits = crossings(path.read_text(encoding="utf-8"), names)
        if hits:
            bad[str(path.relative_to(ROOT))] = hits
    assert not bad, bad


def test_the_guard_catches_the_old_reads():
    names = service_var_properties()
    assert crossings("if (service.ringing[roomId]) service.stopRinging(roomId, false)", names)
    assert crossings("        var r = service.ringing\n", names)
    assert crossings("for (var id in service.ringing) {", names)
    # a direct call hands over Service's function: through the bridge
    assert crossings("if (service.isRinging(roomId)) x()", names)
    assert not crossings('if (serviceBridge.call("isRinging", [roomId])) x()', names)
    # a typed property is copied
    assert not crossings("checked: service.notifyText", names)


def test_the_rings_reach_the_window_as_plain_values():
    service = (QML / "Service.qml").read_text(encoding="utf-8")
    assert re.search(r"function isRinging\(roomId\) \{ return !!ringing\[roomId\] \}", service)
    assert "readonly property bool elementRinging" in service
    body = service[service.index("function elementRingNow()"):]
    body = body[:body.index("\n    }\n")]
    # strings, made in Service's engine and copied out as a list of strings
    assert "return [String(n.account), String(id), String(n.eventId)" in body
    window = (QML / "harbour-rustrx.qml").read_text(encoding="utf-8")
    assert "readonly property bool elementRinging: service.elementRinging" in window
    assert 'serviceBridge.call("elementRingNow")' in window


def test_the_bridge_copies():
    bridge = (ROOT / "src/EngineBridge.h").read_text(encoding="utf-8")
    main = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
    assert "Q_RETURN_ARG(QVariant, result)" in bridge and "return plain(result);" in bridge
    assert "qMetaTypeId<QJSValue>()" in bridge
    # made before the window, so it outlives it
    assert main.index("EngineBridge serviceBridge(") < main.index("QScopedPointer<QQuickView> view(")
    assert 'setContextProperty(QStringLiteral("serviceBridge"), &serviceBridge)' in main
