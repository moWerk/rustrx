# SPDX-License-Identifier: GPL-3.0-or-later
"""The pill for a photo or video just taken (the author, 12-19): in every
room above the message field, in the unread pill's look, offered within a
minute of the camera saving it and looked at every 10 s while shown. A tap
opens the confirmation page (ConfirmSendPage) with the photo and the
field's text as the caption; "Add more" there (a button above Send, and
both in the pulley, Send nearest the finger) adds pictures or videos from
the gallery pickers, shown as a thumbnail grid, and Send sends them all as
one gallery message. Sent or dropped by the cross, it is not offered again.
Planted-bugs: the room page without offersNewMedia; the pill sending at
once; Send first in the pulley list (farthest from the finger); the
confirmation page sending a queue as separate messages; the caption not
taken out of the composer; no newMediaGone check; the check timer's
interval changed."""

from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def body(src, start):
    f = src[src.index(start):]
    return f[:f.index("\n    }\n")]


def test_rooms_offer_the_new_media():
    assert "offersNewMedia: true" in read("qml/pages/RoomPage.qml")


def test_the_pill_opens_the_confirmation_and_is_not_offered_twice():
    c = read("qml/components/Composer.qml")
    assert "onClicked: composer.openNewMedia()" in c
    opening = body(c, "function openNewMedia(")
    assert 'Qt.resolvedUrl("../pages/ConfirmSendPage.qml")' in opening
    assert "composer: composer, addMore: true" in opening
    assert "sendFile" not in opening
    assert "app.newMediaGone = path" in body(c, "function newMediaSent(")
    assert "m.path !== app.newMediaGone" in c
    assert "app.newMediaGone = newMedia.path" in body(c, "function dropNewMedia(")
    assert "onClicked: composer.dropNewMedia()" in c


def test_the_pill_looks_like_the_unread_pill():
    c = read("qml/components/Composer.qml")
    pill = c[c.index("id: newMediaPill"):]
    pill = pill[:pill.index("id: newMediaLabel")]
    assert "radius: height / 2" in pill
    assert "Theme.rgba(Theme.highlightBackgroundColor, Theme.opacityHigh)" in pill


def test_a_minute_old_checked_every_ten_seconds():
    assert "static const qint64 kNewMediaAgeMs = 60 * 1000;" in read("src/Keys.h")
    assert "readonly property int newMediaCheckMs: 10000" in read("qml/singletons/Tunables.qml")
    c = read("qml/components/Composer.qml")
    assert "interval: Tunables.newMediaCheckMs" in c
    assert "running: !!composer.newMedia && Qt.application.active" in c


def test_the_confirmation_sends_the_queue_as_one_gallery_with_the_caption():
    p = read("qml/pages/ConfirmSendPage.qml")
    send = body(p, "function send(")
    assert "page.composer.takeCaption()" in send
    assert "page.composer.newMediaSent(page.files[0])" in send
    assert "rustrx.shareGalleryTo(page.account, page.roomId, page.files, caption)" in send
    cpp = read("src/Rustrx.cpp")
    gallery = cpp[cpp.index("void Rustrx::shareGalleryTo("):]
    gallery = gallery[:gallery.index("\n}\n")]
    assert "m_media->sendGallery(roomId, files, text, QString(), key, false)" in gallery


def test_add_more_above_send_and_send_nearest_in_the_pulley():
    p = read("qml/pages/ConfirmSendPage.qml")
    buttons = p[p.index("    buttons: ["):]
    assert buttons.index('qsTrId("rustrx-bt-add-more")') < buttons.index('qsTrId("rustrx-bt-send")')
    menu = p[p.index("    PullDownMenu {"):]
    menu = menu[:menu.index("\n    }\n")]
    # the last item of a pull-down menu is the one nearest the finger
    assert menu.index('qsTrId("rustrx-bt-add-more")') < menu.index('qsTrId("rustrx-bt-send")')
    assert "flickable: page.flickable" in menu


def test_several_pictures_and_videos_show_as_a_grid():
    p = read("qml/pages/ConfirmSendPage.qml")
    assert "readonly property bool showGrid: files.length > 1 && allMedia(files)" in p
    # a share's files come from C++: no Array methods on them
    assert "files.every(" not in p and "files.slice(" not in p
    grid = p[p.index("id: thumbGrid"):]
    grid = grid[:grid.index("        },\n")]
    assert "columns: 3" in grid
    assert 'mimeType: page.isVideo(modelData) ? "video/mp4" : "image/jpeg"' in grid
    assert "visible: page.isVideo(modelData)" in grid
