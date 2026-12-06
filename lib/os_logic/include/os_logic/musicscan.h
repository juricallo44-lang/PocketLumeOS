// Music indexer rules: which folders the scan enters, which files are music,
// and which picture in a folder is its album cover. Pure C++17.
#pragma once
#include <stdint.h>

namespace oslogic {

enum class MusicExt : uint8_t { None, Mp3, Wav, Aac, M4a };

MusicExt musicExt(const char *name); // case-insensitive extension; "._x.mp3" (macOS resource fork) -> None
// System and hidden folders: ".thumbs", "System Volume Information", "$RECYCLE.BIN", ".Trashes",
// ".Spotlight-V100", "LOST.DIR", and any name starting with '.'.
bool skipScanDir(const char *name);
int folderArtRank(const char *name); // cover.* 1, folder.* 2, front.* 3, album.* 4 (jpg/jpeg/png, any case), else 0

} // namespace oslogic
