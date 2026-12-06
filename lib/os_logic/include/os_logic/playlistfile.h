// Radio playlist files (.m3u / .pls): spot one, and take its first stream URL.
// Pure C++17, no allocations.
#pragma once
#include <stddef.h>

namespace oslogic {

// .m3u/.m3u8/.pls name, or audio/x-mpegurl, audio/mpegurl, audio/x-scpls (contentType may be null).
bool looksLikePlaylist(const char *url, const char *contentType);
// First http(s) URL in an M3U (a plain line) or a PLS (File1=...). The caller follows
// at most 3 nested playlists.
bool firstStreamUrl(const char *text, size_t len, char *out, size_t cap);

} // namespace oslogic
