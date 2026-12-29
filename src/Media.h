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
#ifndef MEDIA_H
#define MEDIA_H

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QSize>
#include <QThreadPool>
#include <QString>
#include <QVariantMap>

#include <atomic>

class QProcess;
class QSettings;

// Files in and out: pictures and recordings to send (prepared in the
// outgoing cache folder), avatars, media to fetch or save (into the
// folder for its kind, SaveFolder.h),
// and the custom emoji's cached pictures. Its commands go to the core
// through Rustrx (the command signal), which shows its API as its own.
class Media : public QObject
{
    Q_OBJECT

public:
    // settings: Rustrx's, which outlives every use here
    Media(QSettings *settings, QObject *parent = nullptr);
    ~Media() override;

    // a file:// URL as a local path; a path stays as it is
    static QString localPath(const QString &path);

    bool downscaleImages() const;
    void setDownscaleImages(bool on);
    // what goes out of a picture or video before it is sent: 0 nothing,
    // 1 the place, 2 all metadata (Keys::kMetadataLevel)
    // (2 in restricted mode, setRestricted; the chosen level is kept)
    int metadataLevel() const;
    void setMetadataLevel(int level);
    void setRestricted(bool on);
    // videos sent smaller: 0 as they are, 1 to 4 Large to Tiny (Keys::kVideoTierEdge)
    int videoTier() const;
    void setVideoTier(int tier);
    // the rooms with a video being made smaller: room id -> percent done
    // (-1 not known yet); shrinkingChanged when it changes
    QVariantMap shrinking() const;

    // a custom emoji's cached picture (file://), or "" while it is fetched
    // (emoteReady follows)
    QString emotePath(const QString &mxc);
    // the core's `emote` event: the picture is in the media folder
    void emoteArrived(const QString &mxc, const QString &path);
    // the media folder was cleared, or the account logged out
    void clearEmotes();

    // account: another account's room (a share, Rustrx::shareTo); -1 the shown one's
    // spoiler: a picture or video covered until tapped (MSC4193)
    // gallery: an item of the gallery message of that id (sendGallery), its
    // place in it galleryIndex
    void sendFile(const QString &roomId, const QString &path, const QString &caption,
                  const QString &threadRoot, int account = -1, bool spoiler = false,
                  const QString &gallery = QString(), int galleryIndex = -1);
    // pictures and videos as one gallery message each kGalleryMaxItems
    // (MSC4274), the caption on the first: each prepared as sendFile does,
    // then "send_gallery" once they went to the core, in the same order
    void sendGallery(const QString &roomId, const QStringList &paths, const QString &caption,
                     const QString &threadRoot, int account = -1, bool spoiler = false);
    void sendVoice(const QString &roomId, const QString &path, qint64 durationMs,
                   const QString &caption, const QString &replyTo = QString());
    void setRoomAvatar(const QString &roomId, const QString &path);
    void setOwnAvatar(const QString &path);
    void setOwnRoomAvatar(const QString &roomId, const QString &path);
    // a picture into the user's own emoji (or `pack`: room_id, state_key,
    // type) under the shortcode: square, small (EmojiPicture.h), then the
    // core's add_user_emote_file
    void addEmojiFrom(const QString &path, const QString &shortcode, const QVariantMap &pack = QVariantMap());
    // where the crop dialog writes its square (the outgoing folder); away
    // once the dialog is destroyed
    QString emojiCropPath() const;
    void dropEmojiCrop(const QString &path);
    // whether the crop dialog's square decodes, read off the GUI thread
    // (a crop of a photo is megapixels); answered by emojiCropChecked
    void checkEmojiCrop(const QString &path);
    // index: a gallery message's item (-1 the event's own file)
    void getMedia(const QString &roomId, const QString &eventId, bool thumb, int index = -1);
    // a copy for other apps: staged by the core (a folder of its own under
    // stagingRoot), then placed into the folder for its kind (placeSaved)
    void exportMedia(const QString &roomId, const QString &eventId, int index = -1);
    // where saved files wait to be placed (the cache's kSaveStagingDir)
    static QString stagingRoot();
    // an event's id ("$..."): a message still on its way has none yet (its
    // row's id is empty, or a transaction id), and nothing is fetched for it
    static bool isEventId(const QString &eventId);
    // the core's `media` event of an export: the staged file placed
    void exported(const QString &eventId, const QString &path, bool voice);
    // the core's `auto_saved` (account's core): placed where OpenCheck
    // allows it, else deleted
    void autoSaved(int account, const QString &eventId, const QString &path, bool voice);

signals:
    void command(const QVariantMap &cmd);
    void errorOccurred(const QString &cmd, const QString &message);
    void emoteReady(const QString &mxc, const QString &path);
    // error: "" when the square decodes
    void emojiCropChecked(const QString &path, const QString &error);
    void settingsChanged();
    void shrinkingChanged();

private slots:
    // a video copy's stripping (VideoStrip, off the GUI thread) ended
    void videoStripped(int id, bool ok, const QString &out, const QString &stem);
    // a crop's square checked (CropCheck, off the GUI thread)
    void cropChecked(const QString &path, const QString &error);
    void removeFile(const QString &path);

private:
    // restricted mode (Rustrx::applyRestricted): all metadata goes
    bool m_restricted = false;
    // an avatar picture upright, at most 512 px, in the cache; its path and size
    QString prepareAvatar(const QString &path, const QString &cmd, QSize *size);
    // files go to the core in the order they were sent; one waiting for its
    // video's smaller or stripped copy or its frame holds back those after it
    struct Outgoing {
        QVariantMap cmd;
        QProcess *frame = nullptr;
        int strip = 0;   // the stripping's id while it runs
        QProcess *shrink = nullptr;
        int percent = -1;   // how far the shrinking is
        QString original = QString();   // a video's own file, for its frame
    };
    // the video in item's command (the original or its stripped copy) made
    // smaller as videoTier says, into a WebM; false when it goes as it is
    // (tier 0, no MP4 header to size it by, already small enough)
    bool shrinkVideo(Outgoing &item, const QString &stem);
    // a video's size and length into item's command, and a frame taken from
    // frameFrom: the command waits in the queue until the frame is there (or not)
    void prepareVideo(Outgoing &item, const QString &stem, const QString &frameFrom);
    void sendInOrder();
    QList<Outgoing> m_outgoing;
    int m_lastStrip = 0;
    int m_lastVideo = 0;
    int m_lastGallery = 0;
    // copying a video takes seconds; m_cancel stops a running one at quit
    // (~Media), whose wait is then one chunk's
    QThreadPool m_strips;
    std::atomic<bool> m_cancel{ false };

    // the staged file into the folder for its kind (the core's place_saved);
    // account -1: the shown one's
    void placeSaved(int account, const QString &eventId, const QString &path, bool voice, bool autoSaved);

    QSettings *m_settings;
    QHash<QString, QString> m_emotePaths;
    QSet<QString> m_emotesAsked;
};

#endif
