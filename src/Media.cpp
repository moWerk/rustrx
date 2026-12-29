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
#include "Media.h"
#include "Blurhash.h"
#include "EmojiPicture.h"
#include "Exif.h"
#include "Keys.h"
#include "Mp4.h"
#include "OutgoingGate.h"
#include "Png.h"
#include "SaveFolder.h"
#include "ShareCopy.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMimeDatabase>
#include <QProcess>
#include <QRegularExpression>
#include <QRunnable>
#include <QThread>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <limits>

// pictures prepared for sending (scaled, thumbnails, avatars)
static QString outgoingDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QLatin1Char('/') + QLatin1String(Keys::kOutgoingDir);
    QDir().mkpath(dir);
    return dir;
}

static void sweepOutgoing(const QSet<QString> &waiting);

namespace {

// a video's metadata out of a copy of it (Mp4::strip), off the GUI thread:
// a copy of a long video takes seconds. The result goes back queued. At
// quit the copy stops at its next chunk (~Media), so quitting does not wait
// for it.
class VideoStrip : public QRunnable
{
public:
    VideoStrip(QObject *media, int id, const QString &in, const QString &out, const QString &stem, int level,
               const std::atomic<bool> *cancel)
        : m_media(media), m_id(id), m_in(in), m_out(out), m_stem(stem), m_level(level), m_cancel(cancel) {}

    void run() override
    {
        QFile::remove(m_out);
        // a new file of its own, writable even when the original is not
        bool ok = ShareCopy::copyFile(m_in, m_out, Keys::kShareChunk, m_cancel);
        if (ok) {
            QFile file(m_out);
            ok = file.open(QIODevice::ReadWrite) && Mp4::strip(file, m_level);
        }
        if (!ok)
            QFile::remove(m_out);
        if (m_cancel->load())
            return;
        QMetaObject::invokeMethod(m_media, "videoStripped", Qt::QueuedConnection,
                                  Q_ARG(int, m_id), Q_ARG(bool, ok), Q_ARG(QString, m_out), Q_ARG(QString, m_stem));
    }

private:
    QObject *m_media;
    int m_id;
    QString m_in, m_out, m_stem;
    int m_level;
    const std::atomic<bool> *m_cancel;
};

// the crop dialog's square read whole (EmojiPicture::readError), off the
// GUI thread, a few times while it fails (the dialog said `edited`, the
// file may still be on its way); the answer goes back queued
class CropCheck : public QRunnable
{
public:
    CropCheck(QObject *media, const QString &path, const QString &local, const std::atomic<bool> *cancel)
        : m_media(media), m_path(path), m_local(local), m_cancel(cancel) {}

    void run() override
    {
        QString error = EmojiPicture::readError(m_local);
        for (int i = 1; i < Keys::kEmojiCropTries && !error.isEmpty(); ++i) {
            if (m_cancel->load())
                return;
            QThread::msleep(Keys::kEmojiCropRetryMs);
            error = EmojiPicture::readError(m_local);
        }
        if (m_cancel->load())
            return;
        QMetaObject::invokeMethod(m_media, "cropChecked", Qt::QueuedConnection,
                                  Q_ARG(QString, m_path), Q_ARG(QString, error));
    }

private:
    QObject *m_media;
    QString m_path, m_local;
    const std::atomic<bool> *m_cancel;
};

}

Media::Media(QSettings *settings, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
{
    // the switch before the levels: on meant all of it
    const QString old = QLatin1String(Keys::kStripLocationOld);
    if (m_settings->contains(old)) {
        if (!m_settings->contains(QLatin1String(Keys::kMetadataLevel)))
            m_settings->setValue(QLatin1String(Keys::kMetadataLevel), m_settings->value(old).toBool() ? 2 : 0);
        m_settings->remove(old);
    }
    // what an earlier run sent and left (nothing of this run waits yet)
    sweepOutgoing(QSet<QString>());
    // and saved files it did not place
    QDir(stagingRoot()).removeRecursively();
}

Media::~Media()
{
    // a running copy stops at its next chunk; the send it was for is dropped
    m_cancel = true;
    m_strips.waitForDone();
}

QString Media::localPath(const QString &path)
{
    return path.startsWith(QLatin1String("file://")) ? QUrl(path).toLocalFile() : path;
}

bool Media::downscaleImages() const
{
    return m_settings->value(QLatin1String(Keys::kDownscaleImages), Keys::kDownscaleImagesDefault).toBool();
}

void Media::setDownscaleImages(bool on)
{
    if (on == downscaleImages())
        return;
    m_settings->setValue(QLatin1String(Keys::kDownscaleImages), on);
    emit settingsChanged();
}

int Media::videoTier() const
{
    return qBound(0, m_settings->value(QLatin1String(Keys::kVideoTier), Keys::kVideoTierDefault).toInt(),
                  int(sizeof Keys::kVideoTierEdge / sizeof *Keys::kVideoTierEdge));
}

void Media::setVideoTier(int tier)
{
    tier = qBound(0, tier, int(sizeof Keys::kVideoTierEdge / sizeof *Keys::kVideoTierEdge));
    if (tier == videoTier())
        return;
    m_settings->setValue(QLatin1String(Keys::kVideoTier), tier);
    emit settingsChanged();
}

QVariantMap Media::shrinking() const
{
    QVariantMap rooms;
    for (const Outgoing &o : m_outgoing) {
        const QString room = o.cmd.value("room_id").toString();
        if (o.shrink && !rooms.contains(room))
            rooms.insert(room, o.percent);
    }
    return rooms;
}

int Media::metadataLevel() const
{
    if (m_restricted)
        return 2;
    return qBound(0, m_settings->value(QLatin1String(Keys::kMetadataLevel), Keys::kMetadataLevelDefault).toInt(), 2);
}

void Media::setRestricted(bool on)
{
    if (on == m_restricted)
        return;
    m_restricted = on;
    emit settingsChanged();
}

void Media::setMetadataLevel(int level)
{
    level = qBound(0, level, 2);
    // restricted mode: not offered, the chosen level kept for after
    if (m_restricted || level == metadataLevel())
        return;
    m_settings->setValue(QLatin1String(Keys::kMetadataLevel), level);
    emit settingsChanged();
}

QString Media::emotePath(const QString &mxc)
{
    const QString path = m_emotePaths.value(mxc);
    if (!path.isEmpty())
        return QStringLiteral("file://") + path;
    if (mxc.startsWith(QLatin1String("mxc://")) && !m_emotesAsked.contains(mxc)) {
        m_emotesAsked.insert(mxc);
        emit command({ { "cmd", "fetch_emote" }, { "mxc", mxc } });
    }
    return QString();
}

void Media::emoteArrived(const QString &mxc, const QString &path)
{
    m_emotePaths.insert(mxc, path);
    emit emoteReady(mxc, QStringLiteral("file://") + path);
}

void Media::clearEmotes()
{
    m_emotePaths.clear();
    m_emotesAsked.clear();
}

QString Media::prepareAvatar(const QString &path, const QString &cmd, QSize *size)
{
    QImageReader reader(localPath(path));
    reader.setAutoTransform(true);
    QImage image = reader.read();
    if (image.isNull()) {
        emit errorOccurred(cmd, reader.errorString());
        return QString();
    }
    if (qMax(image.width(), image.height()) > Keys::kAvatarMaxEdge)
        image = image.scaled(Keys::kAvatarMaxEdge, Keys::kAvatarMaxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    // PNG keeps a transparent picture (an icon) as it is; photos go as JPEG
    const bool alpha = image.hasAlphaChannel();
    const QString out = outgoingDir() + "/avatar-" + QString::number(QDateTime::currentMSecsSinceEpoch()) + (alpha ? ".png" : ".jpg");
    if (!image.save(out, alpha ? "PNG" : "JPG", alpha ? -1 : Keys::kAvatarJpegQuality)) {
        emit errorOccurred(cmd, QStringLiteral("cannot write ") + out);
        return QString();
    }
    if (size)
        *size = image.size();
    return out;
}

void Media::setRoomAvatar(const QString &roomId, const QString &path)
{
    QSize size;
    const QString out = prepareAvatar(path, QStringLiteral("set_room_avatar"), &size);
    if (out.isEmpty())
        return;
    emit command({{"cmd", "set_room_avatar"}, {"room_id", roomId}, {"path", out},
                  {"w", size.width()}, {"h", size.height()}});
}

void Media::setOwnAvatar(const QString &path)
{
    const QString out = prepareAvatar(path, QStringLiteral("set_own_avatar"), nullptr);
    if (!out.isEmpty())
        emit command({{"cmd", "set_own_avatar"}, {"path", out}});
}

void Media::setOwnRoomAvatar(const QString &roomId, const QString &path)
{
    const QString out = prepareAvatar(path, QStringLiteral("set_own_room_avatar"), nullptr);
    if (!out.isEmpty())
        emit command({{"cmd", "set_own_room_avatar"}, {"room_id", roomId}, {"path", out}});
}

void Media::addEmojiFrom(const QString &path, const QString &shortcode, const QVariantMap &pack)
{
    const QString cmd = QStringLiteral("add_user_emote_file");
    const QString local = localPath(path);
    QImageReader reader(local);
    reader.setAutoTransform(true);
    const QImage image = EmojiPicture::square(reader.read());
    // the crop dialog's file stays until the dialog is gone (dropEmojiCrop)
    if (image.isNull()) {
        emit errorOccurred(cmd, reader.errorString());
        return;
    }
    QString suffix;
    const QByteArray bytes = EmojiPicture::encode(image, &suffix);
    const QString out = outgoingDir() + "/emoji-" + QString::number(QDateTime::currentMSecsSinceEpoch()) + "." + suffix;
    QSaveFile file(out);
    if (bytes.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        emit errorOccurred(cmd, QStringLiteral("cannot write ") + out);
        return;
    }
    QVariantMap cmdMap{ { "cmd", "add_user_emote_file" }, { "shortcode", shortcode }, { "path", out },
                        { "w", image.width() }, { "h", image.height() } };
    // a room's pack (the editor); none: one's own
    if (!pack.value("room_id").toString().isEmpty()) {
        cmdMap.insert("room_id", pack.value("room_id"));
        cmdMap.insert("state_key", pack.value("state_key").toString());
        cmdMap.insert("pack_type", pack.value("type"));
    }
    emit command(cmdMap);
}

QString Media::emojiCropPath() const
{
    return outgoingDir() + "/emoji-crop-" + QString::number(QDateTime::currentMSecsSinceEpoch()) + ".png";
}

// after the crop dialog's destroy(): its ImageMetadata watches the square
// and read it again when it went while the dialog lived ("Failed to read
// image data", 0.8.7 C2). Queued, so it comes after the dialog's
// DeferredDelete posted before it.
void Media::dropEmojiCrop(const QString &path)
{
    const QString local = localPath(path);
    if (EmojiPicture::isCropFile(local, outgoingDir()))
        QMetaObject::invokeMethod(this, "removeFile", Qt::QueuedConnection, Q_ARG(QString, local));
}

void Media::checkEmojiCrop(const QString &path)
{
    // in the pool ~Media waits for: the answer never meets a Media gone
    m_strips.start(new CropCheck(this, path, localPath(path), &m_cancel));
}

// a square that does not decode says so as the Add would have (the
// dialog's Add stays off)
void Media::cropChecked(const QString &path, const QString &error)
{
    qInfo().noquote() << "emoji: the crop's square" << (error.isEmpty() ? QStringLiteral("reads") : "does not read: " + error);
    if (!error.isEmpty())
        emit errorOccurred(QStringLiteral("add_user_emote_file"), error);
    emit emojiCropChecked(path, error);
}

void Media::removeFile(const QString &path)
{
    QFile::remove(path);
}

// prepared files the core has long read: away, before they pile up; those
// of sends still waiting (behind a long video's re-encode) stay. Recorded
// voice messages too (VoiceRecorder): the core has the sent ones in its
// send queue, a discarded one went at once (audit 0.8.4 SEC4)
static void sweepOutgoing(const QSet<QString> &waiting)
{
    const QDateTime before = QDateTime::currentDateTime().addMSecs(-Keys::kOutgoingKeepMs);
    const QString voice = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QLatin1Char('/') + QLatin1String(Keys::kVoiceDir);
    for (const QString &dir : { outgoingDir(), voice }) {
        for (const QFileInfo &f : QDir(dir).entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
            if (f.lastModified() < before && !waiting.contains(f.filePath()))
                QFile::remove(f.filePath());
        }
    }
}

void Media::sendGallery(const QString &roomId, const QStringList &paths, const QString &caption,
                        const QString &threadRoot, int account, bool spoiler)
{
    for (int start = 0; start < paths.size(); start += Keys::kGalleryMaxItems) {
        const QString id = QString::number(QDateTime::currentMSecsSinceEpoch()) + "-g" + QString::number(++m_lastGallery);
        const QStringList part = paths.mid(start, Keys::kGalleryMaxItems);
        for (int i = 0; i < part.size(); ++i)
            sendFile(roomId, part.at(i), QString(), threadRoot, account, spoiler, id, i);
        // the core runs commands side by side: send_gallery waits there
        // until all `count` items are prepared, and keeps their order
        QVariantMap cmd{{"cmd", "send_gallery"}, {"room_id", roomId}, {"gallery", id}, {"count", part.size()}};
        if (account >= 0)
            cmd.insert("account", account);
        if (!threadRoot.isEmpty())
            cmd.insert("thread_root", threadRoot);
        if (start == 0 && !caption.trimmed().isEmpty())
            cmd.insert("caption", caption.trimmed());
        m_outgoing.append({ cmd, nullptr });
    }
    sendInOrder();
}

void Media::sendFile(const QString &roomId, const QString &path, const QString &caption,
                     const QString &threadRoot, int account, bool spoiler, const QString &gallery, int galleryIndex)
{
    QSet<QString> waiting;
    for (const Outgoing &o : m_outgoing)
        waiting << o.cmd.value("path").toString() << o.cmd.value("thumb_path").toString();
    sweepOutgoing(waiting);
    const QString p = localPath(path);
    QVariantMap cmd{{"cmd", "send_file"}, {"room_id", roomId}, {"path", p}};
    // taken off again by Rustrx, which sends it to that account
    if (account >= 0)
        cmd.insert("account", account);
    if (!threadRoot.isEmpty())
        cmd.insert("thread_root", threadRoot);
    if (!caption.trimmed().isEmpty())
        cmd.insert("caption", caption.trimmed());
    if (spoiler)
        cmd.insert("spoiler", true);
    if (!gallery.isEmpty()) {
        cmd.insert("gallery", gallery);
        cmd.insert("gallery_index", qMax(0, galleryIndex));
    }

    // pictures go out the way Element expects them: upright, at most 2048 px
    // on the long side when the setting asks for it, with their size and a
    // thumbnail, so the other side shows a preview instead of a bare file
    const int level = metadataLevel();
    QImageReader reader(p);
    reader.setAutoTransform(true);
    const QByteArray format = reader.format();
    if (!format.isEmpty() && format != "gif") {
        QImage image = reader.read();
        if (!image.isNull()) {
            const QString stem = outgoingDir() + "/" + QString::number(QDateTime::currentMSecsSinceEpoch());
            const bool shrink = downscaleImages()
                    && qMax(image.width(), image.height()) > Keys::kUploadMaxEdge;
            if (shrink) {
                // re-encoded: no metadata at all
                image = image.scaled(Keys::kUploadMaxEdge, Keys::kUploadMaxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                const QString out = stem + ".jpg";
                if (image.save(out, "JPEG", Keys::kUploadJpegQuality))
                    cmd.insert("path", out);
            } else if (level >= 1) {
                // a JPEG or PNG as it is, its metadata out (Exif.h, Png.h);
                // one that cannot be read and every other format are
                // re-encoded, so nothing slips through
                const bool jpeg = format == "jpeg";
                const bool png = format == "png";
                QByteArray bytes;
                QFile in(p);
                if ((jpeg || png) && in.open(QIODevice::ReadOnly))
                    bytes = in.readAll();
                const bool asPng = png || (!jpeg && image.hasAlphaChannel());
                const QString out = stem + (asPng ? ".png" : ".jpg");
                QFile file(out);
                if (!bytes.isEmpty() && (jpeg ? Exif::strip(bytes, level) : Png::strip(bytes, level))
                        && file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size()) {
                    file.close();
                    cmd.insert("path", out);
                } else if (asPng ? image.save(out, "PNG") : image.save(out, "JPEG", Keys::kReencodeJpegQuality)) {
                    cmd.insert("path", out);
                } else {
                    // the original would go with what the setting keeps back
                    emit errorOccurred(QStringLiteral("send_file"), QStringLiteral("cannot write ") + out);
                    return;
                }
            }
            cmd.insert("w", image.width());
            cmd.insert("h", image.height());
            const QImage thumb = image.scaled(Keys::kThumbEdge, Keys::kThumbEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            const QString thumbPath = stem + "-thumb.jpg";
            if (thumb.save(thumbPath, "JPEG", Keys::kThumbJpegQuality)) {
                cmd.insert("thumb_path", thumbPath);
                cmd.insert("thumb_w", thumb.width());
                cmd.insert("thumb_h", thumb.height());
            }
            // the blur other clients show while it loads, from the thumbnail
            cmd.insert("blurhash", QString::fromLatin1(Blurhash::encodeFor(thumb)));
        }
    }
    // the type from the content too: a shared file's name may have no
    // extension the core knows, and a picture then went out as a file
    const QString mime = QMimeDatabase().mimeTypeForFile(cmd.value("path").toString()).name();
    // a picture still the original when its metadata should go: one Qt
    // cannot read (HEIC, AVIF: the phone has nothing that decodes them, so
    // nothing can take it out or make a JPEG of it), or one that could not
    // be read or written here. Never the original instead, as for videos
    // (videoStripped). GIFs go as they are, as before
    if (OutgoingGate::unclean(level, mime, cmd.value("path").toString() == p)) {
        qInfo() << "send_file: refused, metadata of a" << mime << "cannot be removed";
        emit errorOccurred(QStringLiteral("send_file"),
                           QStringLiteral("the picture's metadata could not be removed, it was not sent"));
        return;
    }
    cmd.insert("mime", mime);
    m_outgoing.append({ cmd, nullptr });
    if (mime.startsWith(QLatin1String("video/"))) {
        // several shared at once come within the same millisecond
        const QString stem = outgoingDir() + "/" + QString::number(QDateTime::currentMSecsSinceEpoch())
                + "-v" + QString::number(++m_lastVideo);
        Outgoing &item = m_outgoing.last();
        item.original = p;
        if (level >= 1) {
            // a copy is stripped, and the send waits for it (videoStripped);
            // a smaller one is made from that copy, as GStreamer carries the
            // title and other tags over into the WebM
            const int id = ++m_lastStrip;
            item.strip = id;
            // the copy's name is made here only: its suffix, too, can come
            // from outside, and the copy may go on to gst-launch
            static const QRegularExpression plainSuffix(QStringLiteral("^[A-Za-z0-9]{1,8}$"));
            const QString suffix = QFileInfo(p).suffix();
            const QString out = stem + "-" + QString::number(id) + "."
                    + (plainSuffix.match(suffix).hasMatch() ? suffix : QStringLiteral("mp4"));
            m_strips.start(new VideoStrip(this, id, p, out, stem, level, &m_cancel));
        } else if (!shrinkVideo(item, stem)) {
            prepareVideo(item, stem, p);
        }
    }
    sendInOrder();
}

// The video re-encoded smaller, in VP8 and Opus (WebM): every phone can do
// that in software, faster than the video plays at 720p. Upright
// (videoflip reads the rotation, so the target is the shape Mp4::read
// gives) and never larger than it was. If it fails, takes too long or the
// tool is missing, the video goes as it is (stripped, when it was).
bool Media::shrinkVideo(Outgoing &item, const QString &stem)
{
    const int tier = videoTier();
    if (tier <= 0)
        return false;
    const QString in = item.cmd.value("path").toString();
    QFile file(in);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    // qtdemux reads what Mp4.h reads; anything else goes as it is
    const Mp4::Info info = Mp4::read(file);
    if (info.width <= 0 || info.height <= 0 || info.durationMs <= 0)
        return false;
    const int edge = Keys::kVideoTierEdge[tier - 1];
    const int bitrate = Keys::kVideoTierBitrate[tier - 1];
    // already this small: a re-encode would only lose quality
    const qint64 sound = info.audio ? Keys::kVideoShrinkAudioBitrate : 0;
    if (file.size() * 8 * 1000 / info.durationMs <= bitrate + sound)
        return false;
    file.close();
    const double scale = qMin(1.0, double(edge) / qMax(info.width, info.height));
    auto even = [](double v) { return qMax(2, qRound(v / 2) * 2); };
    const int w = even(info.width * scale);
    const int h = even(info.height * scale);
    const QString out = stem + "-small.webm";
    // gst-launch parses its arguments again as one pipeline description, so
    // no file name from outside reaches it (a shared file's, an exported
    // one named after a message): the video goes in by a link named here
    const QString source = stem + "-source.mp4";
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9/._-]+$"));
    if (!plain.match(source).hasMatch() || !plain.match(out).hasMatch())
        return false;
    QFile::remove(source);
    if (!QFile::link(QFileInfo(in).absoluteFilePath(), source))
        return false;

    // one argument per word, every one of them made here
    QStringList args{
        "-q", "filesrc", "location=" + source, "!", "qtdemux", "name=d",
        "d.video_0", "!", "queue", "!", "decodebin", "force-sw-decoders=true", "!", "videoconvert", "!",
        "videoflip", "video-direction=auto", "!", "videoscale", "!",
        QString("video/x-raw,width=%1,height=%2,pixel-aspect-ratio=1/1").arg(w).arg(h), "!",
        "videoconvert", "!", "progressreport", "update-freq=1", "!", "queue", "!",
        "vp8enc", "deadline=1", "cpu-used=8", "threads=8", "end-usage=cbr",
        "target-bitrate=" + QString::number(bitrate), "!",
        "webmmux", "name=m", "!", "filesink", "location=" + out };
    // only with a sound track: a branch without one waits for it forever
    if (info.audio)
        args << "d.audio_0" << "!" << "queue" << "!" << "decodebin" << "!" << "audioconvert" << "!"
             << "audioresample" << "!" << "opusenc" << "bitrate=" + QString::number(Keys::kVideoShrinkAudioBitrate)
             << "!" << "m.";

    auto *proc = new QProcess(this);
    item.shrink = proc;
    const qint64 durationMs = info.durationMs;
    auto done = [this, proc, in, out, source, stem, w, h, durationMs](bool ok) {
        QFile::remove(source);
        bool failed = false;
        for (Outgoing &o : m_outgoing) {
            if (o.shrink != proc)
                continue;
            o.shrink = nullptr;
            const qint64 size = QFileInfo(out).size();
            if (ok && size > 0 && size < QFileInfo(in).size()) {
                o.cmd.insert("path", out);
                o.cmd.insert("mime", QStringLiteral("video/webm"));
                o.cmd.insert("w", w);
                o.cmd.insert("h", h);
                o.cmd.insert("duration_ms", durationMs);
                // the stripped copy is not needed any more
                if (in != o.original)
                    QFile::remove(in);
                // the frame from the original, which thumbnaild-video surely
                // reads (a new JPEG, nothing of the file's metadata in it)
                prepareVideo(o, stem, o.original);
            } else {
                QFile::remove(out);
                if (!ok) {
                    failed = true;
                    // not the tool's own output: it names the video's file
                    qWarning() << "video not made smaller:" << proc->exitStatus() << proc->exitCode()
                               << proc->errorString();
                }
                prepareVideo(o, stem, in);
            }
            break;
        }
        proc->deleteLater();
        emit shrinkingChanged();
        if (failed)
            emit errorOccurred(QStringLiteral("send_file"), QStringLiteral("the video could not be made smaller, it goes as it is"));
        sendInOrder();
    };
    connect(proc, static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(&QProcess::finished), this,
            [done](int code, QProcess::ExitStatus status) { done(status == QProcess::NormalExit && code == 0); });
    connect(proc, &QProcess::errorOccurred, this, [done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            done(false);
    });
    // progressreport's lines: "progressreport0 (00:00:05): 5 / 60 seconds ( 8.3 %)"
    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
        static const QRegularExpression seconds(QStringLiteral("(\\d+) / (\\d+) seconds"));
        int percent = -1;
        while (proc->canReadLine()) {
            const QRegularExpressionMatch m = seconds.match(QString::fromLatin1(proc->readLine()));
            if (m.hasMatch() && m.captured(2).toInt() > 0)
                percent = qBound(0, m.captured(1).toInt() * 100 / m.captured(2).toInt(), 100);
        }
        for (Outgoing &o : m_outgoing) {
            if (o.shrink == proc && percent >= 0 && o.percent != percent) {
                o.percent = percent;
                emit shrinkingChanged();
            }
        }
    });
    proc->start(QLatin1String(Keys::kVideoShrinkTool), args);
    const qint64 limit = durationMs * Keys::kVideoShrinkFactor + Keys::kVideoShrinkSlackMs;
    QTimer::singleShot(int(qMin(limit, qint64(std::numeric_limits<int>::max()))), proc, [proc]() { proc->kill(); });
    emit shrinkingChanged();
    return true;
}

void Media::videoStripped(int id, bool ok, const QString &out, const QString &stem)
{
    for (int i = 0; i < m_outgoing.size(); ++i) {
        if (m_outgoing.at(i).strip != id)
            continue;
        if (ok) {
            m_outgoing[i].strip = 0;
            m_outgoing[i].cmd.insert("path", out);
            if (!shrinkVideo(m_outgoing[i], stem))
                prepareVideo(m_outgoing[i], stem, out);
        } else {
            // never the original instead: it says what the setting keeps back
            // (a format Mp4.h does not know, a damaged file, a full disk)
            m_outgoing.removeAt(i);
            emit errorOccurred(QStringLiteral("send_file"),
                               QStringLiteral("the video's metadata could not be removed, it was not sent"));
        }
        break;
    }
    sendInOrder();
}

// videos go out the way other clients send them: with their size, their
// length and a frame as thumbnail, so the other side shows a preview
void Media::prepareVideo(Outgoing &item, const QString &stem, const QString &frameFrom)
{
    QVariantMap &cmd = item.cmd;
    const QString path = cmd.value("path").toString();
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        const Mp4::Info info = Mp4::read(file);
        if (info.width > 0 && info.height > 0) {
            cmd.insert("w", info.width);
            cmd.insert("h", info.height);
        }
        if (info.durationMs >= 0)
            cmd.insert("duration_ms", info.durationMs);
    }

    const QString thumbPath = stem + "-thumb.jpg";
    auto *frame = new QProcess(this);
    item.frame = frame;
    auto done = [this, frame, thumbPath](bool ok) {
        for (Outgoing &o : m_outgoing) {
            if (o.frame != frame)
                continue;
            o.frame = nullptr;
            const QImage thumb(thumbPath);
            if (ok && !thumb.isNull()) {
                o.cmd.insert("thumb_path", thumbPath);
                o.cmd.insert("thumb_w", thumb.width());
                o.cmd.insert("thumb_h", thumb.height());
                o.cmd.insert("blurhash", QString::fromLatin1(Blurhash::encodeFor(thumb)));
            } else {
                QFile::remove(thumbPath);
            }
            break;
        }
        frame->deleteLater();
        sendInOrder();
    };
    connect(frame, static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(&QProcess::finished), this,
            [done](int code, QProcess::ExitStatus status) { done(status == QProcess::NormalExit && code == 0); });
    // a crash or a kill ends in finished too; a helper that never started does not
    connect(frame, &QProcess::errorOccurred, this, [done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            done(false);
    });
    // upright (the helper reads the rotation), within the picture thumbnail's box
    frame->start(QLatin1String(Keys::kVideoFrameTool),
                 { "-w", QString::number(Keys::kThumbEdge), "-h", QString::number(Keys::kThumbEdge),
                   "-o", thumbPath, frameFrom });
    QTimer::singleShot(Keys::kVideoFrameMs, frame, [frame]() { frame->kill(); });
}

void Media::sendInOrder()
{
    while (!m_outgoing.isEmpty() && !m_outgoing.first().frame && !m_outgoing.first().strip
           && !m_outgoing.first().shrink)
        emit command(m_outgoing.takeFirst().cmd);
}

void Media::sendVoice(const QString &roomId, const QString &path, qint64 durationMs, const QString &caption,
                      const QString &replyTo)
{
    QSet<QString> waiting{ path };
    for (const Outgoing &o : m_outgoing)
        waiting << o.cmd.value("path").toString() << o.cmd.value("thumb_path").toString();
    sweepOutgoing(waiting);
    QVariantMap cmd{{"cmd", "send_file"}, {"room_id", roomId}, {"path", path}, {"voice", true}, {"duration_ms", durationMs}};
    if (!caption.isEmpty())
        cmd.insert("caption", caption);
    if (!replyTo.isEmpty())
        cmd.insert("reply_to", replyTo);
    m_outgoing.append({ cmd, nullptr });
    sendInOrder();
}

void Media::getMedia(const QString &roomId, const QString &eventId, bool thumb, int index)
{
    // a message still on its way has no event id yet: nothing to fetch
    // ("leading sigil is incorrect or missing" from the core otherwise)
    if (!isEventId(eventId)) {
        qWarning() << "media: no event id yet, nothing fetched";
        return;
    }
    QVariantMap cmd{{"cmd", "get_media"}, {"room_id", roomId}, {"event_id", eventId}, {"thumb", thumb}};
    if (index >= 0)
        cmd.insert("index", index);
    emit command(cmd);
}

bool Media::isEventId(const QString &eventId)
{
    return eventId.startsWith(QLatin1Char('$'));
}

QString Media::stagingRoot()
{
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QLatin1Char('/') + QLatin1String(Keys::kSaveStagingDir);
}

void Media::exportMedia(const QString &roomId, const QString &eventId, int index)
{
    if (!isEventId(eventId)) {
        qWarning() << "media: no event id yet, nothing saved";
        return;
    }
    // a folder of its own: two saves of one name never meet there
    const QString dir = ShareCopy::freshDir(stagingRoot());
    if (dir.isEmpty()) {
        emit errorOccurred(QStringLiteral("get_media"), QStringLiteral("no staging folder"));
        return;
    }
    QVariantMap cmd{{"cmd", "get_media"}, {"room_id", roomId}, {"event_id", eventId}, {"thumb", false}, {"dest_dir", dir}};
    if (index >= 0)
        cmd.insert("index", index);
    emit command(cmd);
}

void Media::exported(const QString &eventId, const QString &path, bool voice)
{
    placeSaved(-1, eventId, path, voice, false);
}

void Media::autoSaved(int account, const QString &eventId, const QString &path, bool voice)
{
    // the check a file to open passes (audit UC5): anything else is not
    // saved by itself
    if (!OpenCheck::mayOpen(path)) {
        qInfo() << "auto save: refused by the opening check, not saved";
        QFile::remove(path);
        QDir().rmdir(QFileInfo(path).absolutePath());
        return;
    }
    placeSaved(account, eventId, path, voice, true);
}

void Media::placeSaved(int account, const QString &eventId, const QString &path, bool voice, bool autoSaved)
{
    QVariantMap cmd{{"cmd", "place_saved"}, {"path", path},
                    {"dest_dir", SaveFolder::folder(SaveFolder::kindOf(path, voice))}, {"event_id", eventId}};
    if (autoSaved)
        cmd.insert("auto", true);
    if (account >= 0)
        cmd.insert("account", account);
    emit command(cmd);
}

