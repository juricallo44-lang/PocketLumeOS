// MusicWorker — cover thumbnails and lyrics for the Music app, loaded off the
// UI task by one low-priority task on core 0 (below the audio task).
//
// Covers: art() / show() look in a RAM cache (PSRAM) of square RGB565
// thumbnails per size; on a miss the request is queued (newest first) and
// the task reads the picture (embedded or the folder image), decodes it with
// the Browser's WebImage decoder, crops it to a square, scales it to the exact
// size and keeps a copy on the SD card (/sd/music/.thumbs) for the next time.
// A finished thumbnail posts EventType::MusicArt (i0 = track id, i1 = ArtSize).
// A cover widget showing a thumbnail pins it, so the cache never frees pixels
// an image still draws. Each size has a hard cap; a thumbnail with no room
// (every one of its size on screen) is not decoded again until one is
// released, so long lists release the covers of rows far off screen.
//
// Lyrics: loadLyrics() looks for <name>.lrc beside the file, then
// <root>/music/lyrics/<name>.lrc, then <name>.txt (up to 64 KB), and posts
// EventType::MusicLyrics (i0 = track id); takeLyrics() hands the text over.
//
// Everything here except the task runs on the UI task.
#pragma once
#include <lvgl.h>
#include <stdint.h>

enum class ArtSize : uint8_t { Row = 48, Media = 96, Grid = 144, Cover = 180 };

namespace MusicWorker {

void begin(); // starts the task (idempotent)
// Cached thumbnail or nullptr (then the decode is queued unless it failed before).
// The pixels stay valid until the next art()/show() call that has to evict; to
// keep showing them, use show().
const lv_img_dsc_t *art(int trackId, ArtSize s);
// Shows trackId's cover in an MStyle::cover() widget (placeholder until it is ready)
// and pins it while the widget shows it.
void show(lv_obj_t *cover, int trackId, ArtSize s);
void release(lv_obj_t *cover);                        // back to the placeholder, unpinned (a row far off screen)
bool showing(lv_obj_t *cover);                        // pins a thumbnail now
void keepOnly(const int *trackIds, int n, ArtSize s); // drop queued requests for rows no longer visible
void loadLyrics(int trackId);                         // posts MusicLyrics when done
// After MusicLyrics: the text (heap_caps_free it) and its kind: 1 synced (LRC),
// 0 plain, -1 none (returns nullptr). nullptr too when trackId isn't the latest request.
char *takeLyrics(int trackId, int &kind);
void clearMemory(); // on app destroy: free the RAM thumbnails no widget shows (disk cache stays)

} // namespace MusicWorker
