#!/usr/bin/env bash
# Packages the built app for a release: build/release/ps5lm-strata-v<version>.zip
# holding the PPSA99582 title folder, plus its sha256. The version comes from
# ps5/app/version.hpp; the git tag is v<version>.
#
#   scripts/build-app.sh && scripts/release-app.sh
#
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
version=$(sed -n 's/^#define PS5LM_VERSION "\(.*\)"$/\1/p' "$root/ps5/app/version.hpp")
title=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["titleId"])' "$root/ps5/app/sce_sys/param.json")
app="$root/build/app-ps5/title/$title"
out="$root/build/release"
zip="$out/ps5lm-strata-v$version.zip"

[ -f "$app/eboot.bin" ] || { echo "release-app: build it first (scripts/build-app.sh)" >&2; exit 1; }
grep -q "^## \[$version\]" "$root/CHANGELOG.md" || { echo "release-app: CHANGELOG.md has no [$version] entry" >&2; exit 1; }
# The console compares contentVersion (NN.NNN.NNN) to tell an installed copy is
# outdated: major+1, minor, patch, so 0.8.2 ships as 01.008.002.
IFS=. read -r major minor patch <<< "$version"
content=$(printf '%02d.%03d.%03d' $((major + 1)) "$minor" "$patch")
grep -q "\"contentVersion\": \"$content\"" "$root/ps5/app/sce_sys/param.json" ||
    { echo "release-app: set contentVersion to $content in ps5/app/sce_sys/param.json" >&2; exit 1; }
mkdir -p "$out"
rm -f "$zip"
(cd "$(dirname "$app")" && zip -qr -X "$zip" "$title")
(cd "$out" && sha256sum "$(basename "$zip")" > "$(basename "$zip").sha256")
cp -f "$app/eboot.bin" "$out/eboot.bin"
cp -f "$app/sce_sys/param.json" "$out/param.json"
cp -f "$app/sce_sys/icon0.png" "$out/icon0.png"
cp -f "$app/payloads/ps5-exporter.elf" "$out/ps5-exporter.elf"
cp -f "$app/payloads/ps5-exporter-NOTICE.txt" "$out/ps5-exporter-NOTICE.txt"
python3 - "$version" "$content" "$title" "${RELEASE_TAG:-v$version-ci}" "$out" <<'PYEOF'
import hashlib, json, pathlib, sys
version, content, title, tag, out_dir = sys.argv[1:6]
out = pathlib.Path(out_dir)
files = []
for rel, asset in (
    ("eboot.bin", "eboot.bin"),
    ("sce_sys/param.json", "param.json"),
    ("sce_sys/icon0.png", "icon0.png"),
    ("payloads/ps5-exporter.elf", "ps5-exporter.elf"),
    ("payloads/ps5-exporter-NOTICE.txt", "ps5-exporter-NOTICE.txt"),
):
    data = (out / asset).read_bytes()
    files.append({
        "path": rel,
        "asset": asset,
        "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
    })
manifest = {
    "version": version,
    "contentVersion": content,
    "titleId": title,
    "tag": tag,
    "notes": f"PS5LM Strata v{version}",
    "files": files,
}
(out / "update-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
PYEOF
echo "release-app: $zip ($(du -h "$zip" | cut -f1))"
cat "$zip.sha256"
echo "release-app: generated $out/update-manifest.json"
