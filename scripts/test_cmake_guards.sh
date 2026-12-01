#!/bin/zsh
# CMake の構成の検査 (LEGACY-014 / R-2) のテスト。構成だけを行い、ビルドはしない (何もコピーされない)。
#   scripts/test_cmake_guards.sh [作業フォルダー]
# 作業フォルダーを省略すると、一時フォルダーを作って最後に消す。指定した場合は、その中の cmake-guard-* だけを作って消す。
# 誤った渡し方の構成が非ゼロで終わり、コピーの手順が生成されないことを確かめる。正しい渡し方 (自動コピー OFF) が通ることも確かめる。
set -u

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

# 依存ライブラリは取得し直さない (検査は取得より前にあるので、止まる場合は使われない)
common=(-DFETCHCONTENT_SOURCE_DIR_JUCE="$ROOT/external/_deps/juce-src" -DFETCHCONTENT_FULLY_DISCONNECTED=ON)

# expect <stop|pass> <説明> <cmake の引数...>
expect() {
    local want="$1" label="$2"; shift 2
    count=$((count + 1))
    local build="$WORK/cmake-guard-$count"
    rm -rf "$build"
    cmake -S "$ROOT" -B "$build" -G "Unix Makefiles" -DFETCHCONTENT_BASE_DIR="$build/_deps" "${common[@]}" "$@" > "$build.log" 2>&1
    local code=$?
    local copies=0

    if grep -rlq -e 'copyDir.cmake' -e 'Audio/Plug-Ins' "$build" --include='*.make' --include='Makefile' 2>/dev/null; then
        copies=1
    fi

    if [ "$want" = stop ]; then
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

[ $OWN_WORK -eq 1 ] && rmdir "$WORK" 2>/dev/null

if [ $failures -ne 0 ]; then
    echo "$failures of $count checks FAILED"
    exit 1
fi

echo "all $count checks passed"
