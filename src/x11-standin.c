/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A stand-in for libX11.so.6, for native calls (core rtc.rs, docs/CALLS.md
 * "Native calls"). WebRTC's Linux audio device opens an X display as it
 * starts (typing detection), through LiveKit's lazy X11 stub, and that stub
 * aborts the whole process when it cannot dlopen("libX11.so.6"), as on
 * SailfishOS, which has no X11 (Rustrx was gone at a call's first sound,
 * 2026-12-04). The core loads this file by its path before the audio device
 * starts; its soname is libX11.so.6, so the stub's dlopen gets it, and its
 * answer "no display" turns typing detection off. Built by the spec with
 * the SDK's compiler, installed next to librustrx.so under its own name: it
 * never stands in for a real libX11 anywhere else.
 */
#include <string.h>

void *XOpenDisplay(const char *name)
{
    (void)name;
    return 0;
}

int XCloseDisplay(void *display)
{
    (void)display;
    return 0;
}

int XQueryKeymap(void *display, char keys[32])
{
    (void)display;
    memset(keys, 0, 32);
    return 1;
}
