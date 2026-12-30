#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build one firmware variant. Source tools/env.sh first.
#
#   tools/build.sh <variant> [idf.py arguments...]
#
# Variants:
#   esp32s3     ESP32-S3 with 8 MB flash and 8 MB octal PSRAM (N8R8, N16R8)
#   emulator    the same for Espressif's QEMU, against a simulated cloud
#               (docs/testing.md); never for a board
#
# Example:
#   tools/build.sh esp32s3 -p /dev/cu.usbmodem101 flash monitor
#
# The build directory is build/<variant>, or $CHB_BUILD_ROOT/<variant>.

set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(dirname "$here")"

variant="${1:-}"
[ -n "$variant" ] || { sed -n '4,18p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
shift
[ $# -gt 0 ] || set -- build

all_defaults="$root/config/sdkconfig.defaults"
case "$variant" in
    esp32s3) ;;
    emulator) ;;
    *) echo "unknown variant: $variant" >&2; exit 2 ;;
esac

[ -n "${IDF_PATH:-}" ] || { echo "source tools/env.sh first" >&2; exit 1; }

matter=1
if [ "$(python3 "$here/chb_config.py" get CHB_MATTER)" = 0 ]; then
    matter=0
else
    all_defaults="$all_defaults;$root/config/sdkconfig.defaults.matter"
fi
# Last: it takes back what a board needs and QEMU hasn't.
[ "$variant" != emulator ] || all_defaults="$all_defaults;$root/config/sdkconfig.emulator"

# Signed with the key in keys/ (git-ignored) or CHB_SIGNING_KEY, unsigned
# without one; none is ever generated.
python3 "$here/chb_config.py" signing

build_dir="${CHB_BUILD_ROOT:-$root/build}/$variant"
export CHB_WITH_MATTER=$matter

cd "$root"
exec idf.py -B "$build_dir" \
    -D IDF_TARGET=esp32s3 \
    -D SDKCONFIG="$build_dir/sdkconfig" \
    -D SDKCONFIG_DEFAULTS="$all_defaults" \
    -D CHB_WITH_MATTER=$matter \
    "$@"
