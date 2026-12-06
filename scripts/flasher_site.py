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

# product id -> (release file, name shown by ESP Web Tools)
PRODUCTS = {
    "phone": ("PocketlumeOS_ES3C35P.bin", "PocketlumeOS for the ES3C35P"),
    "camera": ("PocketlumeOS_CameraNode.bin", "PocketlumeOS camera node"),
}
MAX_VERSIONS = 30


def manifest(name, version, binary):
    return {
        "name": name,
        "version": version,
        "new_install_prompt_erase": True,
        "builds": [{"chipFamily": "ESP32-S3", "parts": [{"path": binary, "offset": 0}]}],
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
        for pid, (binary, name) in PRODUCTS.items():
            path = os.path.join(src, binary)
            if not os.path.isfile(path):
                continue
            os.makedirs(dest, exist_ok=True)
            shutil.copyfile(path, os.path.join(dest, binary))
            mf = "manifest-%s.json" % pid
            with open(os.path.join(dest, mf), "w", encoding="utf-8") as f:
                json.dump(manifest(name, version, binary), f, indent=2)
            entry["products"][pid] = {
                "manifest": "firmware/%s/%s" % (tag, mf),
                "file": "firmware/%s/%s" % (tag, binary),
                "bytes": os.path.getsize(path),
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
