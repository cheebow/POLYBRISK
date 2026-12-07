#!/bin/zsh
# The configuration guards of POLYBRISK, tested: wrong ways of passing options, a forbidden auto-copy and a
# distribution build that would not use the pinned SDK must stop the configuration; the right ways must pass with
# the auto-copy OFF. Only configures: nothing is built, so nothing can be copied.
#
# The cases are those of the series (CheebowAudioKit-Shared, cmake/cheebow_product_guards.sh: the same file tests
# every product). This script finds that file - in the pinned commit of the shared library, or in the local
# checkout given with POLYBRISK_KIT_DIR - and passes POLYBRISK's option names to it.
#
#   scripts/test_cmake_guards.sh [work folder]     (default: a new temporary folder, removed afterwards)
#   POLYBRISK_KIT_SDK_REPOSITORY=<URL>  fetch the shared library from there (e.g. file://<local export> before it is published)
#   POLYBRISK_KIT_DIR=<CheebowAudioKit>  development configurations use this local development checkout
#                                    (-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT); distribution configurations never do
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${1:-}"
OWN_WORK=0
if [ -z "$WORK" ]; then
    WORK="$(mktemp -d "${TMPDIR:-/tmp}/polybrisk-guards.XXXXXX")"
    OWN_WORK=1
fi
mkdir -p "$WORK"
pinned() { sed -n "s/^set(POLYBRISK_KIT_SDK_$1 \"\([^\"]*\)\".*/\1/p" "$ROOT/CMakeLists.txt" | head -1; }
VERSION="$(pinned VERSION)"
COMMIT="$(pinned COMMIT)"
REPOSITORY="${POLYBRISK_KIT_SDK_REPOSITORY:-$(pinned REPOSITORY)}"
ARGS=()
if [ -n "${POLYBRISK_KIT_DIR:-}" ]; then
    DRIVER="$POLYBRISK_KIT_DIR/cmake/cheebow_product_guards.sh"
    ARGS+=(--kit-dir "$POLYBRISK_KIT_DIR")
else
    # the driver of the pinned commit (the shared library is small: a full clone)
    rm -rf "$WORK/shared"
    git clone -q "$REPOSITORY" "$WORK/shared" && git -C "$WORK/shared" checkout -q --detach "$COMMIT"
    if [ "$(git -C "$WORK/shared" rev-parse HEAD 2>/dev/null)" != "$COMMIT" ]; then
        echo "FAIL  the shared library at $COMMIT could not be fetched from $REPOSITORY" >&2
        exit 1
    fi
    DRIVER="$WORK/shared/cmake/cheebow_product_guards.sh"
fi
[ -n "${POLYBRISK_KIT_SDK_REPOSITORY:-}" ] && ARGS+=(--sdk-repository "$POLYBRISK_KIT_SDK_REPOSITORY")
# JUCE that this product already fetched (external/_deps): not downloaded again. The product's own check decides
# whether it is the pinned version.
[ -d "$ROOT/external/_deps/juce-src/modules" ] && ARGS+=(--source "JUCE=$ROOT/external/_deps/juce-src")
zsh "$DRIVER" --root "$ROOT" --work "$WORK" --prefix POLYBRISK --sdk-version "$VERSION" \
    --copy POLYBRISK_COPY_PLUGIN --dev POLYBRISK_DEV_IDENTITY --tests POLYBRISK_BUILD_TESTS --dependency JUCE "${ARGS[@]}"
code=$?
rm -rf "$WORK/shared"
[ $OWN_WORK -eq 1 ] && rm -rf "$WORK"
exit $code
