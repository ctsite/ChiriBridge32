# SPDX-License-Identifier: GPL-3.0-or-later
#
# Pinned SDK versions. tools/setup_sdks.sh installs exactly these, and CI
# builds with them. Bump them together, and check the storage formats of
# ESP-IDF, esp-matter and esp-homekit-sdk before a release that changes
# them (docs/architecture.md#compatibility-across-versions).

CHB_IDF_VERSION="v6.0.2"
CHB_MATTER_BRANCH="release/v1.6.1"
CHB_MATTER_COMMIT="3bf7aa53c212d5ef42b76515b202d35405ab3c1d"
CHB_HOMEKIT_COMMIT="613f0a755eccfe7f1ec8f0163e70f151484e5d9b"
