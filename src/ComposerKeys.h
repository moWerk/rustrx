/*
 * Copyright (C) 2026 - Timo Könnecke <github.com/moWerk>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */
#pragma once

#include <QEvent>
#include <QKeyEvent>
#include <QObject>
#include <QPointer>

// A hardware keyboard's keys in the composer (the Pro¹-X slider): which
// key sends, and Up in an empty field edits the last own message. Silica's
// TextArea gives its inner TextEdit the keys and that eats Return and Up,
// so this filters the TextEdit itself (the composer's field._editor).
// sendKey: "" Enter is a new line (as before), "enter" Enter sends and
// Shift+Enter is a new line while the slide-out keyboard is open (Jolla's
// on-screen keyboard has a Qt.Key_Return key; whether it reaches the field
// as a key event is not checked, so its Enter is never taken while the
// slide is closed), "shift" Shift+Enter sends and Enter stays a new line
// (nheko's choice) from a hardware keyboard: the slide, or a Bluetooth or
// USB one (the author, 12-07). A key from a keyboard device carries its
// scan code; the on-screen keyboard's keys come through the input method
// without one (qtwayland's text-input passes none), so its Shift with
// Enter never sends. "ctrl" Ctrl+Enter sends (no on-screen keyboard has
// Ctrl).
class ComposerKeys : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject *target READ target WRITE setTarget NOTIFY targetChanged)
    Q_PROPERTY(QString sendKey MEMBER m_sendKey NOTIFY sendKeyChanged)
    Q_PROPERTY(bool slideOpen MEMBER m_slideOpen NOTIFY slideOpenChanged)
    // Up edits: the field is empty and nothing is being replied to or edited
    Q_PROPERTY(bool upEdits MEMBER m_upEdits NOTIFY upEditsChanged)
public:
    enum Action { None, Send, Newline, EditLast };

    explicit ComposerKeys(QObject *parent = nullptr) : QObject(parent) {}

    // hardware: the key came from a keyboard device (a scan code)
    static Action decide(int key, Qt::KeyboardModifiers mods, const QString &sendKey, bool slideOpen, bool upEdits,
                         bool hardware = false)
    {
        mods &= Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier;
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            if (sendKey == QLatin1String("enter") && slideOpen) {
                if (mods == Qt::NoModifier)
                    return Send;
                if (mods == Qt::ShiftModifier)
                    return Newline;
            } else if (sendKey == QLatin1String("shift") && (slideOpen || hardware) && mods == Qt::ShiftModifier) {
                return Send;
            } else if (sendKey == QLatin1String("ctrl") && mods == Qt::ControlModifier) {
                return Send;
            }
            return None;
        }
        if (key == Qt::Key_Up && mods == Qt::NoModifier && upEdits)
            return EditLast;
        return None;
    }

    QObject *target() const { return m_target; }
    void setTarget(QObject *t)
    {
        if (t == m_target)
            return;
        if (m_target)
            m_target->removeEventFilter(this);
        m_target = t;
        if (m_target)
            m_target->installEventFilter(this);
        emit targetChanged();
    }

signals:
    void targetChanged();
    void sendKeyChanged();
    void slideOpenChanged();
    void upEditsChanged();
    void sendPressed();
    // Shift+Enter: the page puts the line break in (the TextEdit's own
    // would be a line separator, not "\n")
    void newlinePressed();
    void editLastPressed();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched != m_target || event->type() != QEvent::KeyPress)
            return QObject::eventFilter(watched, event);
        auto *key = static_cast<QKeyEvent *>(event);
        switch (decide(key->key(), key->modifiers(), m_sendKey, m_slideOpen, m_upEdits, key->nativeScanCode() != 0)) {
        case Send:
            emit sendPressed();
            return true;
        case Newline:
            emit newlinePressed();
            return true;
        case EditLast:
            emit editLastPressed();
            return true;
        case None:
            break;
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QPointer<QObject> m_target;
    QString m_sendKey;
    bool m_slideOpen = false;
    bool m_upEdits = false;
};
