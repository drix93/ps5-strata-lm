#!/usr/bin/env bash
# Packages a built PS5 app folder as a 64K-cluster exFAT image for ShadowMountPlus.
#
# The app's files sit at the root of the image (/eboot.bin, /sce_sys/, /sce_module/,
# /assets/, /payloads/). Keep the default cluster size at 64K: smaller clusters have
# triggered console panics in other PS5 homebrew releases, whereas 64K matches the
# console's proven geometry.
#
# Usage:
#   scripts/make-exfat.sh <app-folder> <out.exfat> [label] [cluster-size] [--size-only]
#   EXFAT_SLACK_MB overrides free slack space inside the image (default 32).
#
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

size_only=0
args=()
for arg in "$@"; do
    case "$arg" in
        --size-only) size_only=1 ;;
        *) args+=("$arg") ;;
    esac
done
if [ "${#args[@]}" -gt 0 ]; then set -- "${args[@]}"; else set --; fi

app="${1:-}"
out="${2:-}"
label="${3:-PS5LMSTRATA}"
cluster="${4:-64K}"
slack_mb="${EXFAT_SLACK_MB:-32}"

if [ -z "$app" ] || [ -z "$out" ]; then
    echo "usage: $0 <app-folder> <out.exfat> [label] [cluster-size] [--size-only]" >&2
    exit 2
fi
[ -d "$app" ] || { echo "error: no such app folder: $app" >&2; exit 1; }
[ -f "$app/eboot.bin" ] || { echo "error: $app has no eboot.bin" >&2; exit 1; }
[ -f "$app/sce_sys/param.json" ] || { echo "error: $app has no sce_sys/param.json" >&2; exit 1; }

case "$cluster" in
    4K|4k) cluster_bytes=4096 ;;
    8K|8k) cluster_bytes=8192 ;;
    16K|16k) cluster_bytes=16384 ;;
    32K|32k) cluster_bytes=32768 ;;
    64K|64k) cluster_bytes=65536 ;;
    128K|128k) cluster_bytes=131072 ;;
    *) echo "error: cluster size must be 4K, 8K, 16K, 32K, 64K or 128K, not $cluster" >&2; exit 2 ;;
esac

read -r files bytes clusters < <(find "$app" -type f -printf '%s\n' |
    awk -v c="$cluster_bytes" '{ n++; b += $1; k += int(($1 + c - 1) / c) } END { print n + 0, b + 0, k + 0 }')
directories=$(find "$app" -type d | wc -l)
payload=$(( (clusters + directories) * cluster_bytes ))
slack=$(( slack_mb * 1024 * 1024 ))
size=$(( (payload + slack + 1048575) / 1048576 * 1048576 ))

mib() { awk -v b="$1" 'BEGIN { printf "%.1f MiB", b / 1048576 }'; }

echo "make-exfat: $app"
echo "make-exfat: $files files, $directories directories, $(mib "$bytes") of data, cluster $cluster ($cluster_bytes bytes), slack ${slack_mb} MiB"
echo "make-exfat: $clusters data clusters + $directories dir clusters = $(mib "$payload")"
echo "make-exfat: image $out: $size bytes ($(mib "$size"))"

if [ "$size_only" = 1 ]; then
    echo "make-exfat: --size-only, nothing written"
    exit 0
fi

[ "$(id -u)" = 0 ] || { echo "error: needs root to mount the image; run with sudo" >&2; exit 1; }
command -v mkfs.exfat >/dev/null || { echo "error: mkfs.exfat not found (install exfatprogs)" >&2; exit 1; }

mkdir -p "$(dirname "$out")"
rm -f "$out"
truncate -s "$size" "$out"

mkfs_out=$(mkfs.exfat -L "$label" -c "$cluster" "$out" 2>&1) || {
    echo "error: mkfs.exfat refused -c $cluster:" >&2
    printf '%s\n' "$mkfs_out" | sed 's/^/  /' >&2
    rm -f "$out"
    exit 1
}
printf '%s\n' "$mkfs_out" | sed 's/^/mkfs.exfat: /'

read -r shift_sector shift_cluster < <(od -An -tu1 -j 108 -N 2 "$out")
actual=$(( (1 << shift_sector) << shift_cluster ))
echo "make-exfat: boot sector sector=$((1 << shift_sector)) cluster=$actual"
if [ "$actual" != "$cluster_bytes" ]; then
    echo "error: boot sector cluster $actual != expected $cluster_bytes" >&2
    exit 1
fi

mnt=$(mktemp -d)
mounted=0
cleanup() {
    if [ "$mounted" = 1 ]; then
        umount "$mnt" 2>/dev/null || fusermount -u "$mnt" 2>/dev/null || true
    fi
    rmdir "$mnt" 2>/dev/null || true
}
trap cleanup EXIT

mount_image() {
    modprobe exfat 2>/dev/null || true
    if mount -o loop -t exfat "$out" "$mnt" 2>/dev/null; then
        echo "make-exfat: mounted via kernel exfat"
        return 0
    fi
    if command -v mount.exfat-fuse >/dev/null; then
        if mount.exfat-fuse "$out" "$mnt" 2>/dev/null; then
            echo "make-exfat: mounted via exfat-fuse"
            return 0
        fi
        local loop
        if loop=$(losetup -f --show "$out" 2>/dev/null); then
            if mount.exfat-fuse "$loop" "$mnt" 2>/dev/null; then
                echo "make-exfat: mounted via exfat-fuse on $loop"
                return 0
            fi
            losetup -d "$loop" 2>/dev/null || true
        fi
    fi
    return 1
}

mount_image || { echo "error: could not mount $out (install exfat-fuse or kernel exfat)" >&2; exit 1; }
mounted=1

cp -r "$app/." "$mnt/"
sync

src=$(find "$app" -type f | wc -l)
dst=$(find "$mnt" -type f | wc -l)
[ "$src" = "$dst" ] || { echo "error: copied $dst files, expected $src" >&2; exit 1; }
echo "make-exfat: copied $dst / $src files"

umount "$mnt" || fusermount -u "$mnt"
mounted=0

if command -v fsck.exfat >/dev/null; then
    if fsck_out=$(fsck.exfat -n "$out" 2>&1); then
        echo "make-exfat: fsck.exfat clean"
    else
        echo "error: fsck.exfat failed on $out:" >&2
        printf '%s\n' "$fsck_out" | sed 's/^/  /' >&2
        exit 1
    fi
fi

echo "make-exfat: wrote $out ($(stat -c%s "$out") bytes, $dst files)"
