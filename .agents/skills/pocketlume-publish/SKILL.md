---
name: pocketlume-publish
description: >-
  One-command publish and sync workflow for PocketlumeOS: runs native tests,
  pushes commits/tags to GitHub (origin main), packages clean source & compiled
  firmwares for all 6 phone boards and 7 camera node boards, and updates all
  files in-place in Google Drive (PocketLumeOS + PocketLumeOS Media) without
  creating duplicates. Trigger whenever the user asks to publish, release, back
  up, or sync everything to GitHub and Google Drive.
---

# PocketlumeOS Publish & Sync Skill

Use [`scripts/publish_all.sh`](../../../scripts/publish_all.sh) to keep **GitHub** and **Google Drive** completely in sync with a single command.

## Destinations

- **GitHub Repository:** `https://github.com/juricallo44-lang/PocketLumeos.git` (`origin`, branch `main`)
  - Pushing an annotated tag (`vX.Y.Z`) automatically triggers `.github/workflows/release.yml` to build & publish the GitHub Release and update the Web Flasher.
- **Google Drive — `PocketLumeOS`:** `1yORxksNRQguDIqPkzoYBwbQPARt6R5r8`
  - Holds `README.md`, `BOARDS.md`, `HANDOVER.md`, `Social-Launch-Posts.md`, `PocketLumeOS-Source-Code.zip`, and `PocketLumeOS-Compiled-Firmwares.zip` (updated in-place via `gdrive mutate update` so links stay stable).
- **Google Drive — `PocketLumeOS Media`:** `1UF9ilRse4IXG7FpkDcQz-KYQFjeP6NWh`
  - Synced from `/root/PocketLumeOS Media/` (demo MP4/GIF, hero banner, logos, YouTube banners).

## Procedure

1. Make sure all intended code changes are committed cleanly on `main` (`git status -s`).
2. Before running `gdrive` commands, verify the user is signed in to the Google Drive plugin (or follow the `gdrive` skill's sign-in prompt if authentication is required).
3. Run the sync script from `/root/PocketLumeos`:

```bash
bash scripts/publish_all.sh
```

Useful flags:
- `--skip-tests` — skip `pio test -e native` when already verified in the current turn.
- `--skip-github` — sync Google Drive only.
- `--skip-drive` — push GitHub only.
- `--skip-media` — skip syncing `/root/PocketLumeOS Media/`.
- `--tag v1.0.2` — create/push a release tag on GitHub after pushing `main`.

4. If GitHub push reports missing non-interactive credentials, tell the user clearly (and never bypass auth or hardcode tokens) — Google Drive sync still completes cleanly.
