#!/bin/zsh
# CMake の構成の検査 (LEGACY-014 / R-2) のテスト。構成だけを行い、ビルドはしない (何もコピーされない)。
#   scripts/test_cmake_guards.sh [作業フォルダー]
# 作業フォルダーを省略すると、一時フォルダーを作って最後に消す。指定した場合は、その中の cmake-guard-* だけを作って消す。
# 誤った渡し方の構成が非ゼロで終わり、コピーの手順が生成されないことを確かめる。正しい渡し方 (自動コピー OFF) が通ることも確かめる。
# 通る構成は、CheebowAudioKit SDK を固定したコミットで取得する (ネットワーク、または下の URL)。配布用ビルドの検査 (D-085) も確かめる。
#   POLYBRISK_KIT_SDK_REPOSITORY=<URL>  SDK をそこから取得する (例: 公開前の file://<ローカルの SDK のリポジトリー>)。すべての構成で使う
#   POLYBRISK_KIT_DIR=<CheebowAudioKit> 開発用の構成で、手元の開発用のリポジトリーを使う (-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT、
#                                       1 つの別の引数)。配布用の構成では使わない
set -u
DIST_ARGS=()
[ -n "${POLYBRISK_KIT_SDK_REPOSITORY:-}" ] && DIST_ARGS=("-DPOLYBRISK_KIT_SDK_REPOSITORY=$POLYBRISK_KIT_SDK_REPOSITORY")
KIT_ARGS=("${DIST_ARGS[@]}")
[ -n "${POLYBRISK_KIT_DIR:-}" ] && KIT_ARGS+=("-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=$POLYBRISK_KIT_DIR")
OVERRIDE="${POLYBRISK_KIT_DIR:-/nonexistent/CheebowAudioKit}"

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${1:-}"
OWN_WORK=0

if [ -z "$WORK" ]; then
    WORK="$(mktemp -d "${TMPDIR:-/tmp}/polybrisk-cmake-guards.XXXXXX")"
    OWN_WORK=1
fi

mkdir -p "$WORK"
failures=0
count=0

# JUCE は取得し直さない (取得済みのものを使う)。SDK は、通る構成が固定したコミットで取得する (ビルドフォルダーの中)。
# 配布用ビルドは FETCHCONTENT_FULLY_DISCONNECTED を拒むので、ここでは使わない
common=(-DFETCHCONTENT_SOURCE_DIR_JUCE="$ROOT/external/_deps/juce-src")

# expect <stop|pass> <説明> <cmake の引数...>
# EXTRA (Kit の引数。なければ KIT_ARGS) と SAYS (出力に含まれるべき文) は、1 回の呼び出しに使う。
expect() {
    local want="$1" label="$2"; shift 2
    count=$((count + 1))
    local build="$WORK/cmake-guard-$count"
    rm -rf "$build"
    local -a extra
    if [ -n "${EXTRA_SET:-}" ]; then extra=("${EXTRA[@]}"); else extra=("${KIT_ARGS[@]}"); fi
    cmake -S "$ROOT" -B "$build" -G "Unix Makefiles" -DFETCHCONTENT_BASE_DIR="$build/_deps" "${common[@]}" "$@" "${extra[@]}" > "$build.log" 2>&1
    local code=$?
    local copies=0

    if grep -rlq -e 'copyDir.cmake' -e 'Audio/Plug-Ins' "$build" --include='*.make' --include='Makefile' 2>/dev/null; then
        copies=1
    fi

    if [ -n "${SAYS:-}" ] && ! grep -qF -- "$SAYS" "$build.log"; then
        echo "FAIL  the output does not say \"$SAYS\": $label"
        tail -5 "$build.log"
        failures=$((failures + 1))
    elif [ "$want" = stop ]; then
        if [ $code -ne 0 ] && [ $copies -eq 0 ]; then
            echo "ok    stopped: $label"
        else
            echo "FAIL  not stopped (exit $code, copy step generated: $copies): $label"
            failures=$((failures + 1))
        fi
    else
        if [ $code -eq 0 ] && [ $copies -eq 0 ] && grep -qx 'POLYBRISK_COPY_PLUGIN:BOOL=OFF' "$build/CMakeCache.txt"; then
            echo "ok    passed:  $label"
        else
            echo "FAIL  expected a clean configure with auto-copy OFF (exit $code, copy step generated: $copies): $label"
            tail -5 "$build.log"
            failures=$((failures + 1))
        fi
    fi

    rm -rf "$build" "$build.log"
}

# 1 つの文字列にまとめた引数 (zsh は、引用符のない変数を分割しない。ここでは引用符で同じ形を作る)
expect stop "merged string, POLYBRISK_COPY_PLUGIN first" \
    "-DPOLYBRISK_COPY_PLUGIN=OFF -DCMAKE_BUILD_TYPE=Release -DJUCE_COPY_PLUGIN_AFTER_BUILD=OFF"
expect stop "merged string, POLYBRISK_COPY_PLUGIN not first (CMAKE_BUILD_TYPE first)" \
    "-DCMAKE_BUILD_TYPE=Release -DPOLYBRISK_COPY_PLUGIN=OFF -DJUCE_COPY_PLUGIN_AFTER_BUILD=OFF"
expect stop "merged string, POLYBRISK_COPY_PLUGIN last" \
    "-DPOLYBRISK_BUILD_TESTS=ON -DPOLYBRISK_DEV_IDENTITY=ON -DPOLYBRISK_COPY_PLUGIN=OFF"
expect stop "merged string with typed options" \
    "-DCMAKE_BUILD_TYPE:STRING=Release -DPOLYBRISK_COPY_PLUGIN:BOOL=OFF"
expect stop "merged string in the middle of separate arguments" \
    -DPOLYBRISK_BUILD_TESTS=ON "-DCMAKE_BUILD_TYPE=Release -DPOLYBRISK_COPY_PLUGIN=OFF"

# -D と名前のあいだに空白を置く形 (cmake は "-D 名前=値" も受け付けるので、まとめた文字列の残りが先頭の値に入る)
expect stop "merged string, a space after every -D" \
    "-D CMAKE_BUILD_TYPE=Release -D POLYBRISK_COPY_PLUGIN=OFF"
expect stop "merged string, a space after the second -D only" \
    "-DCMAKE_BUILD_TYPE=Release -D POLYBRISK_COPY_PLUGIN=OFF"

# 値が ON / OFF でない
expect stop "POLYBRISK_COPY_PLUGIN=1" -DPOLYBRISK_COPY_PLUGIN=1
expect stop "POLYBRISK_COPY_PLUGIN=off (lower case)" -DPOLYBRISK_COPY_PLUGIN=off

# 製品の識別子 + 自動コピー ON
expect stop "release identity with auto-copy ON" -DPOLYBRISK_DEV_IDENTITY=OFF -DPOLYBRISK_COPY_PLUGIN=ON
expect stop "release identity with the default auto-copy" -DPOLYBRISK_DEV_IDENTITY=OFF

# 正しい渡し方
expect pass "separate arguments, auto-copy OFF (development identity)" \
    -DCMAKE_BUILD_TYPE=Release -DPOLYBRISK_COPY_PLUGIN=OFF -DJUCE_COPY_PLUGIN_AFTER_BUILD=OFF
expect pass "separate arguments, auto-copy OFF (release identity, universal: as scripts/package.sh)" \
    -DCMAKE_BUILD_TYPE=Release "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64" -DPOLYBRISK_DEV_IDENTITY=OFF -DPOLYBRISK_COPY_PLUGIN=OFF -DPOLYBRISK_BUILD_TESTS=OFF

# 配布用ビルド (scripts/package.sh): 固定した SDK だけ
PACKAGE=(-DCMAKE_BUILD_TYPE=Release "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64" -DPOLYBRISK_DISTRIBUTION_BUILD=ON -DPOLYBRISK_DEV_IDENTITY=OFF -DPOLYBRISK_COPY_PLUGIN=OFF -DPOLYBRISK_BUILD_TESTS=OFF)
EXTRA_SET=1
EXTRA=("${DIST_ARGS[@]}")
# 固定した版は CMakeLists.txt から読む (版を上げるたびにここを直さない。6E-3 で 0.2.0 のままだった)
PINNED_SDK_VERSION="$(sed -n 's/^set(POLYBRISK_KIT_SDK_VERSION "\(.*\)")$/\1/p' "$ROOT/CMakeLists.txt")"
[ -n "$PINNED_SDK_VERSION" ] || { echo "cannot read POLYBRISK_KIT_SDK_VERSION from CMakeLists.txt"; exit 1; }
SAYS="the pinned SDK $PINNED_SDK_VERSION" expect pass "distribution build as scripts/package.sh (the pinned SDK, verified)" "${PACKAGE[@]}"
EXTRA=("${DIST_ARGS[@]}" "-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=$OVERRIDE")
SAYS="does not accept the local CheebowAudioKit" expect stop "distribution build with a local CheebowAudioKit" "${PACKAGE[@]}"
EXTRA=("${DIST_ARGS[@]}")
SAYS="needs POLYBRISK_DEV_IDENTITY=OFF" expect stop "distribution build with the development identity" \
    -DCMAKE_BUILD_TYPE=Release -DPOLYBRISK_DISTRIBUTION_BUILD=ON -DPOLYBRISK_COPY_PLUGIN=OFF
SAYS="does not accept FETCHCONTENT_FULLY_DISCONNECTED" expect stop "distribution build with FetchContent disconnected" \
    "${PACKAGE[@]}" -DFETCHCONTENT_FULLY_DISCONNECTED=ON
SAYS="FETCHCONTENT_UPDATES_DISCONNECTED_CHEEBOWAUDIOKIT=ON: the SDK" expect stop "distribution build with the SDK's updates disconnected" \
    "${PACKAGE[@]}" -DFETCHCONTENT_UPDATES_DISCONNECTED_CHEEBOWAUDIOKIT=ON
unset EXTRA_SET EXTRA
# 手元の Kit がキャッシュに残ったビルドフォルダーを、配布用ビルドに使う
count=$((count + 1))
reuse="$WORK/cmake-guard-$count"
rm -rf "$reuse"
cmake -S "$ROOT" -B "$reuse" -G "Unix Makefiles" -DFETCHCONTENT_BASE_DIR="$reuse/_deps" "${common[@]}" -DCMAKE_BUILD_TYPE=Release -DPOLYBRISK_COPY_PLUGIN=OFF \
      -DPOLYBRISK_BUILD_TESTS=OFF "${DIST_ARGS[@]}" "-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=$OVERRIDE" > "$reuse.log" 2>&1
cmake -S "$ROOT" -B "$reuse" -G "Unix Makefiles" -DPOLYBRISK_DISTRIBUTION_BUILD=ON -DPOLYBRISK_DEV_IDENTITY=OFF -DPOLYBRISK_COPY_PLUGIN=OFF \
      >> "$reuse.log" 2>&1
if [ $? -ne 0 ] && grep -qF "possibly left in the CMake cache" "$reuse.log"; then
    echo "ok    stopped: distribution build in a folder whose cache still has a local CheebowAudioKit"
else
    echo "FAIL  not stopped: distribution build in a folder whose cache still has a local CheebowAudioKit"
    failures=$((failures + 1))
fi
rm -rf "$reuse" "$reuse.log"
if [ -n "${POLYBRISK_KIT_DIR:-}" ]; then
    SAYS="local development checkout" expect pass "development build with the local CheebowAudioKit (says so)" \
        -DCMAKE_BUILD_TYPE=Release -DPOLYBRISK_COPY_PLUGIN=OFF -DPOLYBRISK_BUILD_TESTS=OFF
fi

[ $OWN_WORK -eq 1 ] && rmdir "$WORK" 2>/dev/null

if [ $failures -ne 0 ]; then
    echo "$failures of $count checks FAILED"
    exit 1
fi

echo "all $count checks passed"
