// SPDX-License-Identifier: GPL-3.0-or-later
// EngineBridge: the window's calls into Service.qml (another engine) go
// through a meta-call, every argument and the result copied as plain
// QVariants. Each check names the bug it catches.
#include "EngineBridge.h"
#include <QQmlComponent>
#include <QQmlEngine>
#include <QScopedPointer>
#include <QtTest>

class TestEngineBridge : public QObject
{
    Q_OBJECT
private slots:
    void callsCopyBothWays()
    {
        QQmlEngine service;
        QQmlComponent c(&service);
        c.setData("import QtQml 2.2\nQtObject {\n"
                  "  property var seen: ({})\n"
                  "  function keep(key, value) { seen[key] = value; return Object.keys(seen).length }\n"
                  "  function shape(a, b) { return { a: a, list: [b, b === undefined] } }\n"
                  "  function nothing() { }\n"
                  "}\n", QUrl());
        QScopedPointer<QObject> obj(c.create());
        QVERIFY2(obj, qPrintable(c.errorString()));
        EngineBridge bridge(obj.data());
        // Planted-bug: return `result` itself (a QJSValue of the service's engine)
        QVariant r = bridge.call(QStringLiteral("shape"), { QStringLiteral("x"), 2 });
        QCOMPARE(r.type(), QVariant::Map);
        QCOMPARE(r.toMap().value(QStringLiteral("a")).toString(), QStringLiteral("x"));
        QCOMPARE(r.toMap().value(QStringLiteral("list")).type(), QVariant::List);
        QCOMPARE(r.toMap().value(QStringLiteral("list")).toList().at(0).toInt(), 2);
        // fewer arguments than the function takes: the rest undefined
        // Planted-bug: require the exact count (QML callers leave some out)
        r = bridge.call(QStringLiteral("shape"), { QStringLiteral("y") });
        QVERIFY(r.toMap().value(QStringLiteral("list")).toList().at(1).toBool());
        // an object argument arrives as data
        QJSEngine window;
        QJSValue o = window.evaluate(QStringLiteral("({ room: '!a:x', n: 3 })"));
        QCOMPARE(bridge.call(QStringLiteral("keep"), { QStringLiteral("k"), QVariant::fromValue(o) }).toInt(), 1);
        QVariant kept = obj->property("seen");
        QJSValue seen = kept.value<QJSValue>();
        QCOMPARE(seen.property(QStringLiteral("k")).property(QStringLiteral("room")).toString(), QStringLiteral("!a:x"));
        // Planted-bug: plain() passes a QJSValue on as it is
        QCOMPARE(EngineBridge::plain(QVariant::fromValue(o)).type(), QVariant::Map);
        // an unknown name or too many arguments: nothing, with a warning
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("service: no function"));
        QVERIFY(!bridge.call(QStringLiteral("absent")).isValid());
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("service: no function"));
        QVERIFY(!bridge.call(QStringLiteral("nothing"), { 1 }).isValid());
        QVERIFY(!bridge.call(QStringLiteral("nothing")).isValid());
        // the target gone: nothing
        obj.reset();
        QVERIFY(!bridge.call(QStringLiteral("shape")).isValid());
    }
};

QTEST_MAIN(TestEngineBridge)
#include "tst_enginebridge.moc"
