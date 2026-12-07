#!/usr/bin/env bash
# Apply the A30 patches to the external submodules.
#
# The renderer/audio changes required by the port live in libultraship, and the
# asset path lives in Torch.  Both are kept as patches against the submodule
# commits pinned by this repository, so a normal clone plus this script
# reproduces the working tree without publishing forks.
#
# Usage: port/miyooa30/apply-patches.sh
# ============================================================================
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC_DIR="$(cd "${HERE}/../.." && pwd)"

git -C "${SRC_DIR}" submodule update --init --recursive

apply_patch() {
    local submodule="$1"
    local patch="$2"

    if git -C "${submodule}" apply --reverse --check "${patch}" >/dev/null 2>&1; then
        echo "already applied: ${patch##*/}"
        return
    fi
    if git -C "${submodule}" apply --check "${patch}" >/dev/null 2>&1; then
        git -C "${submodule}" apply "${patch}"
        echo "applied: ${patch##*/}"
        return
    fi

    echo "cannot apply ${patch##*/}: the submodule is not at the pinned revision" >&2
    echo "run: git -C '${SRC_DIR}' submodule update --init --recursive" >&2
    exit 1
}

apply_patch "${SRC_DIR}/external/libultraship" \
    "${HERE}/patches/libultraship-a30.patch"
apply_patch "${SRC_DIR}/external/torch" \
    "${HERE}/patches/torch-a30.patch"

echo "A30 submodule patches are in place."
