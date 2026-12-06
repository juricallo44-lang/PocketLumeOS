# Music player redesign — design

Date: 2026-12-06. Status: second draft, with the owner's changes, for approval.

## Intent

The owner finds the Music app "too basic" and wants it completely
redesigned after nine reference images in their Downloads folder:

- `Neon Purple MP3 Player Dashboard-1.png`, `Neon Starlight Music Player Interface-2.png`,
  `Neon Purple Music Library Dashboard-3.png`, `Neon Purple Songs Player Interface-4.png`,
  `Neon Purple Album Grid Player-5.png`, `Neon Purple Weeknd Artist Page-6.png`
  (landscape single screens)
- `Neon Purple Music Player UI Collection.png`, `CYD Music Firmware Interface Collection.png`,
  `Neon CYD Music Interface Collection.png` (sheets of ten portrait screens each)

The look they share: near-black purple background, translucent "glass"
cards with a thin violet border, a violet accent with a soft glow, a big
round glowing play button, cover art everywhere (list rows, album grid,
artist hero), a live spectrum next to the art, and a mini player docked
at the bottom of every browsing screen.

Most functions in the references already exist in the app (library,
favourites, recently played, playlists, queue, 7-band EQ with presets,
bass boost, loudness, sleep timer with fade, recorder, chiptune). What is
"basic" is the look and a few missing pieces. The owner chose: the new
look **plus** live spectrum, a Visualizer screen, synced lyrics, a file
info screen, **and** internet radio and streams (scope "B and C"), built
as one Music app made of separate screens (approach 1).

After the first draft the owner asked for: the player to follow the
system theme; AAC support; play controls in the Control Center and on
the lock screen; the indexer to find music files everywhere, not only in
`/music`; "Recently added"; and a tag editor.

## Goals

1. Every Music screen rebuilt in the neon glass style of the references,
   laid out for the ES3C35P's 320 x 480 portrait screen (the app area is
   320 x 432 below the status bar).
2. Cover art in list rows, the album grid, the artist page and the mini
   player, without making playback stutter.
3. A live spectrum on Now Playing and a full-screen Visualizer with
   styles and colours.
4. Synced lyrics from `.lrc` files.
5. A File info screen for the current or any track.
6. Internet radio: a starter station list, the owner's own stream URLs,
   live song titles from the station, buffering that rides out short
   Wi-Fi drops.
7. AAC: radio stations that send AAC / HE-AAC, `.aac` files and `.m4a`
   files play like MP3s.
8. Play controls outside the app: a media tile in the Control Center and
   a media card on the lock screen.
9. The indexer finds every playable file on the SD card and in internal
   storage, wherever it is.
10. "Recently added" in the library.
11. A tag editor for MP3 files (text fields and cover picture).
12. Nothing the app does today is lost: playlists, favourites, recently
   played, the queue, saved EQ, repeat/shuffle/fade, sleep timer,
   recorder and chiptune keep working, and saved data keeps loading.

## Non-goals

- Bluetooth audio (pairing headphones, "BT Audio", AirPods). The
  ESP32-S3 has no Classic Bluetooth, which A2DP needs. Those reference
  screens are dropped.
- Virtual surround and reverb (Audio Effects sheet): the ES8311 codec and
  the board's speaker are mono, so stereo widening does nothing; reverb is
  left out to keep the audio task light.
- Theme, Update, USB storage, Hardware test, Touch calibration, Power and
  Storage screens from the CYD sheets: these belong to the OS (Settings,
  About), not to the player, and already exist there.
- "Following" and "Similar artists" on the artist page: no online
  music service.
- Editing tags of WAV, AAC and M4A files (shown read-only), and "Auto
  tag" (online lookup) from the Tags Editor reference.
- HE-AAC v2 (parametric stereo): the Helix AAC decoder does SBR (HE-AAC
  v1) but not PS; such streams play as HE-AAC v1 (mono-compatible, which
  the mono speaker does not notice) where the decoder allows, else they
  show "This stream's format isn't supported".
- Other boards (classic CYD port): a separate project.

## Anti-goals (a failure even if it "works")

- Audio drop-outs while scrolling lists or opening the album grid
  (thumbnail work starving the audio task or the SD card).
- Losing or resetting the owner's playlists, favourites or EQ.
- A tag edit that leaves an MP3 damaged or half-written (a power cut
  during the save must leave either the old or the new file).
- Lock-screen controls that let someone past the PIN (open the app,
  the library or anything else).
- A radio that hangs the app when Wi-Fi is off or a URL is bad.
- Anything that breaks the project's code rules (below).

## Constraints

- CLAUDE.md rules apply: C++17, no exceptions/RTTI, `new (std::nothrow)`
  or `heap_caps_malloc`; LVGL only on the UI task (other tasks talk to it
  through EventBus or published atomics); no blocking `delay()` outside
  `setup()`; no stubs or TODOs; Montserrat glyphs, `LV_SYMBOL_*` and the
  existing VectorIcons system only (new icons are added to VectorIcons,
  not as bitmaps); apps clean up timers and `lv_async_call`s in
  `onDestroy`; pure logic in `lib/os_logic` with native tests; `millis()`
  compared as `(int32_t)(a - b)`.
- Fonts available: Montserrat 12, 14, 16, 20, 28, 48 (regular weight).
- Hardware: ESP32-S3, 8 MB PSRAM, 16 MB flash, ES8311 mono codec,
  single speaker, SD card, Wi-Fi.
- Existing engine: `AudioService` (core 0 task, libhelix MP3 + WAV,
  7-band EQ, publishes position/level atomics); `MusicPlayer` (queue over
  library ids, keeps playing after the app closes, UI task);
  `MusicLib` (index of up to 1500 tracks, lists in
  `/littlefs/music_lists.json`); `NetService` (esp_http_client, CA
  bundle); `VectorIcons` (A8 masks, recoloured per style).
- Checks before each commit: `pio run`, `pio run -e stress`,
  `pio test -e native`, `pio run -t buildfs`, `pio run -d camera_node`,
  0 warnings from our own code.
- Flash the board only with the owner's yes, each time.

## Approaches considered

1. **One Music app made of separate screens on a shared neon style kit,
   with the engine extended for spectrum and radio.** Most new code, but
   each screen is its own file and the logic is testable. **Chosen by
   the owner.**
2. Same, with Radio as a separate app. Smaller Music app, but the
   references put Radio inside the player and switching apps to change
   station is worse.
3. Restyle the existing 1,782-line `MusicApp.cpp` in place. Fewest files,
   but six more screens in one file would make it unmaintainable.

## Design

### Structure

```
lib/apps/Music/
  MusicApp.cpp/.h        page stack, mini player, routing between screens
  MusicStyle.cpp/.h      the neon style kit (colours, styles, widgets)
  ArtCache.cpp/.h        cover thumbnails (background decode + caches)
  screens/
    HomeScreen           hub: Now Playing card + tiles
    NowPlayingScreen     big player (music and radio)
    LibraryScreen        library hub (counts) + side list
    TrackListScreen      songs / favourites / recent / playlist / album / folder / search results
    GroupScreen          albums (grid or list), artists and folders (lists)
    ArtistScreen         artist page
    PlaylistsScreen      playlists
    QueueScreen          Up Next
    EqualizerScreen      EQ + effects
    VisualizerScreen     full-screen spectrum, style, colour
    LyricsScreen         synced lyrics
    FileInfoScreen       track details
    TagEditorScreen      MP3 tag editor
    SleepScreen          sleep timer
    RadioScreen          stations and own streams
    RecorderScreen       (kept, restyled)
    ChiptuneScreen       (kept, restyled)
  MusicLibrary.*, MusicPlayer.* (kept; MusicPlayer gains a radio mode)
lib/os_services/
  RadioStream.cpp/.h     HTTP stream task feeding AudioService
  AudioService           + stream source, + spectrum, + AAC/M4A
  MediaSession.cpp/.h    what is playing + commands, for the shell
lib/ui_shell/
  ControlCenter          + media tile
  LockScreen             + media card
lib/os_logic/
  spectrum.h/.cpp        FFT -> log bands, decay
  lrc.h/.cpp             LRC parser
  icy.h/.cpp             ICY metadata de-interleaver and StreamTitle parser
  playlistfile.h/.cpp    .m3u / .pls parser (first stream URL)
  stations.h/.cpp        station list JSON (load/save/validate)
  mp4meta.h/.cpp         M4A atoms: duration, format, sample table, tags, cover
  id3write.h/.cpp        ID3v2.3 tag builder / in-place patch planner
```

Each screen is a small class with `build(lv_obj_t *parent)`, `tick()`
and `destroy()`; `MusicApp` owns one at a time, keeps a back stack of
(screen, parameters) and the mini player. The existing page logic is
moved into these screens, not rewritten from scratch where it already
works (lists, playlists, EQ maths, recorder, chiptune).

### Look (style kit)

The player follows the system theme (`Theme::pal()`): the glass style of
the references is built from the theme's colours, and it rebuilds when
the theme changes (`onThemeChanged`). With a dark theme it looks like
the references; with the Light theme it is a light glass version.

- A new system theme **"Neon"** is added to the OS themes (Settings >
  Display) with the references' colours: background `#0B0814`, tiles
  `#1A1430`, accent violet `#A855F7`, text white, muted `#B9A8E0`. Every
  app gets it when chosen, not just the player.
- Background: the theme background with a faint accent radial glow at the
  top (dark themes only).
- Glass card: the theme tile colour at ~85 % opacity, 1 px border in the
  accent at ~35 % opacity, radius 16, padding 12. Selected card/row:
  accent fill at ~25 % with a full-accent border and an accent shadow
  (glow; dark themes only).
- Accent: the theme accent. The Visualizer's colour dots only colour
  the visualizer (default: the theme accent), stored in NVS `music/vizColor`.
- Text: theme text for titles, theme muted for secondary text. Titles
  Montserrat 20/28, rows 16/14, chips 12.
- Play button: 64 px circle, vertical gradient accent -> darker accent,
  accent glow shadow; other transport buttons 44 px icons; shuffle and
  repeat tinted accent when on; repeat-one shows a small "1" badge.
- Sliders: 6 px track (theme divider), accent indicator (gradient), 16 px knob
  with glow.
- Chips (format, "LIVE", presets): pill, accent border, 12 px text.
- Icons: VectorIcons gains the ones the references use: shuffle, repeat,
  repeat-one, heart, heart-filled, more (vertical dots), queue, sliders
  (EQ), disc (album), mic (artist; exists), playlist, radio, lyrics
  (quote), visualizer (bars), timer, folder, back, grid, list, sort,
  plus, info. Transport icons may use `LV_SYMBOL_*` where they look
  right.

### Screens (portrait sketches, 320 x 432)

Mini player (every screen except Home, Now Playing, Visualizer and Lyrics;
Home has its own Now Playing card),
64 px high, docked at the bottom:

```
+--------------------------------------------+
| [art 48] Title                 |<  (||)  >| |
|          Artist ============---            |
+--------------------------------------------+
```
Tap the text or art: open Now Playing. With radio it shows the station
and the stream title, and the progress line becomes the buffer level.

Home (the app's first screen):

```
 Music                                (search)
+--------------------------------------------+
| > Now Playing                         |||  |
| [art 96]  Title                            |
|           Artist                           |
|           MP3 . 320 kbps                   |
|  1:24 =========o-------------- 3:20        |
|   (shuffle)  |<   ((||))   >|  (repeat)    |
+--------------------------------------------+
 [Library ] [Playlists]  [ Radio  ]
 [Equalizer] [Visualizer] [Sleep  ]
 [Recorder] [Chiptune ]
```
When nothing has played yet the card offers "Play all" / "Shuffle all".
Artists and Folders open GroupScreen as a list (name, count, a cover
thumbnail); tapping an artist opens the Artist page, a folder its
track list.

Now Playing (the cover size is reduced as needed so everything fits in
432 px; about 180 px):

```
 <-                 Now Playing         (...)
        +----------------------+
        |                      |
        |      cover 180       |
        |                      |
        +----------------------+
 Title (scrolls if long)              (heart)
 Artist
 [MP3 . 320 kbps]
  ||| ||||| ||| ||||||| |||| |||   (spectrum, 32 bars)
 1:42 ============o----------------  -2:58
   (shuffle)   |<    ((||))    >|   (repeat)
 (vol) ==========o------- 75%     (lyrics)
```
`(...)` menu: Up Next, Add to playlist, File info, Sleep timer, Go to
album, Go to artist. Swipe left on the cover (or the lyrics button)
opens Lyrics. Tap the spectrum: Visualizer. No cover: a gradient tile in
the accent with a large note icon. Radio: station name and stream title
instead of title/artist, a "LIVE" chip and bitrate, no seek bar (a
buffer meter instead), heart = save station.

Library hub:

```
 <-  Library                          (search)
 [Songs     1,248 >] [Albums       86 >]
 [Artists      47 >] [Playlists    12 >]
 [Folders  SD card >] [Search  Find music >]
 (heart) Favourites                    127 >
 (clock) Recently played                30 >
 (plus)  Recently added                100 >
 (rescan) Rescan library
```
Tiles are glass cards with a round coloured icon disc (as in reference
3). While a scan runs, a thin accent progress line and "Scanning… 312
files" show under the header.

Track list (Songs, Favourites, Recently played, a playlist, an album, a
folder, search results):

```
 <-  Songs  248 tracks        (search) (sort)
 [Play] [Shuffle]
+--------------------------------------------+
|[art] Blinding Lights            3:20 (h)(:)|
|      The Weeknd                            |
+--------------------------------------------+
|[art] Starboy   (playing: accent glow) ...  |
```
Row 56 px with a 44 px thumbnail, title, artist, duration, heart and a
`(:)` row menu (Play next, Add to queue, Add to playlist, Go to album,
Go to artist, File info, Remove from playlist where it applies). Sort
(Songs): title, artist, album, duration. The list loads rows in batches
as you scroll (no "Show more" button). Search: a text field with the
on-screen keyboard; results grouped Songs / Albums / Artists.

Albums: two-column grid of 144 px covers with title and artist under
each; header buttons toggle grid/list and sort (name, artist, year).
Tap: album track list with a header (cover, album, artist, year, track
count, Play, Shuffle).

Artist page:

```
 <-  Artist                       (shuffle)(:)
 +------------------------------------------+
 | (avatar)  The Weeknd     (hero: first    |
 |           8 albums . 96 songs   album    |
 |           [ > Play ]            art, dim) |
 +------------------------------------------+
 [Songs] [Albums]
  rows ...
```
The hero is the artist's first album cover, scaled to fill and darkened
with a gradient; the avatar is the same cover in a circle with an
accent ring.

Playlists: Favourites and Recently played on top (fixed), then the
owner's playlists with a count; each row has an icon disc. A round
accent `+` button (bottom right, above the mini player) creates one.
Row menu: Play, Shuffle, Rename, Delete.

Up Next: the queue with the current track highlighted; drag handles or
up/down buttons to reorder, swipe/menu to remove, "Clear upcoming".

Equalizer: on/off switch, preset selector (Flat, Pop, Rock, Jazz,
Classical, Bass, Vocal, Treble, Custom), seven vertical sliders
(60 Hz…12 kHz, the existing bands) with the response curve behind them,
then an Effects card with Bass boost and Loudness switches, and Reset.

Visualizer: full screen spectrum; style switcher (Bars, Mirror bars,
Circle, Wave) with `<` `>`; seven colour dots (theme accent, violet, blue,
cyan, green, amber, red) that colour the visualizer;
current title at the top, transport at the bottom. Works for files and
radio.

Lyrics: current line large in the accent, the lines around it dimmed,
auto-scroll; tap a line to seek there; a small seek bar and transport at
the bottom. Without lyrics: "No lyrics for this song" and where to put
a `.lrc` file.

File info: format (MP3 / WAV / AAC / M4A), bitrate (VBR noted), sample rate,
channels, bit depth (WAV), size, duration, track number, year, album,
artist, path. From the library entry; for radio: station, URL, codec,
bitrate, content type, buffer.

Tag editor (from File info or a row menu, MP3 only): cover at the top
(tap: pick a JPEG or PNG from the SD card or internal storage, up to
512 KB, or remove it), then Title, Artist, Album, Album artist, Genre,
Year, Track number as text fields with the on-screen keyboard; Save and
Cancel. Saving shows progress for large files; the library entry
updates at once (no rescan). For WAV, AAC and M4A files File info shows
the tags read-only.

Sleep timer: big timer card (remaining time or "Off"), options 15, 30,
45, 60 min, End of track, Off; Fade out switch. Uses the existing
MusicPlayer sleep functions.

Radio:

```
 <-  Radio                                (+)
 [Stations] [My streams]
 [flag] Station name        128k MP3   (>)
 ...
 (radio icon) |||||| now playing station  (||)
```
Stations: a starter list shipped in the firmware (well-known public MP3
streams; the builder picks about ten stable ones and checks each URL
answers with `audio/mpeg`). My streams: the owner's own, added with
name + URL (keyboard), edited, deleted, reordered; stored in
`/littlefs/radio.json`. Favourite stations (heart on Now Playing) are
pinned to the top. When Wi-Fi is off or not connected the screen says so
and offers to open Settings > Wi-Fi.

Recorder and Chiptune: same functions as today, restyled with the kit.

### Cover art (ArtCache)

- A background task (core 0, low priority, below the audio task) decodes
  cover art for requested track ids into RGB565 thumbnails at two sizes:
  48 px (rows, mini player) and 144 px (album grid, artist avatar). The
  Now Playing cover (220 px) and the artist hero are decoded on demand
  the same way.
- Where the art comes from, in order: the picture embedded in the file
  (`MusicLib::readArt`), else an image in the track's folder:
  `cover`, `folder`, `front`, `album` (`.jpg`, `.jpeg`, `.png`, any
  case). The library scan records which folder image exists (one check
  per folder, not per file), so `Track` gains a small field for it and
  the ArtCache key is the image path either way.
- JPEG via the TJpgDec decoder LVGL already ships (the camera uses it),
  using its 1/2, 1/4, 1/8 scaling to stay close to the target size;
  PNG via LVGL's decoder. Read the art bytes with `MusicLib::readArt`.
- Caches: PSRAM LRU (e.g. 96 small and 24 large thumbnails) plus a disk
  cache on the SD card at `/music/.thumbs/<path-hash>-<size>.bin` so the
  second visit is instant. A missing card or full disk only disables
  the disk cache.
- The UI asks for the rows that are on screen; requests for rows that
  scrolled away are dropped. Finished thumbnails reach the UI via
  EventBus; the UI swaps the placeholder.
- SD access goes through the existing FS lock; the audio task's reads
  take priority (the art task yields between files).

### Spectrum

- `oslogic::Spectrum`: 512-point real FFT (Hann window) on the mono mix,
  mapped to 32 logarithmic bands from ~50 Hz to ~16 kHz, dB scaled to
  0…255, with attack/decay smoothing. Pure logic with native tests (a
  sine lands in the right band; silence gives zeros; full-scale gives
  ~255).
- `AudioService` feeds it the PCM it sends to I2S (after the EQ) when a
  client has asked for it (`AudioService::spectrumEnable(bool)`), at most
  every ~40 ms, and publishes the 32 bands in a double buffer the UI
  reads with a sequence counter (no locks on the audio path).
- The UI draws at ~30 fps with a fall-off so bars move smoothly; the
  timer runs only while a spectrum is on screen.

### Lyrics

- Found next to the track as `<name>.lrc`, else in `/music/lyrics/<name>.lrc`
  (same base name). A plain `.txt` with the same name shows unsynced.
- `oslogic::Lrc`: `[mm:ss.xx]` stamps (several per line), `[offset:±ms]`,
  ignores other tags, sorted by time; lookup of the current line by time.
- Loaded off the UI task (FS job), at most 64 KB.

### Internet radio

- `RadioStream` (os_services): its own task on core 0. `esp_http_client`
  with `Icy-MetaData: 1`, follows redirects, HTTPS with the CA bundle.
  If the URL is a `.m3u`/`.pls` (by extension or content type) it is
  fetched and the first stream URL used (`oslogic` parser, tested).
- Reads into a PSRAM ring of 256 KB (about 16 s at 128 kbps). ICY
  metadata blocks are removed from the audio and `StreamTitle` is
  published (tested parser).
- `AudioService` gains a stream source: the MP3 decoder reads from the
  ring instead of a file. Playback starts once ~2 s are buffered; on
  underrun the output goes silent and resumes after rebuffering; the
  connection is retried with backoff (1, 2, 4… up to 30 s) and the UI
  shows "Reconnecting…".
- Content types: `audio/mpeg`, `audio/aac`, `audio/aacp` and
  `audio/x-aac` play; anything else stops with "This stream's format isn't
  supported" and its content type.
- `MusicPlayer` gains a radio mode so the mini player, Now Playing and
  the status-bar note act on the radio (play/pause = disconnect/
  reconnect; next/previous = next/previous station in the current list).
  Media controls outside the app (Control Center, lock screen) do not
  exist today and are not part of this work.
- During a phone call the radio is stopped and reconnects afterwards, as
  music pauses today. The sleep timer works for radio except "End of
  track", which is hidden. Plain `http://` and `https://` URLs both
  work. Starting a file stops the radio and the other way
  round.
- The radio stops when Wi-Fi goes off. It keeps playing when the app is
  closed, like music.

### Media controls outside the app (MediaSession)

- `MediaSession` (os_services, UI task only) holds what is playing:
  source (file or radio), title, artist or station, playing/paused,
  position and duration (files), a 96 px RGB565 cover copy (or none),
  and a `generation` counter. `MusicPlayer` publishes to it and
  registers a command handler (play/pause, next, previous, seek); the
  shell only talks to `MediaSession`, so `ui_shell` does not depend on
  the apps library.
- Control Center: a media tile at the top (cover, title, artist,
  previous / play-pause / next, a thin progress line; tap the text to
  open the Music app). Hidden when nothing has played since boot.
- Lock screen: a media card under the clock with the same transport and
  the cover. It only sends play/pause/next/previous: it never opens the
  app, the library or the queue, and never unlocks (same rule as
  answering a call while locked). Hidden when nothing is playing or
  paused.

### AAC and M4A

- Decoder: the Helix AAC decoder (AAC-LC and HE-AAC v1 / SBR), the same
  proven code family as the MP3 decoder in use, from an existing
  maintained library (for example `pschatzmann/arduino-libhelix`); the
  builder confirms it builds on IDF 5.5 and its licence fits.
- `.aac` files and AAC radio: ADTS frames, found by sync word like MP3.
- `.m4a` files: an MP4 demuxer in `os_logic/mp4meta` reads the `moov`
  atom (codec config from `esds`, sample sizes `stsz`, chunk offsets
  `stco`/`co64`, `stsc`, duration from `mdhd`), so the decoder can be
  fed raw AAC frames and seeking can jump to a sample. Metadata (`©nam`,
  `©ART`, `©alb`, `aART`, `trkn`, `©day`, `gnre`) and cover (`covr`)
  come from `ilst`. Files whose `moov` comes after a huge `mdat` are
  still found (the demuxer skips `mdat` by size).
- Radio: `audio/aac`, `audio/aacp` and `audio/x-aac` play through the
  same stream source as MP3.
- The EQ, spectrum and all controls work the same for AAC.

### Indexer

- The scan walks the whole SD card and the whole internal storage (today
  internal storage is only searched under `/music`). Every file with a
  playable extension is indexed: `.mp3`, `.wav`, `.aac`, `.m4a`, any
  case, in any folder, at any depth.
- Skipped only: the thumbnail cache (`/music/.thumbs`), system folders
  (`System Volume Information`, `$RECYCLE.BIN`, `.Trashes`,
  `.Spotlight-V100`, `LOST.DIR`) and macOS `._*` resource files, which
  are not audio.
- The 1,500-track limit stays (memory); when it is reached the library
  says so ("Showing 1,500 of 1,734 files").

### Recently added

- The library stores, per file path hash, the time it first saw the
  file ("added") in `music_lists.json`. On the first scan after this
  update it uses the file's modification time where the file system
  gives one, so the list starts in a sensible order.
- Recently added lists the newest 100.

### Tag writing

- `oslogic::Id3Write` builds an ID3v2.3 tag (TIT2, TPE1, TALB, TPE2,
  TCON, TYER, TRCK, APIC) and keeps other frames of the old tag
  unchanged. Native tests: round trip through the existing `mp3meta`
  reader, unicode text, keeping unknown frames, padding.
- Saving: if the new tag fits in the old tag's space (with its padding),
  it is written in place. Otherwise the file is rewritten as new tag +
  audio to `<name>.tmp` on the same storage, then renamed over the
  original; the original is only removed after the copy is complete and
  its size checked. The tag gets 2 KB padding so later edits fit in
  place.
- Runs as a file job off the UI task with the FS lock; music playing from
  that file is stopped first and resumed after.

### Data and settings

- Kept as they are: `/littlefs/music_lists.json`, NVS `music/eq`,
  `music/*` repeat/shuffle/fade, recorder files, chiptune pattern.
- New: NVS `music/vizColor`, `music/vizStyle`; "added" times in
  `music_lists.json`; `/littlefs/radio.json`
  (own streams, favourite stations, last station); SD
  `/music/.thumbs/` (cache, safe to delete).

## Testing

- Native tests: spectrum bands, LRC parsing and lookup, ICY
  de-interleaving and StreamTitle parsing (including split blocks across
  reads), m3u/pls parsing, station JSON load/save/validation, M4A atom
  parsing (sample table, tags, cover, moov after mdat), ID3v2.3 writing
  (round trip, in-place fit, unknown frames kept).
- Builds and the five checks above, 0 warnings.
- On the board (after the owner's yes to flash): open every screen,
  scroll 1,000+ songs and the album grid while music plays and listen
  for drop-outs, check the stress build's heap report for leaks across
  screens, play a radio station, pull Wi-Fi and watch it reconnect,
  check lyrics with a sample `.lrc`, check the saved playlists, EQ and
  favourites survived; play an `.aac`, an `.m4a` and an AAC station;
  edit tags of a copy of an MP3 (both in place and with a rewrite) and
  play it afterwards; use the lock-screen card while locked and check
  nothing else opens; use the Control Center tile; put an MP3 in a folder
  outside `/music` on both storages and see it indexed.

## Calls made while writing this (the owner can overrule)

- A "Neon" system theme with the references' colours is added, so the
  look is one theme choice away while the player follows the system theme.
- The visualizer's colour dots only colour the visualizer.
- `.m4a` files are supported too, not only AAC streams and `.aac` files.
- The tag editor edits MP3 files only, including the cover; other formats
  show tags read-only; no online "Auto tag".
- "Recently added" means first seen by the library (file date where
  available on the first scan).
- The lock-screen card only controls playback and never unlocks.
- Cover art also comes from folder images (cover/folder/front/album .jpg/.png).
- Home shows its own Now Playing card instead of the mini player.
- Bluetooth and surround/reverb are left out (see Non-goals).

## Left to the builder

- Exact pixel sizes, spacing and the precise shades within the palette
  above, matched to the references by eye.
- The starter station list (about ten public MP3 streams that answer
  with `audio/mpeg`).
- Cache sizes, ring size within reason, FFT details (windowing,
  band edges) as long as the tests above hold.
- How existing page code is split into the new screen files.
- Commit order (style kit and engine pieces first is sensible).
