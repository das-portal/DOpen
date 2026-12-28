#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 ]]; then
    printf 'Usage: %s IMAGE.hdf [PARTITION_INDEX]\n' "$0" >&2
    exit 2
fi

project_root=$(cd -- "$(dirname -- "$0")" && pwd)
helper=${DOPEN_PFS3FS:-$project_root/build/dopen-pfs3fs}
image=$1
partition=${2:-}
test_root=$(mktemp -d "${TMPDIR:-/tmp}/dopen-low-stack.XXXXXX")
test_image=$test_root/test.hdf
mountpoint=$test_root/mount
backups=$test_root/backups

cleanup() {
    if mountpoint -q -- "$mountpoint"; then
        fusermount3 -u -- "$mountpoint" 2>/dev/null || true
    fi
    if mountpoint -q -- "$mountpoint"; then echo "Still mounted. Preserved $test_root" >&2; return 1; fi
    rm -rf -- "$test_root"
}
trap cleanup EXIT

if [[ ! -x $helper ]]; then
    printf 'Mount helper not found: %s\nBuild DOpen first.\n' "$helper" >&2
    exit 1
fi
if [[ ! -f $image ]]; then
    printf 'Test image not found: %s\n' "$image" >&2
    exit 1
fi

cp --reflink=auto -- "$image" "$test_image"
mkdir -p -- "$mountpoint" "$backups"

args=(--read-write --image "$test_image" --mountpoint "$mountpoint" --backup-dir "$backups")
if [[ -n $partition ]]; then
    args+=(--partition "$partition")
fi

(
    ulimit -s 1024
    "$helper" "${args[@]}" &
    helper_pid=$!
    for _ in $(seq 1 300); do
        if mountpoint -q -- "$mountpoint"; then
            fusermount3 -u -- "$mountpoint"
            wait "$helper_pid"
            exit 0
        fi
        if ! kill -0 "$helper_pid" 2>/dev/null; then
            wait "$helper_pid"
            exit $?
        fi
        sleep 0.1
    done
    kill "$helper_pid" 2>/dev/null || true
    wait "$helper_pid" 2>/dev/null || true
    printf 'Timed out waiting for the writable mount.\n' >&2
    exit 1
)

backup=$(find "$backups" -maxdepth 1 -type f -name '*.bak' -print -quit)
if [[ -z $backup ]] || ! cmp -s -- "$test_image" "$backup"; then
    printf 'Writable mount completed but its backup did not verify.\n' >&2
    exit 1
fi

printf 'PASS: writable mount and verified backup with a 1 MiB stack limit\n'
