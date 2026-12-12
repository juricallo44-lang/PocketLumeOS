"""Builds the web flasher site (GitHub Pages) from web/ and the release files.

Usage:
  python scripts/flasher_site.py --web web --releases releases.json \
      --assets assets --out _site --repo owner/name

releases.json is the output of
  gh release list --json tagName,name,isDraft,isPrerelease,publishedAt
(newest first). assets/<tag>/ holds the files downloaded from each release.

For every release that has firmware, the site gets firmware/<tag>/ with the
binaries and one ESP Web Tools manifest per product, and versions.json lists
them newest first for the page. The binaries are served from the site itself:
ESP Web Tools fetches them from the browser, and GitHub release downloads do
not allow that (no CORS headers).
"""
import argparse
import json
import os
import shutil

# product id -> (release file, name shown by ESP Web Tools, chipFamily)
PRODUCTS = {
    # Phone — Standard releases (6 ESP32-S3 boards)
    "phone": ("PocketlumeOS_ES3C35P.bin", "PocketlumeOS (ES3C35P)", "ESP32-S3"),
    "phone_jc3248w535": ("PocketlumeOS_JC3248W535.bin", "PocketlumeOS (JC3248W535)", "ESP32-S3"),
    "phone_waveshare_s3_35": ("PocketlumeOS_Waveshare_S3_35.bin", "PocketlumeOS (Waveshare S3-3.5)", "ESP32-S3"),
    "phone_cyd_s3_3248s035": ("PocketlumeOS_CYD_S3_3248S035.bin", "PocketlumeOS (3.5\" S3 CYD)", "ESP32-S3"),
    "phone_devkit_st7796": ("PocketlumeOS_S3_DevKit_ST7796.bin", "PocketlumeOS (S3 DevKit ST7796)", "ESP32-S3"),
    "phone_devkit_ili9488": ("PocketlumeOS_S3_DevKit_ILI9488.bin", "PocketlumeOS (S3 DevKit ILI9488)", "ESP32-S3"),
    # Phone — DevTools USB Capture & Remote Control Edition
    "phone_devtools": ("PocketlumeOS_ES3C35P_DevTools.bin", "PocketlumeOS DevTools (ES3C35P)", "ESP32-S3"),
    # Camera Nodes (7 ESP32 / ESP32-S3 boards)
    "camera": ("PocketlumeOS_CameraNode.bin", "PocketlumeOS Camera Node (OV7670 S3)", "ESP32-S3"),
    "cam_esp32s3_cam": ("PocketlumeOS_Cam_ESP32S3_CAM.bin", "PocketlumeOS Camera (ESP32-S3-CAM)", "ESP32-S3"),
    "cam_xiao_s3": ("PocketlumeOS_Cam_XIAO_S3_Sense.bin", "PocketlumeOS Camera (XIAO ESP32S3 Sense)", "ESP32-S3"),
    "cam_s3_eye": ("PocketlumeOS_Cam_ESP32S3_EYE.bin", "PocketlumeOS Camera (ESP32-S3-EYE)", "ESP32-S3"),
    "cam_m5_cams3": ("PocketlumeOS_Cam_M5Stack_CamS3.bin", "PocketlumeOS Camera (M5Stack CamS3)", "ESP32-S3"),
    "cam_aithinker": ("PocketlumeOS_Cam_AI_Thinker.bin", "PocketlumeOS Camera (AI-Thinker ESP32-CAM)", "ESP32"),
    "cam_wrover": ("PocketlumeOS_Cam_WROVER.bin", "PocketlumeOS Camera (ESP32-WROVER-CAM)", "ESP32"),
}
MAX_VERSIONS = 30


def manifest(name, version, binary, chip_family="ESP32-S3"):
    return {
        "name": name,
        "version": version,
        "new_install_prompt_erase": True,
        "builds": [{"chipFamily": chip_family, "parts": [{"path": binary, "offset": 0}]}],
    }


def build(web, releases, assets, out, repo):
    if os.path.isdir(out):
        shutil.rmtree(out)
    shutil.copytree(web, out)
    versions = []
    for rel in releases:
        if rel.get("isDraft"):
            continue
        tag = rel["tagName"]
        src = os.path.join(assets, tag)
        version = tag[1:] if tag.startswith("v") else tag
        entry = {
            "tag": tag,
            "version": version,
            "date": (rel.get("publishedAt") or "")[:10],
            "prerelease": bool(rel.get("isPrerelease")),
            "notes": "https://github.com/%s/releases/tag/%s" % (repo, tag),
            "products": {},
        }
        dest = os.path.join(out, "firmware", tag)
        for pid, (binary, name, chip) in PRODUCTS.items():
            path = os.path.join(src, binary)
            if not os.path.isfile(path):
                continue
            os.makedirs(dest, exist_ok=True)
            shutil.copyfile(path, os.path.join(dest, binary))
            mf = "manifest-%s.json" % pid
            with open(os.path.join(dest, mf), "w", encoding="utf-8") as f:
                json.dump(manifest(name, version, binary, chip), f, indent=2)
            entry["products"][pid] = {
                "manifest": "firmware/%s/%s" % (tag, mf),
                "file": "firmware/%s/%s" % (tag, binary),
                "bytes": os.path.getsize(path),
                "chip": chip,
            }
        if entry["products"]:
            versions.append(entry)
        if len(versions) >= MAX_VERSIONS:
            break
    with open(os.path.join(out, "versions.json"), "w", encoding="utf-8") as f:
        json.dump({"repo": repo, "versions": versions}, f, indent=2)
    with open(os.path.join(out, ".nojekyll"), "w", encoding="utf-8"):
        pass
    return versions


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--web", required=True)
    ap.add_argument("--releases", required=True)
    ap.add_argument("--assets", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--repo", required=True)
    a = ap.parse_args()
    with open(a.releases, encoding="utf-8") as f:
        releases = json.load(f)
    versions = build(a.web, releases, a.assets, a.out, a.repo)
    print("flasher site: %d version(s) in %s" % (len(versions), a.out))
    for v in versions:
        print("  %s: %s" % (v["tag"], ", ".join(sorted(v["products"]))))


if __name__ == "__main__":
    main()
