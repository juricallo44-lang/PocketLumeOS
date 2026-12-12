#!/usr/bin/env bash
# PocketlumeOS — One-command sync/publish to GitHub + Google Drive (code, firmwares, docs & media).
#
# Usage:
#   scripts/publish_all.sh [--skip-tests] [--skip-github] [--skip-drive] [--skip-media] [--tag v1.0.2]
#
# Environment overrides:
#   GDRIVE_MAIN_FOLDER   Google Drive folder ID for PocketLumeOS (default: 1yORxksNRQguDIqPkzoYBwbQPARt6R5r8)
#   GDRIVE_MEDIA_FOLDER  Google Drive folder ID for PocketLumeOS Media (default: 1UF9ilRse4IXG7FpkDcQz-KYQFjeP6NWh)
#   MEDIA_DIR            Local media directory (default: /root/PocketLumeOS Media)

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

GDRIVE_MAIN_FOLDER="${GDRIVE_MAIN_FOLDER:-1yORxksNRQguDIqPkzoYBwbQPARt6R5r8}"
GDRIVE_MEDIA_FOLDER="${GDRIVE_MEDIA_FOLDER:-1UF9ilRse4IXG7FpkDcQz-KYQFjeP6NWh}"
MEDIA_DIR="${MEDIA_DIR:-/root/PocketLumeOS Media}"
PIO_BIN="${PIO_BIN:-/root/.platformio/penv/bin/pio}"
GDRIVE_BIN="$(command -v gdrive || echo "/root/.gemini/antigravity/bin/gdrive")"

SKIP_TESTS=0
SKIP_GITHUB=0
SKIP_DRIVE=0
SKIP_MEDIA=0
RELEASE_TAG=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    --skip-tests)  SKIP_TESTS=1; shift ;;
    --skip-github) SKIP_GITHUB=1; shift ;;
    --skip-drive)  SKIP_DRIVE=1; shift ;;
    --skip-media)  SKIP_MEDIA=1; shift ;;
    --tag)         RELEASE_TAG="${2:-}"; shift 2 ;;
    -h|--help)
      sed -n '2,12p' "$0"
      exit 0
      ;;
    *) echo "Unknown flag: $1" >&2; exit 2 ;;
  esac
done

echo "============================================================"
echo " PocketlumeOS Publish & Sync ($(git rev-parse --short HEAD))"
echo "============================================================"

# 1. Native unit tests
if [[ "$SKIP_TESTS" -eq 0 && -x "$PIO_BIN" ]]; then
  echo ""
  echo "[1/4] Running native unit tests..."
  "$PIO_BIN" test -e native
else
  echo "[1/4] Skipping native tests."
fi

# 2. Push to GitHub (non-interactive; never hangs waiting for password)
if [[ "$SKIP_GITHUB" -eq 0 ]]; then
  echo ""
  echo "[2/4] Pushing main to GitHub (origin)..."
  if GIT_TERMINAL_PROMPT=0 git push origin main; then
    echo "      GitHub main up to date."
    if [[ -n "$RELEASE_TAG" ]]; then
      if ! git rev-parse "$RELEASE_TAG" >/dev/null 2>&1; then
        git tag -a "$RELEASE_TAG" -m "PocketlumeOS $RELEASE_TAG"
      fi
      GIT_TERMINAL_PROMPT=0 git push origin "$RELEASE_TAG"
      echo "      Pushed release tag $RELEASE_TAG (GitHub Actions will build & publish release)."
    fi
  else
    echo "      [WARN] GitHub push skipped/failed (no non-interactive git credentials configured)."
    echo "             Configure GitHub auth once (SSH key or gh auth / git credential store), then re-run."
  fi
else
  echo "[2/4] Skipping GitHub push."
fi

# 3. Package clean source archive + compiled firmwares
if [[ "$SKIP_DRIVE" -eq 0 ]]; then
  if [[ ! -x "$GDRIVE_BIN" ]]; then
    echo "[ERROR] gdrive CLI not found on PATH or at $GDRIVE_BIN" >&2
    exit 1
  fi

  TMP_PKG="$(mktemp -d /tmp/pocketlume_publish.XXXXXX)"
  trap 'rm -rf "$TMP_PKG"' EXIT

  echo ""
  echo "[3/4] Packaging clean source archive and compiled firmwares..."
  git archive --format=zip --prefix=PocketLumeOS/ -o "$TMP_PKG/PocketLumeOS-Source-Code.zip" HEAD

  mkdir -p "$TMP_PKG/fw/phone" "$TMP_PKG/fw/camera_node"
  for env in es3c35p devtools jc3248w535 waveshare_s3_35 cyd_s3_3248s035 s3_devkit_st7796 s3_devkit_ili9488; do
    if [[ -f ".pio/build/$env/PocketlumeOS.bin" ]]; then
      mkdir -p "$TMP_PKG/fw/phone/$env"
      cp ".pio/build/$env/PocketlumeOS.bin" "$TMP_PKG/fw/phone/$env/"
      [[ -f ".pio/build/$env/PocketlumeOS.factory.bin" ]] && cp ".pio/build/$env/PocketlumeOS.factory.bin" "$TMP_PKG/fw/phone/$env/"
      [[ -f ".pio/build/$env/littlefs.bin" ]] && cp ".pio/build/$env/littlefs.bin" "$TMP_PKG/fw/phone/$env/"
    fi
  done
  for env in camera_node esp32s3_cam xiao_esp32s3_sense esp32s3_eye m5stack_cams3 esp32_cam_aithinker esp32_wrover_cam; do
    if [[ -f "camera_node/.pio/build/$env/firmware.bin" ]]; then
      mkdir -p "$TMP_PKG/fw/camera_node/$env"
      cp "camera_node/.pio/build/$env/firmware.bin" "$TMP_PKG/fw/camera_node/$env/"
      [[ -f "camera_node/.pio/build/$env/firmware.factory.bin" ]] && cp "camera_node/.pio/build/$env/firmware.factory.bin" "$TMP_PKG/fw/camera_node/$env/"
    fi
  done

  python3 - "$TMP_PKG/fw" "$TMP_PKG/PocketLumeOS-Compiled-Firmwares.zip" <<'PY'
import os, sys, zipfile
src, dst = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED) as zf:
    for root, _, files in os.walk(src):
        for fn in sorted(files):
            p = os.path.join(root, fn)
            zf.write(p, os.path.relpath(p, src))
PY

  [[ -f README.md ]] && cp README.md "$TMP_PKG/README.md"
  [[ -f docs/BOARDS.md ]] && cp docs/BOARDS.md "$TMP_PKG/BOARDS.md"
  [[ -f docs/DEVTOOLS.md ]] && cp docs/DEVTOOLS.md "$TMP_PKG/DEVTOOLS.md"
  [[ -f docs/HANDOVER.md ]] && cp docs/HANDOVER.md "$TMP_PKG/HANDOVER.md"

  # Helper: upload new or update existing file in-place (zero duplicates, preserves Drive links)
  # Pass "skip_same_size" as 2nd arg for media folders so unchanged binaries aren't re-uploaded.
  sync_folder() {
    local folder_id="$1"
    local skip_same="$2"
    shift 2
    local listing
    listing="$("$GDRIVE_BIN" readonly ls "$folder_id" --json)"
    for filepath in "$@"; do
      [[ -f "$filepath" ]] || continue
      local fname local_sz info existing_id remote_sz
      fname="$(basename "$filepath")"
      local_sz="$(stat -c %s "$filepath")"
      info="$(python3 -c '
import json, sys
items = json.loads(sys.stdin.read() or "[]")
target = sys.argv[1]
for it in items:
    if it.get("name") == target and it.get("mimeType") != "application/vnd.google-apps.folder":
        print(str(it.get("id", "")) + "|" + str(it.get("size", "")))
        break
' "$fname" <<< "$listing")"
      existing_id="${info%%|*}"
      remote_sz="${info#*|}"
      if [[ -n "$existing_id" && "$skip_same" == "skip_same_size" && "$remote_sz" == "$local_sz" ]]; then
        echo "      [unchanged] $fname ($local_sz B)"
        continue
      fi
      local attempt=1
      while true; do
        if [[ -n "$existing_id" ]]; then
          echo "      [update] $fname ($existing_id)"
          if "$GDRIVE_BIN" mutate update "$existing_id" "$filepath" >/dev/null; then
            break
          fi
        else
          echo "      [upload] $fname"
          if "$GDRIVE_BIN" mutate upload "$filepath" --parent "$folder_id" >/dev/null; then
            break
          fi
        fi
        if [[ "$attempt" -ge 3 ]]; then
          echo "      [ERROR] Failed to sync $fname after 3 attempts" >&2
          return 1
        fi
        echo "      [retry $attempt/3] Drive rate-limited; waiting 15s..."
        sleep 15
        attempt=$((attempt + 1))
      done
      sleep 0.5
    done
  }

  echo ""
  echo "[4/4] Syncing to Google Drive..."
  echo "  -> PocketLumeOS (https://drive.google.com/drive/folders/$GDRIVE_MAIN_FOLDER)"
  sync_folder "$GDRIVE_MAIN_FOLDER" "always" \
    "$TMP_PKG/README.md" \
    "$TMP_PKG/BOARDS.md" \
    "$TMP_PKG/DEVTOOLS.md" \
    "$TMP_PKG/HANDOVER.md" \
    "$TMP_PKG/PocketLumeOS-Source-Code.zip" \
    "$TMP_PKG/PocketLumeOS-Compiled-Firmwares.zip"

  if [[ "$SKIP_MEDIA" -eq 0 && -d "$MEDIA_DIR" ]]; then
    echo "  -> PocketLumeOS Media (https://drive.google.com/drive/folders/$GDRIVE_MEDIA_FOLDER)"
    shopt -s nullglob
    media_files=("$MEDIA_DIR"/*)
    shopt -u nullglob
    if [[ ${#media_files[@]} -gt 0 ]]; then
      sync_folder "$GDRIVE_MEDIA_FOLDER" "skip_same_size" "${media_files[@]}"
    fi
  fi
fi

echo ""
echo "Done! Everything is synced."
