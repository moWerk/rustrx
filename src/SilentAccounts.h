// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RUSTRX_SILENTACCOUNTS_H
#define RUSTRX_SILENTACCOUNTS_H

#include <QJsonArray>
#include <QJsonDocument>
#include <QString>

// "Notifications on this phone" off (App > Notifications): the accounts
// this phone shows nothing of, kept in the private settings file as a JSON
// list of user IDs (silentAccounts). Their calls do not ring and their
// push registration is taken off (Rustrx::applySilence); Service.qml keeps
// their message, invitation and request lines away.
namespace SilentAccounts {

inline bool isSilent(const QString &json, const QString &userId)
{
    if (userId.isEmpty())
        return false;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isArray())
        return false;
    for (const QJsonValue &v : doc.array())
        if (v.toString() == userId)
            return true;
    return false;
}

} // namespace SilentAccounts

#endif
