// Launcher — home screen in the user's reference style: a header with the
// big clock, a status subtitle and a round lock button; pages of 3x4
// rounded-square tiles (orange accent tiles mixed with slate tiles, white
// line icons, labels underneath); page dots; and a dock with four favourites.
// Tap launches, long-press shows an info toast. Unread badges on Phone,
// Messages, Mail and Reminders.
#pragma once
#include <lvgl.h>

namespace Launcher {
void begin(lv_obj_t *parent, void (*onLock)()); // parent = main screen; occupies y 28..460
void setVisible(bool on);
bool visible();
void refresh();       // clock, subtitle, badges (called every second by the shell)
void showPage(int page, bool anim);
void reloadApps();    // rebuild app grid after pinning/unpinning SD .bin apps
} // namespace Launcher
