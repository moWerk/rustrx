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
#ifndef RUSTRX_CALLTONE_H
#define RUSTRX_CALLTONE_H

#include <QObject>
#include <QUrl>

typedef struct _GstElement GstElement;

// The ringback (a call of ours ringing at the other end) played through
// GStreamer as call sound (media.role=phone), not through Qt Multimedia.
// Qt Multimedia's first sound in a process (a SoundEffect, an Audio or a
// MediaPlayer, made even if never played) makes one resource set of the
// class "player" for the whole process (qtmultimedia's resourcepolicy
// plugin, a singleton that lives until the app quits); the audio policy
// then puts every stream of the app in the group "player", a call's too,
// where an alarm or a ringtone mutes the far end for as long as it holds
// (2026-12-11, the C2: muted for the whole hold in "player", never in
// "aliencall"; docs/CALLS.md, "The earpiece"). A stream of ours without
// a resource set goes by the xpolicy rule: role phone, "aliencall".
// In 0.9.4 and 0.9.5 the process's set had the class "aliencall"; since
// 0.9.5.1 it is "player" again (the volume keys, Service.qml), and a
// voice message or a video turns a later call to "player" as through
// 0.9.3. The ringback stays out of Qt Multimedia all the same.
//
// Made only while it rings (a Loader): each play() plays the file once
// from its start on the same stream, which stays open and is paused
// (corked) at the file's end until the next play(), as the SoundEffect's
// was; the stream ends with the object.
class CallTone : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
public:
    explicit CallTone(QObject *parent = nullptr);
    ~CallTone() override;

    QUrl source() const { return m_source; }
    void setSource(const QUrl &source);

    Q_INVOKABLE void play();

    // tests: the sink element's factory in place of pulsesink (the host
    // must not sound); the pipeline made without playing; the pipeline,
    // null before
    static void setTestSink(const char *factory);
    bool prepare() { return m_pipe || make(); }
    GstElement *pipeline() const { return m_pipe; }

signals:
    void sourceChanged();
    // from GStreamer's thread: the file's end reached
    void ended();

private:
    void pauseAtEnd();
    bool make();
    void drop();

    QUrl m_source;
    GstElement *m_pipe = nullptr;
};

#endif
