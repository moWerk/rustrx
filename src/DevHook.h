// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RUSTRX_DEVHOOK_H
#define RUSTRX_DEVHOOK_H

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// The dev D-Bus hook (Rustrx::dev, answered only while the "dev-commands"
// file is in the data folder) takes exactly the requests the test tooling
// sends (tools/test/*.sh and the call tests): nothing else, so a new core
// command is never reachable through it by accident (audit S4; before, a
// refused list missed send_file, get_media and others).
//
// One kind per request, each with the keys it may carry:
//   {"quit": true}                       a clean exit before an install
//   {"state": true}, {"rooms": true}     what the app shows, read only
//   {"memory": true, "trim"}             the process's memory, the GPU mappings and
//                                        the window's textures (MemProbe.h); with
//                                        "trim": true, malloc_trim(0) and the figures after
//   {"ui": activate|open_room|settings|back|verify_notice|show_account|add_account|message_search,
//    "room_id", "tab", "account", "token", "term" and "open" (message_search: TEST ONLY, the search
//    across rooms with that term, the result at row "open" opened once every answer is in;
//    room_search: TEST ONLY, the room "room_id" opened and its own search with "term" (and
//    with "until", a day's start in ms, searching back to that day as a picked date does);
//    show_event: TEST ONLY, the inbox tap's landing (app.showEvent) on the result at row "open" of
//    the search across rooms on the stack; join_page: TEST ONLY, the join page searching "term" (blank:
//    looking through the directories), in the directory of "server" if given; room_info: the room's settings page; room_tags: TEST ONLY, the
//    room's Tags page, with "term" that tag put on ("on": false takes it off); tag_filter: TEST ONLY,
//    the filter by tag's page, with "term" the filter set to it ("" ends it) and the filter menu open;
//    live_location: TEST ONLY, the room "room_id" and its live
//    location page, with "minutes" the share started as Share does; live_stop: TEST ONLY, Stop, with
//    "room_id" the stop of the share there, also one an earlier run left on; crypto_page: TEST ONLY
//    (0.9.1), "page" one of user, devices, own_qr, scan, search, members, and since 0.9.3 push_rules,
//    check_notifications, hidden_lists, join_allow, space_levels, permissions, register, reset_password
//    (pages only: each acts on a tap, as when opened by hand; reset_password asks the server at once,
//    read only) (with "props" for it),
//    remove_others (the Devices page's pulley entry), jump (a settings item by "file" and "key"));
//    export_chat: TEST ONLY (0.9.3), the room's Export chat page, started, "on": false without media;
//    new_media: TEST ONLY (0.9.5), "page": confirm, the open room's pill tapped (its confirmation page),
//    more, its "Add more" choice, or add, "file" queued on the confirmation page as "Add more" queues a pick; never sends}
//   {"login": "password", "user", "password", "homeserver", "token"}   a login on the shown account (tests with a local server)
// The two that add an account (ui add_account, login) also need "token":
// the text in the dev-commands file, at least kMinToken characters. An
// empty file, the one `touch` makes, opens neither (audit IPC8): only a
// caller that can read Rustrx's data folder can add an account.
//   {"voip": place|answer|hangup|camera|switch|hold|status, "room_id", "invitee", "tone", "aec", "speaker",
//    "video" (place a video call), "camera" (answer with it), "on" (camera, hold), "pattern" (a test picture),
//    TEST ONLY for the next call: "wave" (the tone's: sine, ticks, pink-noise), "play_ms" and
//    "queue_ms" (the player's buffer and queue), "fast": false (the call stays on the policy's
//    sink, CallRoute)}
//   {"rtc": direct|answer|hangup|mute|hold|status, "room_id", "on"}   TEST ONLY: a native call
//    (NativeCall.h) driven from a shell (review 13): direct as "Direct Matrix call" does it (the
//    pick, then native or classic), answer joins the room's call, mute with "on", hold with "on"
//   {"cmd": call_start, "room_id", "voice", "skip_lobby"}, {"cmd": refresh_rooms}
//   {"cmd": dev_ring, "room_id"}         TEST ONLY: a made-up classic call rings
//                                        (the core's dev_ring), in every process
namespace DevHook {

static const int kMinToken = 16;

// why the request is refused, or "" when it is one of those; `token` is
// the dev-commands file's text, trimmed
inline QString refusal(const QVariantMap &req, const QString &token = QString())
{
    struct Kind { const char *key; QStringList values; QStringList keys; };
    static const QList<Kind> kinds{
        { "quit", {}, {} },
        { "state", {}, {} },
        { "rooms", {}, {} },
        { "memory", {}, { "trim" } },
        { "ui", { "activate", "open_room", "settings", "back", "verify_notice", "show_account", "add_account", "message_search",
                  "room_search", "show_event", "join_page", "room_info", "room_tags", "tag_filter", "live_location", "live_stop",
                  "crypto_page", "export_chat", "new_media" },
          { "room_id", "tab", "account", "token", "term", "open", "on", "server", "minutes", "page", "file", "key", "props", "until" } },
        { "login", { "password" }, { "user", "password", "homeserver", "token" } },
        { "voip", { "place", "answer", "hangup", "camera", "switch", "hold", "status" },
          { "room_id", "invitee", "tone", "aec", "speaker", "video", "camera", "on", "pattern", "wave", "play_ms", "queue_ms", "fast" } },
        { "rtc", { "direct", "answer", "hangup", "mute", "hold", "status" }, { "room_id", "on" } },
    };
    // core commands, each with its own keys
    static const QMap<QString, QStringList> commands{
        { "call_start", { "room_id", "voice", "skip_lobby" } },
        { "refresh_rooms", {} },
        // TEST ONLY: a ring with nobody to call (core/src/core/call.rs, dev_ring)
        { "dev_ring", { "room_id" } },
    };
    QStringList found;
    for (const QString &k : req.keys()) {
        bool isKind = k == QLatin1String("cmd");
        for (const Kind &d : kinds)
            isKind = isKind || k == QLatin1String(d.key);
        if (isKind)
            found << k;
    }
    if (found.size() != 1)
        return found.isEmpty() ? QStringLiteral("unknown request") : QStringLiteral("more than one request");
    const QString kind = found.first();
    QStringList keys;
    if (kind == QLatin1String("cmd")) {
        const QString cmd = req.value(kind).toString();
        if (!commands.contains(cmd))
            return QStringLiteral("not a dev command: ") + cmd;
        keys = commands.value(cmd);
    } else {
        for (const Kind &d : kinds) {
            if (kind != QLatin1String(d.key))
                continue;
            if (!d.values.isEmpty() && !d.values.contains(req.value(kind).toString()))
                return QStringLiteral("not a dev request: ") + kind + QLatin1Char(' ') + req.value(kind).toString();
            keys = d.keys;
        }
    }
    for (const QString &k : req.keys())
        if (k != kind && !keys.contains(k))
            return QStringLiteral("not a key of ") + kind + QStringLiteral(": ") + k;
    const bool addsAccount = kind == QLatin1String("login")
            || (kind == QLatin1String("ui") && req.value(kind).toString() == QLatin1String("add_account"));
    if (addsAccount && (token.size() < kMinToken || req.value(QStringLiteral("token")).toString() != token))
        return QStringLiteral("needs the token in the dev-commands file: ") + kind;
    return QString();
}

}

#endif
