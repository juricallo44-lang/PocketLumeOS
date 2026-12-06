# Music redesign, part 1: engine — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Everything under the new Music app that is not UI: spectrum, lyrics, AAC/M4A playback, internet radio streaming, whole-storage indexing with Recently added and folder covers, ID3 tag writing, and the MediaSession the shell will use.

**Architecture:** Pure logic goes in `lib/os_logic` with Unity tests run on the host. Device code extends `AudioService` (core 0 audio task), adds `RadioStream` (core 0 network task feeding a PSRAM ring) and `MediaSession` (UI-task state + command handler) in `lib/os_services`, and extends `MusicLibrary`/`MusicPlayer` in `lib/apps/Music`. The current Music UI keeps working on top of this until part 3 replaces it.

**Tech Stack:** PlatformIO, Arduino on ESP-IDF 5.5 (pioarduino 55.03.39), LVGL 8.3.11, libhelix MP3 (already in the framework), Helix AAC (new library dependency), Unity for native tests.

**Spec:** `docs/superpowers/specs/2026-12-06-music-player-redesign-design.md`

Parts 2 (`2026-12-06-music-2-shell.md`) and 3 (`2026-12-06-music-3-app.md`) build on this one.

## Global Constraints

- C++17, no exceptions, no RTTI; allocate with `new (std::nothrow)` or `heap_caps_malloc`.
- LVGL only on the UI task; other tasks talk to the UI through EventBus or published atomics.
- No blocking `delay()` outside `setup()`. No stubs or TODOs.
- Pure logic in `lib/os_logic` with native unit tests; tests live in `test/test_os_logic/test_<area>.cpp` with a `run<Area>Tests()` function called from `runAll()` in `test_main.cpp`; new headers are added to `os_logic/os_logic.h`.
- Compare `millis()` times as `(int32_t)(a - b)`.
- Checks before every commit: `pio run` (0 warnings from `lib/`, `src/`), `pio run -e stress`, `pio test -e native` (WinLibs g++ first on PATH), `pio run -t buildfs`, `~/.platformio/penv/Scripts/pio.exe run -d camera_node`.
- Saved data keeps loading: `/littlefs/music_lists.json`, NVS `music/eq`, `music/*` repeat/shuffle/fade.
- Flash the board only with the owner's yes, each time; read the MAC first (CYD `cc:68:c7:8c:83:ac`, COM10).
- Commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`; push finished, building work to `origin main` (other sessions commit to this folder too: stage only your own files, never force-push).

## Review Focus

1. A radio stream whose ICY metadata block boundary falls inside a TCP read: song titles must not leak into the audio as noise. (Task 3 test `test_icy_split_reads`.)
2. An `.m4a` whose `moov` atom is after a large `mdat` (common for files from phones): must still play and show tags. (Task 5 test `test_mp4_moov_after_mdat`.)
3. A tag edit on an MP3 whose old tag is ID3v2.4 or has no tag at all: the file must still play and keep its other frames. (Task 6 tests `test_id3w_from_v24`, `test_id3w_no_old_tag`.)
4. A folder name like `Music.old` or a file `._song.mp3` (macOS) must not stop or confuse the indexer. (Task 7 test `test_scan_skip_rules`.)
5. A station URL that answers with an HTML error page, or a `.pls` that points to another `.pls`: the radio must stop with a message, not hang. (Task 4 test `test_playlistfile_nested`, Task 10 device check.)

---

### Task 1: Spectrum analyser (os_logic)

**Files:**
- Create: `lib/os_logic/include/os_logic/spectrum.h`, `lib/os_logic/src/spectrum.cpp`
- Create: `test/test_os_logic/test_spectrum.cpp`; modify `test_main.cpp`, `os_logic.h`

**Interfaces:**
- Produces:
```cpp
namespace oslogic {
constexpr int kSpecBands = 32;
class Spectrum {
public:
  static constexpr int kN = 512;          // FFT size, Hann window
  void begin(uint32_t sampleRate);        // log band edges 50 Hz .. min(16 kHz, rate/2)
  void reset();                           // bands to 0, input cleared
  // Interleaved int16 PCM, channels 1 or 2 (mixed to mono). True when a new set of bands is ready.
  bool push(const int16_t *pcm, size_t frames, uint8_t channels);
  const uint8_t *bands() const;           // kSpecBands values 0..255 (dB scaled, attack fast, decay ~ -8/frame)
  int bandForHz(float hz) const;          // index of the band containing hz, -1 outside
};
}
```

- [ ] **Step 1: Write the failing tests** in `test_spectrum.cpp`:
  - `test_spectrum_sine_band`: rate 44100, 4 x 512 frames of a 1 kHz sine at amplitude 16000 → `argmax(bands()) == bandForHz(1000)`, and that band ≥ 180.
  - `test_spectrum_silence`: zeros for 8 x 512 frames → every band == 0.
  - `test_spectrum_fullscale`: 0 dBFS 3 kHz sine → peak band ≥ 230.
  - `test_spectrum_decay`: sine for 4 frames then silence for 1 frame → peak band > 0 and < its previous value.
  - `test_spectrum_stereo_mix`: same sine in both channels (channels = 2) gives the same peak band as mono.
  - `test_spectrum_band_edges`: `bandForHz(50) == 0`, `bandForHz(15000) == kSpecBands - 1`, `bandForHz(20) == -1`.
- [ ] **Step 2: Run** `pio test -e native -f test_os_logic` — expect compile failure (no `spectrum.h`).
- [ ] **Step 3: Implement** a radix-2 real FFT (float, in place, 512 points; precomputed twiddles and Hann window in the object). Magnitude → per band the max bin, `20*log10` scaled so -60 dBFS = 0 and 0 dBFS = 255.
- [ ] **Step 4: Run** `pio test -e native` — all tests pass.
- [ ] **Step 5: Commit** `os_logic: spectrum analyser (512-point FFT, 32 log bands)`.

### Task 2: LRC lyrics parser (os_logic)

**Files:** Create `lib/os_logic/include/os_logic/lrc.h`, `src/lrc.cpp`, `test/test_os_logic/test_lrc.cpp`; modify `test_main.cpp`, `os_logic.h`.

**Interfaces:**
- Produces:
```cpp
namespace oslogic {
struct LrcLine { uint32_t ms; uint32_t off; uint16_t len; }; // text = buffer + off, len bytes (not NUL-terminated)
// Timed lines sorted by ms (stable for equal times); [offset:+N] subtracts N ms (clamped at 0).
// Metadata tags ([ar:], [ti:], [al:], [by:], [length:]) are skipped. Returns the line count (0 = no timed lines).
int parseLrc(const char *text, size_t len, LrcLine *out, int max);
int lrcIndexAt(const LrcLine *lines, int n, uint32_t ms); // last line with ms <= t, -1 before the first
}
```
- [ ] **Step 1: Write the failing tests:**
  - `test_lrc_basic`: `"[00:01.50]One\n[00:03.00]Two\n"` → 2 lines, ms 1500 and 3000, texts "One", "Two".
  - `test_lrc_multi_stamps`: `"[00:05.00][00:01.00]Chorus"` → 2 lines at 1000 and 5000, both "Chorus".
  - `test_lrc_offset`: `"[offset:+500]\n[00:02.00]x"` → ms 1500; `"[offset:-250]..."` → 2250.
  - `test_lrc_formats`: `[01:02]`, `[01:02.3]`, `[01:02.345]` → 62000, 62300, 62345.
  - `test_lrc_tags_and_crlf`: `[ar:Someone]\r\n[00:00.10]A\r\n` → 1 line, text "A" (no `\r`).
  - `test_lrc_empty_and_index`: an empty-text timed line is kept (len 0); `lrcIndexAt` → -1 at 0 ms, last index at 1 h.
  - `test_lrc_plain_text`: `"just words\nno stamps"` → 0.
- [ ] **Step 2: Run** native tests — fail to compile.
- [ ] **Step 3: Implement** `parseLrc` / `lrcIndexAt` (binary search).
- [ ] **Step 4: Run** native tests — pass.
- [ ] **Step 5: Commit** `os_logic: LRC lyrics parser`.

### Task 3: ICY metadata reader (os_logic)

**Files:** Create `lib/os_logic/include/os_logic/icy.h`, `src/icy.cpp`, `test/test_os_logic/test_radio.cpp` (also used by Task 4); modify `test_main.cpp`, `os_logic.h`.

**Interfaces:**
- Produces:
```cpp
namespace oslogic {
class IcyReader {
public:
  void begin(uint32_t metaInt);                 // icy-metaint header value, 0 = stream has no metadata
  // Copies the audio bytes of `in` to `audioOut` (capacity >= len) and returns how many; metadata is consumed.
  size_t feed(const uint8_t *in, size_t len, uint8_t *audioOut);
  bool takeTitle(char *out, size_t cap);        // true once per new StreamTitle (UTF-8, up to 127 bytes)
};
bool parseStreamTitle(const char *meta, size_t len, char *out, size_t cap);
}
```
- [ ] **Step 1: Write the failing tests:**
  - `test_icy_no_meta`: metaInt 0 → output == input.
  - `test_icy_block`: metaInt 4; input `AAAA` + `\x02` + `StreamTitle='Hi';` padded to 32 bytes + `BBBB` → audio `AAAABBBB`, title "Hi".
  - `test_icy_split_reads`: the same bytes fed one byte at a time → identical audio and title.
  - `test_icy_zero_block`: length byte 0 → no title change, audio continues.
  - `test_icy_title_quotes`: `StreamTitle='It's Me - Band';StreamUrl='';` → "It's Me - Band".
  - `test_icy_same_title_once`: the same title twice → `takeTitle` true only once.
- [ ] **Step 2: Run** — fail. **Step 3: Implement.** **Step 4: Run** — pass.
- [ ] **Step 5: Commit** `os_logic: ICY stream metadata reader`.

### Task 4: Playlist files, station list, ADTS (os_logic)

**Files:** Create `os_logic/playlistfile.h/.cpp`, `os_logic/stations.h/.cpp`, `os_logic/adts.h/.cpp`; tests in `test_radio.cpp`.

**Interfaces:**
- Produces:
```cpp
namespace oslogic {
// playlistfile.h
bool looksLikePlaylist(const char *url, const char *contentType); // .m3u or .pls name, or audio/x-mpegurl, audio/mpegurl, audio/x-scpls
bool firstStreamUrl(const char *text, size_t len, char *out, size_t cap); // first http(s) URL in M3U or PLS (File1=)
// stations.h
constexpr int kMaxStations = 64;
struct Station { char name[48]; char url[200]; bool fav; bool builtIn; };
bool validStreamUrl(const char *url);            // http:// or https://, host present, < 200 chars, no spaces
class StationList {
public:
  int count() const; const Station &at(int i) const;      // order: favourites first, then insertion order
  int add(const char *name, const char *url, bool builtIn); // index, -1 when invalid, duplicate URL or full
  bool edit(int i, const char *name, const char *url);      // built-in stations cannot be edited
  bool remove(int i);                                       // built-in stations cannot be removed
  bool setFav(int i, bool on);
  bool move(int from, int to);                              // within the same group (fav / non-fav)
};
// adts.h
struct AdtsHeader { uint32_t rate; uint8_t channels; uint16_t frameLen; uint8_t profile; };
bool parseAdtsHeader(const uint8_t *h, size_t len, AdtsHeader &out); // needs 7 bytes
// Duration estimate for a .aac file: average frame length over the first frames, total size / that.
bool probeAdts(ReadAtFn rd, void *ctx, uint32_t fileSize, uint32_t &durationMs, uint32_t &bitrate, AdtsHeader &first);
}
```
- [ ] **Step 1: Write the failing tests:**
  - `test_playlistfile_m3u`: `"#EXTM3U\n#EXTINF:-1,X\nhttp://a/b\n"` → `http://a/b`.
  - `test_playlistfile_pls`: `"[playlist]\nFile1=https://s/x.mp3\nTitle1=Y\n"` → `https://s/x.mp3`.
  - `test_playlistfile_nested`: a `.pls` whose File1 is another `.pls` URL → that URL is returned (the caller follows at most 3 levels; see Task 10).
  - `test_playlistfile_none`: HTML text → false.
  - `test_stations_rules`: add valid, reject `ftp://x`, reject duplicate URL, favourites listed first, built-ins not editable/removable, 65th add returns -1.
  - `test_adts_header`: a real 7-byte header for 44.1 kHz stereo LC → rate 44100, channels 2, the expected frame length.
- [ ] **Step 2: Run** — fail. **Step 3: Implement.** **Step 4: Run** — pass.
- [ ] **Step 5: Commit** `os_logic: playlist files, station list, ADTS headers`.

### Task 5: M4A reader (os_logic)

**Files:** Create `os_logic/mp4meta.h/.cpp`, `test/test_os_logic/test_mp4.cpp` (with a small in-memory MP4 builder helper in the test file).

**Interfaces:**
- Consumes: `oslogic::ReadAtFn` (`mp3meta.h`).
- Produces:
```cpp
namespace oslogic {
struct Mp4Info {
  bool aac;                         // mp4a with an AAC AudioSpecificConfig
  uint8_t asc[16]; uint8_t ascLen;  // decoder config from esds
  uint32_t rate, timescale, durationMs, avgBitrate, sampleCount;
  uint8_t channels;
  char title[96], artist[64], album[64], albumArtist[64], genre[32];
  uint16_t track, year;
  uint32_t artOffset, artLen; bool artPng;
};
bool probeMp4(ReadAtFn rd, void *ctx, uint32_t fileSize, Mp4Info &out); // walks top-level atoms by size, so moov may follow mdat
using AllocFn = void *(*)(size_t);
using FreeFn = void (*)(void *);
class Mp4Samples {
public:
  bool load(ReadAtFn rd, void *ctx, uint32_t fileSize, AllocFn a, FreeFn f); // stsz, stco or co64, stsc, stts
  void release();
  uint32_t count() const;
  bool sample(uint32_t i, uint32_t &offset, uint32_t &size) const;
  uint32_t sampleForMs(uint32_t ms) const;
};
}
```
- [ ] **Step 1: Write the failing tests:**
  - `test_mp4_basic`: built file (ftyp, moov with mvhd/trak/mdia/mdhd(44100, 441000 → 10 s)/stsd mp4a+esds/stts/stsz 3 samples/stsc/stco, then mdat) → aac true, rate 44100, channels 2, durationMs 10000, ascLen 2.
  - `test_mp4_moov_after_mdat`: same with `mdat` first (1 MB declared size, sparse read callback) → same results.
  - `test_mp4_samples`: offsets/sizes of samples 0..2 match; stsc with two runs (chunk 1: 2 samples, chunk 2: 1 sample); `co64` variant.
  - `test_mp4_tags`: `ilst` with `©nam`, `©ART`, `©alb`, `aART`, `trkn` (3/10), `©day` "2019-05-01", `gnre` 13 → fields set, track 3, year 2019, genre from the ID3 genre table.
  - `test_mp4_cover`: `covr` data type 13 (JPEG) and 14 (PNG) → artOffset/artLen point at the image bytes, artPng right.
  - `test_mp4_not_mp4`: an MP3 file's bytes → false.
- [ ] **Step 2: Run** — fail. **Step 3: Implement** (big-endian atom walker; `udta/meta` has a 4-byte version field before its children). **Step 4: Run** — pass.
- [ ] **Step 5: Commit** `os_logic: M4A reader (atoms, sample table, tags, cover)`.

### Task 6: ID3v2.3 writer (os_logic)

**Files:** Create `os_logic/id3write.h/.cpp`, `test/test_os_logic/test_id3write.cpp`; modify `mp3meta.h/.cpp` (add `albumArtist[64]` to `Id3Info`, read from TPE2/TP2).

**Interfaces:**
- Produces:
```cpp
namespace oslogic {
struct TagEdit {
  const char *title, *artist, *album, *albumArtist, *genre; // UTF-8; nullptr = remove the frame
  uint16_t year, track;                                     // 0 = remove
  enum class Art : uint8_t { Keep, Replace, Remove } art;
  const uint8_t *artData; size_t artLen; bool artPng;       // for Replace
};
// Size of the new tag without padding. oldTag = the file's ID3v2 tag bytes (header included) or nullptr.
size_t id3TagSize(const uint8_t *oldTag, size_t oldLen, const TagEdit &e);
// Writes a complete ID3v2.3 tag of exactly totalSize bytes (>= id3TagSize; the rest is zero padding).
// Frames other than TIT2 TPE1 TALB TPE2 TCON TYER TRCK APIC are copied from a v2.3 or v2.4 old tag
// (v2.4 sizes re-encoded; v2.2 old frames are dropped). Text: ISO-8859-1 when ASCII, else UTF-16 with BOM.
bool buildId3(const uint8_t *oldTag, size_t oldLen, const TagEdit &e, uint8_t *out, size_t totalSize);
}
```
In-place vs rewrite is decided by the caller (Task 8): in place when `id3TagSize(...) <= oldTagTotal`, writing `totalSize = oldTagTotal`; else rewrite with `totalSize = id3TagSize(...) + 2048`.
- [ ] **Step 1: Write the failing tests** (each builds a tag, then reads it back with `readId3` over an in-memory "file" = tag + one valid MP3 frame):
  - `test_id3w_roundtrip`: all text fields + year 2020 + track 7 → `readId3` returns them; `tagSize == totalSize`.
  - `test_id3w_unicode`: title "Beyoncé ★" → read back byte-identical UTF-8.
  - `test_id3w_keeps_frames`: old v2.3 tag with `COMM` and `TXXX` frames → both still present byte-for-byte in the new tag.
  - `test_id3w_from_v24`: old v2.4 tag (syncsafe frame sizes) with `TXXX` → kept with a v2.3 size; edited fields read back.
  - `test_id3w_no_old_tag`: oldTag nullptr → valid tag.
  - `test_id3w_art`: Replace with a 600-byte fake JPEG → `artLen == 600`, `artOffset` points at it; Remove → `artOffset == 0`; Keep → old APIC copied.
  - `test_id3w_padding`: totalSize = size + 2048 → `readId3` succeeds and the bytes after the frames are zero.
  - `test_id3_album_artist`: `readId3` of a tag with TPE2 fills `albumArtist`.
- [ ] **Step 2: Run** — fail. **Step 3: Implement.** **Step 4: Run** — pass.
- [ ] **Step 5: Commit** `os_logic: ID3v2.3 tag writer; read album artist`.

### Task 7: Indexer rules, Recently added, folder covers, AAC/M4A in the library

**Files:**
- Create: `os_logic/musicscan.h/.cpp`, `test/test_os_logic/test_musicscan.cpp`
- Modify: `lib/apps/Music/MusicLibrary.h/.cpp`

**Interfaces:**
- Consumes: `probeMp4`, `probeAdts` (Tasks 4–5).
- Produces:
```cpp
namespace oslogic {
enum class MusicExt : uint8_t { None, Mp3, Wav, Aac, M4a };
MusicExt musicExt(const char *name);       // case-insensitive extension; "._x.mp3" -> None
bool skipScanDir(const char *name);        // ".thumbs", "System Volume Information", "$RECYCLE.BIN", ".Trashes", ".Spotlight-V100", "LOST.DIR", and any name starting with '.'
int folderArtRank(const char *name);       // cover.* 1, folder.* 2, front.* 3, album.* 4 (jpg/jpeg/png, any case), else 0
}
namespace MusicLib {
// Track gains: uint8_t codec (oslogic::MusicExt), uint32_t added (epoch s), uint16_t folderArt (index into an
// internal folder-image table, 0xFFFF = none); `mp3` stays for compatibility.
int recentlyAdded(uint16_t *out, int max);              // newest first
bool artSource(int id, char *path, size_t cap, uint32_t &off, uint32_t &len, bool &png); // embedded first, else the folder image (off 0, len = file size)
void updateTags(int id, const char *title, const char *artist, const char *album, uint16_t year, uint16_t trackNo); // after a tag save, no rescan
}
```
- [ ] **Step 1: Write the failing tests** `test_scan_skip_rules` (`.thumbs`, `System Volume Information`, `$RECYCLE.BIN`, `.git` skipped; `Music.old`, `My Music` not skipped), `test_scan_ext` (`A.MP3` Mp3, `b.M4A` M4a, `c.aac` Aac, `._c.mp3` None, `d.flac` None), `test_scan_folder_art` (`Cover.JPG` 1, `folder.png` 2, `front.jpeg` 3, `back.jpg` 0).
- [ ] **Step 2: Run** — fail. **Step 3: Implement** the three functions. **Step 4: Run** — pass.
- [ ] **Step 5: Change the scan** in `MusicLibrary.cpp`: roots become `SD_ROOT` and `FS_ROOT` (the whole internal storage), directories filtered by `skipScanDir`, files by `musicExt`; `.m4a` metadata from `probeMp4`, `.aac` from `probeAdts`; one folder-image lookup per directory (best `folderArtRank`); `added` from the lists file's `"added"` map (path hash → epoch), set to `Storage::mtime(path)` (or now when 0) the first time a path is seen; the map is saved with the lists and pruned of paths not found by the last full scan. The 1,500 limit stays; add `int MusicLib::skippedOverLimit()` returning how many playable files were left out.
- [ ] **Step 6: Build** `pio run` — 0 warnings. **Step 7: Commit** `Music library: index all storage, AAC/M4A, Recently added, folder covers`.

### Task 8: AAC and M4A playback, spectrum feed (AudioService)

**Files:** Modify `platformio.ini` (lib_deps), `lib/os_services/include/AudioService.h`, `lib/os_services/src/AudioService.cpp`.

**Interfaces:**
- Consumes: `Spectrum` (Task 1), `Mp4Samples`, `probeMp4` (Task 5), `parseAdtsHeader` (Task 4).
- Produces:
```cpp
namespace AudioService {
// playFile/isPlayable now also take .aac (ADTS) and .m4a (AAC in MP4).
enum class Codec : uint8_t { None, Mp3, Wav, Aac };
// TrackFormat gains: Codec codec; bool m4a;
void spectrumEnable(bool on);             // computed only while enabled
bool spectrumBands(uint8_t out[oslogic::kSpecBands]); // latest bands; false when none yet
}
```
- [ ] **Step 1: Add the Helix AAC decoder** as a library dependency (a maintained Arduino packaging of Helix AAC, e.g. `pschatzmann/arduino-libhelix`; use only its AAC part if it also ships MP3, and make sure its MP3 symbols do not clash with the framework's `esp-libhelix-mp3`). Check the licence is compatible with redistributing firmware binaries (RPSL/RCSL, as the MP3 decoder) and note it in `NOTICE` if the repo has one. Build `pio run` — 0 warnings.
- [ ] **Step 2: Implement** a `Main::Aac` path beside `Main::Mp3`: ADTS files decode frame by frame (sync word); M4A files feed raw frames from `Mp4Samples` with `AACSetRawBlockParams` from the ASC; seeking: ADTS linear by byte offset, M4A by `sampleForMs`; output goes through the existing EQ, volume ramp and I2S path; `TrackFormat` filled; decoder buffers in PSRAM.
- [ ] **Step 3: Feed the spectrum** with the post-EQ PCM in the audio task when enabled (MP3, WAV, AAC, stream); publish bands through a double buffer with a sequence counter (no locks in the audio path).
- [ ] **Step 4: Build** `pio run`, `pio run -e stress` — 0 warnings.
- [ ] **Step 5: Device check** (only with the owner's yes to flash): play an `.aac` and an `.m4a` from the SD card in the current Music app; check duration, seek and EQ. The spectrum itself is checked on Now Playing in part 3.
- [ ] **Step 6: Commit** `AudioService: AAC (ADTS) and M4A playback, spectrum feed`.

### Task 9: Tag saving (device)

**Files:** Create `lib/apps/Music/MusicTags.h/.cpp`.

**Interfaces:**
- Consumes: `buildId3`, `id3TagSize`, `TagEdit` (Task 6), `MusicLib::updateTags` (Task 7), `MusicPlayer`.
- Produces:
```cpp
namespace MusicTags {
// Starts saving on a background task (core 0, low priority, FS lock held per file operation).
// Posts EventType::MusicTagsSaved to the UI with i0 = track id, i1 = 0 ok / <0 error code.
bool save(int id, const oslogic::TagEdit &edit);  // false when one is already running or the track is not an MP3
bool busy();
const char *errorText(int32_t code);
}
```
New `EventType::MusicTagsSaved` in `EventBus.h`.
- [ ] **Step 1: Implement:** copy the edit's strings and art into PSRAM before starting; if the track is the one playing, `MusicPlayer` pauses it and remembers the position. In place when it fits (write the tag over the old one, `fflush`, `fsync`). Else write `<path>.tmp` (new tag + audio from the old tag's end), compare its size with the expected size, then `rename` over the original (on FAT, remove the original first only after the `.tmp` is complete and checked). Then `MusicLib::updateTags` on the UI task (from the event) and resume playback at the remembered position.
- [ ] **Step 2: Build** — 0 warnings.
- [ ] **Step 3: Commit** `Music: save MP3 tags safely (in place or rewrite)`. (Device check in part 3, Task 11.)

### Task 10: Internet radio stream (RadioStream + AudioService stream source)

**Files:** Create `lib/os_services/include/RadioStream.h`, `lib/os_services/src/RadioStream.cpp`; modify `AudioService.h/.cpp`, `src/main.cpp` (start the task).

**Interfaces:**
- Consumes: `IcyReader` (Task 3), `firstStreamUrl`, `looksLikePlaylist` (Task 4), AAC path (Task 8).
- Produces:
```cpp
namespace RadioStream {
enum class State : uint8_t { Idle, Connecting, Buffering, Playing, Reconnecting, Error };
void begin();                                  // creates the task (core 0) and the 256 KB PSRAM ring
void play(const char *url);                    // any task; replaces what is playing
void stop();
State state();
uint8_t bufferPct();                           // ring fill 0..100
uint32_t bitrate();                            // from icy-br or the decoder, bit/s
AudioService::Codec codec();
bool title(char *out, size_t cap);             // latest StreamTitle ("" when none)
uint32_t generation();                         // bumps on state or title change
const char *errorText();                       // last error, e.g. "Not an audio stream (text/html)"
// For AudioService only (audio task): reads up to len bytes of compressed audio, 0 when empty.
size_t read(uint8_t *buf, size_t len);
}
namespace AudioService { void playStream(); } // decode from RadioStream::read with the codec it reports
```
- [ ] **Step 1: Implement** the task: `esp_http_client` with `Icy-MetaData: 1`, redirects, HTTPS via the CA bundle (as `NetService`); a playlist URL (by `looksLikePlaylist`) is fetched (≤ 16 KB) and resolved with `firstStreamUrl`, at most 3 levels; content types `audio/mpeg` → Mp3, `audio/aac|aacp|x-aac` → Aac, anything else → `Error` with the type in `errorText`. Single-producer/single-consumer ring with atomic indices. Start `AudioService::playStream()` when 2 s of audio (by bitrate, default 128 kbit/s) are buffered; on underrun the audio task outputs silence and RadioStream goes to `Buffering`; on read error or close: `Reconnecting` with 1, 2, 4 … 30 s backoff; `stop()` or Wi-Fi off → `Idle`. Phone/SIP call start → stop and remember; call end → play again (`AudioService` already knows calls; RadioStream subscribes via its existing call hooks). While the stream plays, `SystemState.musicPlaying` is true (status-bar note), as for files.
- [ ] **Step 2: Build** `pio run`, `pio run -e stress` — 0 warnings.
- [ ] **Step 3: Commit** `Radio: stream task with ICY titles, playlists, AAC/MP3, reconnect`. (Device check in part 3.)

### Task 11: MediaSession and MusicPlayer radio mode

**Files:** Create `lib/os_services/include/MediaSession.h`, `lib/os_services/src/MediaSession.cpp`; modify `lib/apps/Music/MusicPlayer.h/.cpp`.

**Interfaces:**
- Produces:
```cpp
namespace MediaSession {                       // UI task only
enum class Source : uint8_t { None, File, Radio };
enum class Cmd : uint8_t { PlayPause, Next, Prev, Seek };
struct Info { Source source; bool playing; char title[72]; char sub[64]; uint32_t posMs, durMs; };
constexpr int kCover = 96;
using Handler = void (*)(Cmd c, uint32_t arg);
void setHandler(Handler h);
void publish(const Info &i);                   // bumps generation() when anything but posMs changed
void setCover(const uint16_t *rgb565);         // kCover x kCover copy into PSRAM; nullptr = none
Info info();
const uint16_t *cover();                       // nullptr when none
uint32_t generation();
void command(Cmd c, uint32_t arg = 0);         // forwards to the handler
}
namespace MusicPlayer {
bool playStation(int index);                   // index into the current station list (part 3 owns the list)
void setStations(const oslogic::StationList *list);
bool radio();                                  // the radio is the current source
int station();                                 // -1 when not radio
}
```
- [ ] **Step 1: Implement** MediaSession. MusicPlayer publishes Info on every change and every 500 ms while playing (title/artist for files, station name / stream title for radio); registers its handler (`PlayPause` → `togglePlay`, `Next`/`Prev` → next/prev track or station, `Seek` → files only). Starting a file stops the radio and the other way round. `next`/`prev` for radio step through the station list.
- [ ] **Step 2: Build** — 0 warnings. **Step 3: Commit** `MediaSession for system media controls; MusicPlayer radio mode`.

### Task 12: Part 1 wrap-up

- [ ] Run all five checks; record results in `PROGRESS.md` (engine pieces done, device checks pending) and the AAC licence note in `DECISIONS.md` under "## Music".
- [ ] Commit `Docs: music engine progress`, push `origin main`.
