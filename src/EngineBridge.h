// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RUSTRX_ENGINEBRIDGE_H
#define RUSTRX_ENGINEBRIDGE_H

#include <QByteArray>
#include <QDebug>
#include <QJSValue>
#include <QMetaMethod>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

// The window's way into Service.qml, which runs in an engine of its own
// (main.cpp, serviceEngine). Qt 5.6 hands a QML function of another
// engine's object over as that engine's function object: called from the
// window, it ran on the window's values, and a room id of the window's,
// used as a key in Service, went into Service's identifier table. The
// window's engine is destroyed first at quit, and Service's then read its
// freed heap (the quit-time SIGSEGV of 0.9.1, ~IdentifierTable). A call
// through here goes through the meta-call instead: every argument and the
// result are copied as QVariants, a script object as a map or a list.
// Typed properties (bool, int, string) are copied by Qt already; a
// `property var` of Service and its functions are not reached directly
// (tests/test_engine_boundary.py).
class EngineBridge : public QObject
{
    Q_OBJECT
public:
    explicit EngineBridge(QObject *target, QObject *parent = nullptr) : QObject(parent), m_target(target) { }

    // a script value as plain data: a QJSValue (an object or a function of
    // either engine) becomes its map or list, recursively
    static QVariant plain(const QVariant &v)
    {
        if (v.userType() == qMetaTypeId<QJSValue>())
            return plain(v.value<QJSValue>().toVariant());
        if (v.type() == QVariant::List) {
            QVariantList out;
            for (const QVariant &e : v.toList())
                out.append(plain(e));
            return out;
        }
        if (v.type() == QVariant::Map) {
            QVariantMap out;
            const QVariantMap in = v.toMap();
            for (auto it = in.constBegin(); it != in.constEnd(); ++it)
                out.insert(it.key(), plain(it.value()));
            return out;
        }
        return v;
    }

    // Service's function `method` with `args` (fewer than it takes are filled
    // with undefined), its result copied; an unknown name warns and gives
    // an invalid QVariant
    Q_INVOKABLE QVariant call(const QString &method, const QVariantList &args = QVariantList())
    {
        QObject *t = m_target.data();
        if (!t)
            return QVariant();
        const QByteArray n = method.toLatin1();
        const QMetaObject *mo = t->metaObject();
        int index = -1;
        for (int i = mo->methodOffset(); i < mo->methodCount(); ++i) {
            const QMetaMethod m = mo->method(i);
            if (m.name() == n && m.parameterCount() >= args.size() && (index < 0 || m.parameterCount() < mo->method(index).parameterCount()))
                index = i;
        }
        if (index < 0 || mo->method(index).parameterCount() > kMaxArgs) {
            qWarning().noquote() << "service: no function" << method << "with" << args.size() << "arguments";
            return QVariant();
        }
        const QMetaMethod m = mo->method(index);
        QVariant values[kMaxArgs];
        QGenericArgument a[kMaxArgs];
        for (int i = 0; i < m.parameterCount(); ++i) {
            values[i] = i < args.size() ? plain(args.at(i)) : QVariant();
            a[i] = Q_ARG(QVariant, values[i]);
        }
        QVariant result;
        const bool ok = m.invoke(t, Qt::DirectConnection, Q_RETURN_ARG(QVariant, result),
                                 a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]);
        if (!ok) {
            qWarning().noquote() << "service: call of" << method << "failed";
            return QVariant();
        }
        return plain(result);
    }

    static const int kMaxArgs = 10;

private:
    QPointer<QObject> m_target;
};

#endif
