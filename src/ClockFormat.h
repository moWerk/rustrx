// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RUSTRX_CLOCKFORMAT_H
#define RUSTRX_CLOCKFORMAT_H

#include <QString>
#include <QVariant>

// The phone's 12 or 24 hour clock, as Settings > Time and date sets it and
// the status bar's clock follows: dconf /sailfish/i18n/lc_timeformat24h,
// "24" or "12" (a string). Not set, or anything else: 24 hours, Rustrx's
// format before it followed the setting.
namespace ClockFormat {

static const char kKey[] = "/sailfish/i18n/lc_timeformat24h";

inline bool is24(const QVariant &setting)
{
    return setting.toString() != QLatin1String("12");
}

// the pattern for QLocale::toString (AP: the locale's AM/PM)
inline QString pattern(bool hours24)
{
    return hours24 ? QStringLiteral("HH:mm") : QStringLiteral("h:mm AP");
}

} // namespace ClockFormat

#endif
