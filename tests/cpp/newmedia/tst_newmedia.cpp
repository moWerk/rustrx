// SPDX-License-Identifier: GPL-3.0-or-later
// The photo or video just taken (NewMedia.h, the composer's pill; the
// author, 12-19): the newest of the camera's folders, only within the
// minute, a video when it is newer than the photo, an empty file never.
//
// Planted-bug: the age check dropped (an hour-old photo is offered).
// Planted-bug: the first file by name instead of the newest by time.
// Planted-bug: the empty-file skip dropped (a video still being written).
#include "NewMedia.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class TestNewMedia : public QObject
{
    Q_OBJECT
    QTemporaryDir m_dir;
    qint64 m_now = 0;

    QString put(const QString &sub, const QString &name, qint64 ageMs, const QByteArray &bytes = "x")
    {
        QDir().mkpath(m_dir.filePath(sub));
        const QString path = m_dir.filePath(sub + QLatin1Char('/') + name);
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return QString();
        f.write(bytes);
        f.close();
        f.open(QIODevice::ReadWrite);
        f.setFileTime(QDateTime::fromMSecsSinceEpoch(m_now - ageMs), QFileDevice::FileModificationTime);
        f.close();
        return path;
    }
    QStringList pics() const { return { m_dir.filePath("Pictures/Camera") }; }
    QStringList vids() const { return { m_dir.filePath("Videos/Camera") }; }

private slots:
    void init()
    {
        QDir(m_dir.path()).removeRecursively();
        QDir().mkpath(m_dir.path());
        m_now = QDateTime::currentMSecsSinceEpoch();
    }

    void nothingTaken()
    {
        QVERIFY(NewMedia::newest(pics(), vids(), m_now, 60000).isEmpty());
    }

    void anOldPhotoIsNotOffered()
    {
        put("Pictures/Camera", "a.jpg", 3600 * 1000);
        QVERIFY(NewMedia::newest(pics(), vids(), m_now, 60000).isEmpty());
    }

    void theNewestPhotoByTime()
    {
        put("Pictures/Camera", "a_old.jpg", 50000);
        const QString fresh = put("Pictures/Camera", "z_new.jpg", 5000);
        const QVariantMap m = NewMedia::newest(pics(), vids(), m_now, 60000);
        QCOMPARE(m.value("path").toString(), fresh);
        QCOMPARE(m.value("video").toBool(), false);
    }

    void aNewerVideoWins()
    {
        put("Pictures/Camera", "p.jpg", 30000);
        const QString video = put("Videos/Camera", "v.mp4", 10000);
        const QVariantMap m = NewMedia::newest(pics(), vids(), m_now, 60000);
        QCOMPARE(m.value("path").toString(), video);
        QCOMPARE(m.value("video").toBool(), true);
    }

    void anEmptyFileIsSkipped()
    {
        const QString photo = put("Pictures/Camera", "p.jpg", 30000);
        put("Videos/Camera", "v.mp4", 1000, QByteArray());
        QCOMPARE(NewMedia::newest(pics(), vids(), m_now, 60000).value("path").toString(), photo);
    }

    void otherFilesAreNotMedia()
    {
        put("Pictures/Camera", "notes.txt", 1000);
        QVERIFY(NewMedia::newest(pics(), vids(), m_now, 60000).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestNewMedia)
#include "tst_newmedia.moc"
