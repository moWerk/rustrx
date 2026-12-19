// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RUSTRX_NEWMEDIA_H
#define RUSTRX_NEWMEDIA_H

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStringList>
#include <QVariantMap>

// A photo or video just taken with the phone's camera (the author, 12-19):
// the room offers to send it (the composer's pill), so the gallery picker
// is not needed for the usual case of sharing what was just taken. The
// camera saves to Pictures/Camera and Videos/Camera, on the phone or on a
// memory card.
namespace NewMedia {

// the camera's folders: the phone's, then each memory card's
inline QStringList cameraDirs(bool videos)
{
    const QString sub = QLatin1String(videos ? "Videos/Camera" : "Pictures/Camera");
    QStringList dirs { QDir::homePath() + QLatin1Char('/') + sub };
    const QString media = QLatin1String("/run/media/") + QFileInfo(QDir::homePath()).fileName();
    for (const QString &card : QDir(media).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        dirs << media + QLatin1Char('/') + card + QLatin1Char('/') + sub;
    return dirs;
}

// the newest file in dirs written within maxAgeMs before nowMs (a little
// after it too: the clock and the file system may differ by a second); an
// empty file is still being written and does not count
inline QFileInfo newestIn(const QStringList &dirs, const QStringList &patterns, qint64 nowMs, qint64 maxAgeMs)
{
    QFileInfo best;
    for (const QString &dir : dirs) {
        const QFileInfoList files = QDir(dir).entryInfoList(patterns, QDir::Files | QDir::Readable, QDir::Time);
        for (const QFileInfo &f : files) {
            if (f.size() <= 0)
                continue;
            if (!best.exists() || f.lastModified() > best.lastModified())
                best = f;
            break;
        }
    }
    if (!best.exists())
        return QFileInfo();
    const qint64 age = nowMs - best.lastModified().toMSecsSinceEpoch();
    return age <= maxAgeMs && age >= -maxAgeMs ? best : QFileInfo();
}

// the newest photo or video in the folders: {path, video}, or empty
inline QVariantMap newest(const QStringList &pictureDirs, const QStringList &videoDirs, qint64 nowMs, qint64 maxAgeMs)
{
    const QFileInfo photo = newestIn(pictureDirs, { QStringLiteral("*.jpg"), QStringLiteral("*.jpeg") }, nowMs, maxAgeMs);
    const QFileInfo video = newestIn(videoDirs, { QStringLiteral("*.mp4") }, nowMs, maxAgeMs);
    const bool isVideo = video.exists() && (!photo.exists() || video.lastModified() > photo.lastModified());
    const QFileInfo &f = isVideo ? video : photo;
    if (!f.exists())
        return QVariantMap();
    return { { QStringLiteral("path"), f.absoluteFilePath() }, { QStringLiteral("video"), isVideo } };
}

} // namespace NewMedia

#endif
