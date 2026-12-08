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
#ifndef RUSTRX_OTHERPLAYERS_H
#define RUSTRX_OTHERPLAYERS_H

#include <QDBusConnection>
#include <QObject>
#include <QSet>
#include <QString>

// Other apps' music paused while a call rings or runs, and played again
// after it ("Pause music during calls", Settings > App > General appearance & behaviour; the
// author's ask, promised 2026-11-20). Through MPRIS on the session bus:
// every org.mpris.MediaPlayer2.* name whose PlaybackStatus is "Playing"
// gets Pause; at the end only those paused here and still "Paused" get
// Play, so a player the user stopped, or started again, is left alone.
// The sandbox lets Rustrx talk to those names: the Audio permission owns
// org.mpris.MediaPlayer2.* (/etc/sailjail/permissions/Audio.permission),
// and Properties.Get is open to every name. Every call is asynchronous.
class OtherPlayers : public QObject
{
    Q_OBJECT
public:
    explicit OtherPlayers(const QDBusConnection &bus, QObject *parent = nullptr);

    // on: pause the players that play (once per hold); off: play again the
    // ones this hold paused
    void hold(bool on);
    bool holding() const { return m_holding; }
    // the players this hold paused, by bus name
    QSet<QString> paused() const { return m_paused; }

    // the MPRIS players among a bus's names
    static QStringList players(const QStringList &names);

signals:
    // a step done (tests): "paused <name>", "resumed <name>"
    void acted(const QString &what);

private:
    void pauseIfPlaying(const QString &name, int generation);
    void resumeIfPaused(const QString &name);
    void send(const QString &name, const char *method);

    QDBusConnection m_bus;
    bool m_holding = false;
    // a hold's number: answers of an earlier hold act no more
    int m_generation = 0;
    QSet<QString> m_paused;
};

#endif
