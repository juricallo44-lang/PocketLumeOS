// MediaCard — what MediaSession says is playing, as one row: cover (or a note
// on an accent square), title, subtitle, previous / play-pause / next, and a
// thin progress line for files. Used by the Control Center tile and the lock
// screen card. The buttons only send MediaSession commands; the card opens
// nothing unless the caller passes onOpen. UI task only.
#pragma once
#include <lvgl.h>

#include "Widgets.h"

namespace MediaCard {

struct Opts {
  lv_coord_t cover;  // cover side in px (at most MediaSession::kCover)
  bool progress;     // show the progress line for files
  Ui::Cb onOpen;     // tapping the cover or the text; nullptr = no action
  void *ud;
};

lv_obj_t *create(lv_obj_t *parent, const Opts &o); // a full-width card; the caller sizes and styles it further
void update(lv_obj_t *card);                       // texts, buttons and cover when MediaSession changed; progress always
bool hasMedia();                                   // MediaSession has a source

} // namespace MediaCard
