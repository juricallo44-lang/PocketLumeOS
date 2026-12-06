// MusicTags — saves edited MP3 tags (title, artist, album, album artist,
// genre, year, track, cover) without damaging the file: the new ID3v2.3 tag
// is written over the old one when it fits, else the file is rewritten to
// "<path>.tmp", checked, and only then put in place of the original.
//
// The work runs on a background task (core 0, low priority, the FS lock taken
// per file operation). A track that is playing is stopped first and started
// again at the same position afterwards. When done, the library shows the new
// tags (no rescan) and EventType::MusicTagsSaved is posted to the UI with
// i0 = track id and i1 = 0 (saved) or a negative error code (errorText).
//
// save(), busy() and errorText() run on the UI task.
#pragma once
#include <stdint.h>

#include "os_logic/id3write.h"

namespace MusicTags {

// False when a save is already running or the track is not an MP3.
bool save(int id, const oslogic::TagEdit &edit);
bool busy();
const char *errorText(int32_t code);

} // namespace MusicTags
