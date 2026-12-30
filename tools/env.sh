# SPDX-License-Identifier: GPL-3.0-or-later
#
# Source this file to get a shell that can build ChiriBridge32:
#
#   . tools/env.sh
#
# It activates the pinned ESP-IDF and esp-matter installed by
# tools/setup_sdks.sh (default location ~/esp, override with CHB_SDK_DIR).

CHB_SDK_DIR="${CHB_SDK_DIR:-$HOME/esp}"
_chb_here="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)"
. "$_chb_here/sdk_versions.sh"

# ESP-IDF's Python environment is tied to the interpreter that created it.
if [ -z "$CHB_PYTHON" ] && [ -x /opt/homebrew/opt/python@3.12/libexec/bin/python3 ]; then
    CHB_PYTHON=/opt/homebrew/opt/python@3.12/libexec/bin/python3
fi
if [ -n "$CHB_PYTHON" ]; then
    export PATH="$(dirname "$CHB_PYTHON"):$PATH"
fi

export IDF_PATH="$CHB_SDK_DIR/esp-idf-$CHB_IDF_VERSION"
export ESP_MATTER_PATH="$CHB_SDK_DIR/esp-matter"
export HOMEKIT_PATH="$CHB_SDK_DIR/esp-homekit-sdk"

. "$IDF_PATH/export.sh" > /dev/null 2>&1
. "$ESP_MATTER_PATH/export.sh" > /dev/null 2>&1 || true

# Cache the Matter build between runs.
export IDF_CCACHE_ENABLE=1
unset _chb_here
echo "ChiriBridge32: ESP-IDF $CHB_IDF_VERSION, esp-matter $CHB_MATTER_BRANCH, esp-homekit-sdk ${CHB_HOMEKIT_COMMIT:0:7}"
