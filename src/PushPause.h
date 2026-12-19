// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RUSTRX_PUSHPAUSE_H
#define RUSTRX_PUSHPAUSE_H

// Whether an account's sync may pause while the app is out of front
// (Rustrx::pushPauseWanted, #8): only with the switch on (Settings > App >
// Notifications), logged in, the sliding sync, a window of its own (the
// stand-in and a push-woken process never pause) and push registered.
namespace PushPause {

inline bool wanted(bool switchOn, bool loggedIn, bool classicSync, bool windowless, bool pushRegistered)
{
    return switchOn && loggedIn && !classicSync && !windowless && pushRegistered;
}

}

#endif
