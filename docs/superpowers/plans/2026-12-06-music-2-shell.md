# Music redesign, part 2: system integration — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The "Neon" system theme, and play controls for music and radio in the Control Center and on the lock screen.

**Architecture:** A fourth palette in `Theme` (ui_shell). The Control Center and the lock screen read `MediaSession` (part 1, Task 11) from an LVGL timer and send commands through it, so `ui_shell` never depends on the apps library.

**Tech Stack:** LVGL 8.3.11, existing `Theme`, `ControlCenter`, `LockScreen`, `Settings`.

**Spec:** `docs/superpowers/specs/2026-12-06-music-player-redesign-design.md` (sections "Look (style kit)" and "Media controls outside the app").

**Depends on:** part 1 Task 11 (`MediaSession`).

## Global Constraints

Same as part 1 (`2026-12-06-music-1-engine.md`), plus:
- The lock-screen card only sends `PlayPause`, `Next`, `Prev`; it never opens an app, the library or the queue, and never unlocks.
- The Control Center still does not open while locked.
- Existing theme indices stay: 0 Obsidian, 1 Ember, 2 Light; Neon is 3. A saved theme index above `kCount - 1` falls back to 0.

## Review Focus

1. Lock screen with a PIN: tapping the media card's title or cover must do nothing beyond what is shown (no app opens). (Task 3 step "PIN check".)
2. Nothing has played since boot: no empty media tile/card. (Tasks 2 and 3.)
3. Switching to Neon and back while music plays: every screen redraws, nothing keeps old colours. (Task 1 device check.)
4. Long titles (100+ characters, non-Latin): the tile and card scroll or cut them with "…", never overflow. (Tasks 2 and 3.)
5. Radio reconnecting: the card shows "Reconnecting…" instead of a stale title. (Task 3.)

---

### Task 1: Neon theme

**Files:** Modify `lib/ui_shell/include/Theme.h` (`kCount = 4`), `lib/ui_shell/src/Theme.cpp` (`case 3`), `lib/os_services/include/Settings.h` (comment `3 Neon`), the Settings theme picker (it lists `Theme::name(i)` for `i < Theme::kCount`; check it needs no change).

**Interfaces:** Produces palette `"Neon"`: bg `#0B0814`, tile `#1A1430`, tileBorder `#3B2A66`, accent `#A855F7`, accentPressed `#8B3FD9`, text `#FFFFFF`, muted `#B9A8E0`, divider `#2A2245`, pressed `#2A2048`, ink `#FFFFFF`, success `#5BC88A`, warning `#F2C14E`, error `#F0605A`, hasBorder true, dark true.

- [ ] **Step 1:** Add the palette; clamp a saved index ≥ `kCount` to 0 in `Theme::begin`.
- [ ] **Step 2: Build** `pio run`, `pio run -e stress` — 0 warnings.
- [ ] **Step 3: Device check** (with the owner's yes to flash): Settings > Display lists Neon; switching to it and back redraws the launcher, status bar and an open app.
- [ ] **Step 4: Commit** `Theme: Neon (violet on near-black)`.

### Task 2: Control Center media tile

**Files:** Modify `lib/ui_shell/src/ControlCenter.cpp`.

**Interfaces:** Consumes `MediaSession::info()`, `cover()`, `generation()`, `command()`; opens Music with `AppManager::launch(AppId::Music)` (as the Flashlight shortcut does).

- [ ] **Step 1: Implement** a tile at the top of the Control Center (full width, 88 px): 64 px cover (or a note icon on an accent tile), title (16 px, one line, `LV_LABEL_LONG_DOT`), subtitle (14 px muted), and previous / play-pause / next buttons; a 3 px progress line for files (radio: none). Hidden when `info().source == None`. Refreshed by the Control Center's existing timer when `generation()` changed, the progress line every 500 ms. Tapping the cover or text opens Music.
- [ ] **Step 2: Build** — 0 warnings. **Step 3: Commit** `Control Center: media tile`.

### Task 3: Lock screen media card

**Files:** Modify `lib/ui_shell/src/LockScreen.cpp`.

- [ ] **Step 1: Implement** a card under the clock/date (glass card: tile colour ~85 % opacity, accent border ~35 %): 56 px cover, title, subtitle (for radio while `RadioStream::state()` is `Reconnecting` or `Buffering`: "Reconnecting…" / "Buffering…" via the Info sub field that MusicPlayer publishes), previous / play-pause / next. Visible while `info().source != None` and (playing, or paused within the last 10 minutes). The card's buttons call `MediaSession::command`; the card itself has no click action.
- [ ] **Step 2: PIN check** (device, with the owner's yes to flash): with a PIN set and music playing, lock; tap the cover, the title and every button; only playback changes; the PIN panel and the unlock slider still work; the card hides when playback stops for 10 minutes.
- [ ] **Step 3: Build**, **Step 4: Commit** `Lock screen: media card (controls only, never unlocks)`, push.
