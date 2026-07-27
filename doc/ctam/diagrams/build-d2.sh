#!/usr/bin/env bash
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
#
# The one real rendering implementation behind every doc/ctam/diagrams/*/build.sh.
#
#   ./build-d2.sh <dir> [<dir> ...]
#
# For each NN-*.d2 in <dir>: d2 compiles it to .svg, then rsvg-convert (librsvg)
# rasterizes that .svg to .png. rsvg-convert is preferred over d2's own PNG export
# because that one needs a headless browser; librsvg is small, reliable, and decodes
# the fonts d2 embeds in the SVG.
#
# Both the .svg and the .png are committed, so the diagrams render in plain Markdown
# viewers without anyone installing the D2 toolchain. A .d2 change without its
# regenerated twins is an incomplete change.
#
# Without a local d2, falls back to the terrastruct/d2 container:
#
#   docker run --rm -v "$PWD:/work" -w /work terrastruct/d2:latest d2 in.d2 out.svg
#
# The PNG step has no container fallback — if rsvg-convert is missing, the SVGs are
# still written and the script says which PNGs went stale.

export LC_ALL=C
set -euo pipefail

PAD=40      # d2 canvas padding, in px
ZOOM=1.4    # png scale factor relative to the svg's intrinsic size

have() { command -v "$1" >/dev/null 2>&1; }

if have d2; then
    D2_MODE=local
elif have docker; then
    D2_MODE=docker
    echo "note: no local d2, falling back to the terrastruct/d2 container" >&2
else
    echo "error: need either d2 (brew install d2) or docker on PATH" >&2
    exit 1
fi

if ! have rsvg-convert; then
    echo "warning: rsvg-convert not found (brew install librsvg); PNGs will not be regenerated" >&2
fi

compile_svg() {
    local dir=$1 base=$2
    case "${D2_MODE}" in
        local)
            d2 --pad "${PAD}" "${dir}/${base}.d2" "${dir}/${base}.svg"
            ;;
        docker)
            docker run --rm -v "$(cd "${dir}" && pwd):/work" -w /work \
                terrastruct/d2:latest \
                d2 --pad "${PAD}" "${base}.d2" "${base}.svg"
            ;;
    esac
}

render_dir() {
    local dir=$1
    [ -d "${dir}" ] || { echo "error: no such directory: ${dir}" >&2; exit 1; }

    local found=0 stale_png=0
    for src in "${dir}"/[0-9][0-9]-*.d2; do
        [ -e "${src}" ] || continue
        found=1
        local base
        base=$(basename "${src}" .d2)

        compile_svg "${dir}" "${base}"

        if have rsvg-convert; then
            rsvg-convert -z "${ZOOM}" -o "${dir}/${base}.png" "${dir}/${base}.svg"
            echo "  ${base}.d2 -> .svg + .png"
        else
            stale_png=1
            echo "  ${base}.d2 -> .svg   (${base}.png NOT regenerated)"
        fi
    done

    if [ "${found}" -eq 0 ]; then
        echo "error: no NN-*.d2 files in ${dir}" >&2
        exit 1
    fi
    if [ "${stale_png}" -eq 1 ]; then
        echo "warning: PNGs in ${dir} are stale — do not commit until librsvg is installed" >&2
    fi
}

if [ "$#" -eq 0 ]; then
    echo "usage: $0 <dir> [<dir> ...]" >&2
    exit 1
fi

for target in "$@"; do
    echo "rendering ${target}"
    render_dir "${target}"
done
