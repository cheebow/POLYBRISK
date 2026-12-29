cmake_minimum_required(VERSION 3.22)

# 対象環境 (SPEC §1 / docs/DECISIONS.md D-077)。project() より前に設定する。
# 開発用のビルドは arm64 だけ (速い)。配布用は scripts/package.sh が arm64 + x86_64 の Universal でビルドする。
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version")
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Target architectures")

project(PolyBrisk VERSION 0.2.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    # ソースは BOM なしの UTF-8。指定しないと、MSVC はシステムのコードページ (日本語の Windows では 932) で読む。
    # ここより後に追加する JUCE と CheebowAudioKit-Shared のソースにも付く。
    add_compile_options(/utf-8)
endif()

option(POLYBRISK_COPY_PLUGIN "Development builds only: copy the built AU/VST3 into ~/Library/Audio/Plug-Ins (the default is OFF)" OFF)

# 開発用のビルドは、製品版とは別のプラグイン「POLYBRISK Dev」にする (D-078)。
# インストーラーで入れた製品版 (/Library) と、開発用のコピー (~/Library) が、同じ名前・同じ識別子で重複しないようにするため。
# 配布用 (scripts/package.sh) は OFF にして、製品の名前と識別子でビルドする。
option(POLYBRISK_DEV_IDENTITY "Build as the separate plugin 'POLYBRISK Dev' (own name and IDs) instead of the release identity" ON)
option(POLYBRISK_BUILD_TESTS "Build the unit test runner" ON)


# ---------------------------------------------------------------------------
# CheebowAudioKit SDK (Core と共通 UI。docs/DECISIONS.md D-085、D-087)
# ---------------------------------------------------------------------------
# 安全なファイルの書き込み・フォルダーのロック (SafeFile、FolderLock) と、JUCE の JSON パーサーへ渡す前の数値の検査
# (jsonHasUnsafeNumber) は、CheebowAudioKit の Core を使う (JUCE に依存しない)。エディターの土台 (テーマと LookAndFeel、
# ノブとスライダーの操作、キーボードフォーカスの扱い、メーター、ホイール) は、共通 UI (CheebowAudioKit::juce_ui) を使う。
# 値でない文字列で今の値を動かさないホストのパラメーター (CheckedFloatParameter・CheckedIntParameter。解析の規則は POLYBRISK が渡す) は、
# CheebowAudioKit::juce_parameters を使う (D-089)。
# User プリセットの版の文字列と、版で決める置き換え・改名・削除の規則は、CheebowAudioKit::juce_preset_rules を使う (D-090)。
# ホストへの通知の中継の骨組み (ラッパーのリスナーを預かる、スレッドごとに貯める、JUCE と同じ順で渡す) は、
# CheebowAudioKit::juce_host を使う (D-091。貯める種類と、古くなった通知の扱いは POLYBRISK の方針: src/state/HostNotifier.h)。
# 共通 UI は、下で取得する POLYBRISK の JUCE でコンパイルする (Kit は JUCE を取得しない)。CheebowAudioKit は
# 非公開のリポジトリーで開発され、製品が使う部分は、そこから生成した CheebowAudioKit SDK として公開されている
# (SDK の 1 つのコミット = Kit の 1 つのコミットの書き出し。SDK-MANIFEST.json に記録)。POLYBRISK は SDK の完全なコミットに固定する。
#   POLYBRISK_KIT_SDK_COMMIT    SDK のコミット (SDK のリポジトリーのコミット)
#   POLYBRISK_KIT_SOURCE_COMMIT 書き出しの元の CheebowAudioKit のコミット (別のリポジトリー、別の SHA)
# リポジトリーの URL は変えられる (例: 公開前のローカルの SDK のリポジトリー)。内容を決めるのは、固定したコミットの SHA だけ。
#
# 開発: -DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=<手元の CheebowAudioKit> で、開発用のリポジトリーを使える (SDK を書き出さずに、
# Kit と POLYBRISK を一緒に変えるため)。構成のときに、それが POLYBRISK_KIT_SOURCE_COMMIT と同じかを表示する (違えば警告)。
# 配布 (-DPOLYBRISK_DISTRIBUTION_BUILD=ON、scripts/package.sh): 手元の Kit を使わない (キャッシュに残ったものも)、FetchContent の
# 切り離しを使わない、製品版の識別子、自動コピーなし。取得したあと、固定した SDK のコミットそのもので、変更・追加・欠けがないこと
# (SDK-MANIFEST.json) を確かめる。
# 0.18.0: published (tag v0.18.0). About and the update check know Windows: the process architecture with MSVC, the
# Windows version, and the "platforms" part of versions.json (a Windows build never shows the macOS release). D-115.
# (0.17.0 was the first pinned version with the Windows file layer: FileStamp::sameFileAs, D-102, D-106.)
set(POLYBRISK_KIT_SDK_VERSION "0.18.0")
set(POLYBRISK_KIT_SDK_COMMIT "4addbaed33e6206f3584ee6d977cac66530a5f57")
set(POLYBRISK_KIT_SOURCE_COMMIT "1a3c16af4ba7d5b632411fc843ff1104c89ba0c4")
# The public repository was renamed from CheebowAudioKit-SDK to CheebowAudioKit-Shared (2026-12-07); the old URL
# redirects, history, tags and commit SHAs are the same. The name inside SDK-MANIFEST.json ("CheebowAudioKit-SDK",
# checked below) identifies the manifest and was not renamed.
set(POLYBRISK_KIT_SDK_REPOSITORY "https://github.com/cheebow/CheebowAudioKit-Shared.git" CACHE STRING
    "Git URL of the CheebowAudioKit SDK (the pinned commit decides the content)")
option(POLYBRISK_DISTRIBUTION_BUILD "Distribution build (scripts/package.sh): release identity, no auto-copy, the pinned SDK only" OFF)

# Before the shared library is fetched (so these cannot come from it): a distribution build does not use a local
# CheebowAudioKit (also not one left in the cache) and does not skip the fetch of the pinned commit.
set(_polybrisk_kit_override "")
if(DEFINED FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT AND NOT "${FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT}" STREQUAL "")
    set(_polybrisk_kit_override "${FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT}")
endif()
if(POLYBRISK_DISTRIBUTION_BUILD)
    if(NOT _polybrisk_kit_override STREQUAL "")
        message(FATAL_ERROR "A distribution build does not accept the local CheebowAudioKit FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT="
                            "\"${_polybrisk_kit_override}\" (possibly left in the CMake cache): it builds from the pinned SDK only. "
                            "Use a new build folder without it.")
    endif()
    foreach(_polybrisk_disconnected FETCHCONTENT_FULLY_DISCONNECTED FETCHCONTENT_UPDATES_DISCONNECTED FETCHCONTENT_UPDATES_DISCONNECTED_CHEEBOWAUDIOKIT)
        if(${_polybrisk_disconnected})
            message(FATAL_ERROR "A distribution build does not accept ${_polybrisk_disconnected}=ON: the SDK must be fetched at the pinned commit")
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# CheebowAudioKit-Shared: fetch, the build checks it brings (cmake/CheebowProductBuild.cmake), and the dependencies
# ---------------------------------------------------------------------------
# The shared library is fetched here and added further down, after JUCE (SOURCE_SUBDIR names a folder without a
# CMakeLists.txt, so FetchContent_MakeAvailable fetches and does not add it): its checks run before anything else
# is fetched or configured. The checks are the same for every product of the series:
#   - the auto-copy of built plug-ins is OFF unless an explicit development build asks for it (never a
#     distribution build, CI, or a build with -DCHEEBOW_FORBID_PLUGIN_COPY=ON); values that are not exactly
#     ON / OFF, several -D options in one string and contradicting settings stop the configuration
#   - the fetched library is the pinned export (SDK-MANIFEST.json), or it says what it is instead
#   - the dependencies are the pinned ones
# 依存のソースの取得先 (ビルドフォルダーの間で共有: 取得は 1 回)。include(FetchContent) より前に設定する。
# 共有するのはソースだけ: 依存のビルド (オブジェクト、ライブラリー) は、それぞれのビルドフォルダーの _deps/<名前>-build に作る
# (構成の違うビルドの生成物が混ざらない)。配布用ビルドと検証用ビルドは、共有のソースの中身を固定のハッシュと照合する。
set(FETCHCONTENT_BASE_DIR "${CMAKE_SOURCE_DIR}/external/_deps" CACHE PATH "")
include(FetchContent)
FetchContent_Declare(CheebowAudioKit GIT_REPOSITORY "${POLYBRISK_KIT_SDK_REPOSITORY}" GIT_TAG "${POLYBRISK_KIT_SDK_COMMIT}" SOURCE_SUBDIR cmake)
FetchContent_MakeAvailable(CheebowAudioKit)
if(POLYBRISK_DISTRIBUTION_BUILD)
    # Before any code of the fetched tree runs: it is the pinned commit, with nothing changed or added.
    find_package(Git REQUIRED)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${cheebowaudiokit_SOURCE_DIR}" rev-parse HEAD
                    OUTPUT_VARIABLE _polybrisk_kit_head OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${cheebowaudiokit_SOURCE_DIR}" status --porcelain --untracked-files=all
                    OUTPUT_VARIABLE _polybrisk_kit_status OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT _polybrisk_kit_head STREQUAL POLYBRISK_KIT_SDK_COMMIT OR NOT _polybrisk_kit_status STREQUAL "")
        message(FATAL_ERROR "The CheebowAudioKit SDK in ${cheebowaudiokit_SOURCE_DIR} is not the pinned commit ${POLYBRISK_KIT_SDK_COMMIT}: "
                            "it is at \"${_polybrisk_kit_head}\", changed or added files: \"${_polybrisk_kit_status}\"")
    endif()
endif()
if(NOT EXISTS "${cheebowaudiokit_SOURCE_DIR}/cmake/CheebowProductBuild.cmake")
    message(FATAL_ERROR "POLYBRISK needs CheebowAudioKit-Shared 0.13.0 or later (cmake/CheebowProductBuild.cmake), "
                        "which ${cheebowaudiokit_SOURCE_DIR} does not have")
endif()
include("${cheebowaudiokit_SOURCE_DIR}/cmake/CheebowProductBuild.cmake")
cheebow_product_check_copy(PREFIX POLYBRISK COPY_VARIABLE POLYBRISK_COPY_PLUGIN DEV_VARIABLE POLYBRISK_DEV_IDENTITY DISTRIBUTION_VARIABLE POLYBRISK_DISTRIBUTION_BUILD)
# SOURCE_PATHS: 下で file(GLOB) が読むフォルダー。配布用ビルドは、そこに Git が無視するファイルがあれば止まる
# (作業ツリーに未コミット・未追跡のファイルがあっても止まる): 1 つのコミットのファイルだけから作る。
cheebow_product_verify_shared(PREFIX POLYBRISK DISTRIBUTION_VARIABLE POLYBRISK_DISTRIBUTION_BUILD SOURCE_PATHS presets)

# ---------------------------------------------------------------------------
# JUCE 9 (コミットハッシュで固定。docs/DECISIONS.md D-001)
# ---------------------------------------------------------------------------
# include(FetchContent) より前に設定する (Debug / Release のビルドディレクトリで共有)
set(POLYBRISK_JUCE_TAG "9.0.6")
set(POLYBRISK_JUCE_COMMIT "654bdbc7a9db0dae90849b44abe91f339e9f0768")
# アーカイブの SHA-256 (CheebowAudioKit と SONOVEIL・FXtend の記録と同じ値)。取得したものが違えば、黙って別の JUCE でビルドせずに止まる。
set(POLYBRISK_JUCE_ARCHIVE_SHA256 "152ac7a137bf738454ee49309ae969d0ae3abdeef7ebf1fb0c479c1f9ccc39b9")
# そのコミットの中身のハッシュ (modules、extras/Build、CMakeLists.txt。共有ライブラリーの cmake/CheebowJuce.cmake と同じ値)。
# 配布用ビルド、検証用ビルド (-DCHEEBOW_VERIFY_DEPENDENCY_CONTENT=ON)、Git の作業ツリーでない手元のソースで照合する。
set(POLYBRISK_JUCE_TREE_SHA256 "2a6559e25b08315e07b6740c33613bc31edd4c864f2c5b05fa5113c5803b299b")
# 手元の JUCE (-DFETCHCONTENT_SOURCE_DIR_JUCE) を使うときも、固定した版 (Git の作業ツリーならコミットも) でなければ止まる。
cheebow_product_fetch_dependency(NAME JUCE REPOSITORY https://github.com/juce-framework/JUCE VERSION "${POLYBRISK_JUCE_TAG}"
    COMMIT "${POLYBRISK_JUCE_COMMIT}" SHA256 "${POLYBRISK_JUCE_ARCHIVE_SHA256}"
    TREE_SHA256 "${POLYBRISK_JUCE_TREE_SHA256}" TREE_PATHS modules extras/Build)

# The shared library itself: Core, and the parts built with this product's JUCE (added above).
set(CHEEBOW_KIT_WITH_JUCE ON CACHE BOOL "POLYBRISK uses the Kit's Core and the parts built with POLYBRISK's JUCE" FORCE)
# このビルドフォルダーの中でビルドする (ほかのビルドフォルダーと共有する場所ではビルドしない)。
add_subdirectory("${cheebowaudiokit_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/_deps/cheebowaudiokit-build" EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# polybrisk_dsp: JUCE / UI / ファイルI/O / JSON に依存しない純粋な C++ DSP
# ---------------------------------------------------------------------------
add_library(polybrisk_dsp STATIC
    src/fx/FxChain.cpp
    src/rhythm/Arpeggiator.cpp
    src/synth/Envelopes.cpp
    src/synth/Filters.cpp
    src/synth/SynthEngine.cpp
    src/synth/Unison.cpp
    src/synth/Voice.cpp)
target_include_directories(polybrisk_dsp PUBLIC src)
if(MSVC)
    # MSVC は GCC / Clang の形式の警告オプションを受け付けない (-Wall は /Wall になり、標準ヘッダーの警告まで出る)
    target_compile_options(polybrisk_dsp PRIVATE /W4)
else()
    target_compile_options(polybrisk_dsp PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
endif()
set_target_properties(polybrisk_dsp PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---------------------------------------------------------------------------
# プラグインとテストが共有する JUCE 依存ソース (state + processor)
# ---------------------------------------------------------------------------
set(POLYBRISK_SHARED_SOURCES
    src/state/HostNotifier.cpp
    src/state/MetaState.cpp
    src/state/NumberText.cpp
    src/state/Parameters.cpp
    src/state/PresetManager.cpp
    src/state/PresetSerializer.cpp
    src/state/SafeFile.cpp
    src/state/StateSerializer.cpp
    src/ui/Controls.cpp
    src/ui/ModUi.cpp
    src/ui/Theme.cpp
    src/ui/Views.cpp
    src/PluginProcessor.cpp
    src/PluginEditor.cpp)

# Factory プリセット (JSON) をバイナリに組み込む (SPEC §11.2: 読み取り専用の組込みリソース)
file(GLOB POLYBRISK_FACTORY_PRESETS CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/presets/factory/*.json")
juce_add_binary_data(PolyBriskPresets
    HEADER_NAME "PresetData.h"
    NAMESPACE PresetData
    SOURCES ${POLYBRISK_FACTORY_PRESETS})
set_target_properties(PolyBriskPresets PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(POLYBRISK_JUCE_DEFINITIONS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=0)

# ---------------------------------------------------------------------------
# Plugin: AU / VST3 / Standalone
# ---------------------------------------------------------------------------
# 製品版の識別子は確定 (D-077)。配布後に変えると、利用者の DAW のプロジェクトからプラグインが見つからなくなる。
# メーカーコード Chbw は、CHEEBOW のほかのプラグインと共通。
# プラグインコードは「先頭だけ大文字」(GarageBand の要件。JUCE の CMake API のドキュメントを参照)。
if(POLYBRISK_DEV_IDENTITY)
    set(POLYBRISK_PRODUCT_NAME "POLYBRISK Dev")
    set(POLYBRISK_BUNDLE_ID "info.cheebow.polybrisk.dev")
    set(POLYBRISK_PLUGIN_CODE Pbrd)
else()
    set(POLYBRISK_PRODUCT_NAME "POLYBRISK")
    set(POLYBRISK_BUNDLE_ID "info.cheebow.polybrisk")
    set(POLYBRISK_PLUGIN_CODE Pbrk)
endif()

juce_add_plugin(PolyBrisk
    PRODUCT_NAME "${POLYBRISK_PRODUCT_NAME}"
    COMPANY_NAME "CHEEBOW"
    BUNDLE_ID "${POLYBRISK_BUNDLE_ID}"
    PLUGIN_MANUFACTURER_CODE Chbw
    PLUGIN_CODE ${POLYBRISK_PLUGIN_CODE}
    FORMATS AU VST3 Standalone
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES Instrument Synth
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    ICON_BIG "${CMAKE_SOURCE_DIR}/assets/branding/icon-1024.png"
    COPY_PLUGIN_AFTER_BUILD ${POLYBRISK_COPY_PLUGIN})
# What JUCE will do agrees with POLYBRISK_COPY_PLUGIN (also for each format target)
cheebow_product_verify_copy_targets(PolyBrisk COPY_VARIABLE POLYBRISK_COPY_PLUGIN)

# About の画面の版・ビルドの種別 (Release / Trial / Dev)・コミット (CheebowBuildInfo.h)。版は project(VERSION) から、種別は
# -DCHEEBOW_BUILD_KIND (空なら、配布用ビルドは Release、ほかは Dev。Release は配布用ビルドだけ)。エディターをコンパイルする
# ターゲットは、これをリンクする。
add_library(polybrisk_build_info INTERFACE)
cheebow_product_build_info(TARGET polybrisk_build_info DISTRIBUTION_VARIABLE POLYBRISK_DISTRIBUTION_BUILD)

target_sources(PolyBrisk PRIVATE ${POLYBRISK_SHARED_SOURCES})
target_include_directories(PolyBrisk PRIVATE src)
target_compile_definitions(PolyBrisk PUBLIC ${POLYBRISK_JUCE_DEFINITIONS}
    POLYBRISK_DEV_IDENTITY=$<BOOL:${POLYBRISK_DEV_IDENTITY}>)   # 開発用のビルドは、画面のロゴの横に DEV と出す
# Linked into the plug-in as static libraries: their symbols are not exported from it (the plug-in exports only the
# entry points of its formats), so that two plug-ins in one host cannot share, or clash over, a copy (review S-1).
cheebow_hide_symbols(polybrisk_dsp PolyBriskPresets)
target_link_libraries(PolyBrisk
    PRIVATE
        polybrisk_dsp
        PolyBriskPresets
        CheebowAudioKit::core       # SafeFile、FolderLock、jsonHasUnsafeNumber (注入口なし)
        CheebowAudioKit::juce_ui    # 共通 UI (D-087)
        polybrisk_build_info        # About の版とビルドの種別
        CheebowAudioKit::juce_parameters # 値でない文字列で今の値を動かさないパラメーター (D-089)
        CheebowAudioKit::juce_preset_rules # プリセットの版と、版で決める置き換え・改名・削除の規則 (D-090)
        CheebowAudioKit::juce_host # ホストへの通知の中継の骨組み (D-091)
        juce::juce_audio_utils
        juce::juce_cryptography     # プリセットの版 (SHA-256)。LEGACY-005
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Tests: JUCE UnitTest ランナー (CTest に登録)
# ---------------------------------------------------------------------------
if(POLYBRISK_BUILD_TESTS)
    enable_testing()
    # ファイルのテストが使う OS の操作 (ロック、権限、ハードリンク) は、OS ごとに 1 ファイル (tests/TestOs.h)
    if(WIN32)
        set(POLYBRISK_TEST_OS_SOURCE tests/TestOsWindows.cpp)
    else()
        set(POLYBRISK_TEST_OS_SOURCE tests/TestOsPosix.cpp)
    endif()
    juce_add_console_app(polybrisk_tests PRODUCT_NAME "polybrisk_tests")
    target_sources(polybrisk_tests PRIVATE
        ${POLYBRISK_SHARED_SOURCES}
        tests/TestMain.cpp
        tests/TestHelpers.cpp
        ${POLYBRISK_TEST_OS_SOURCE}
        tests/dsp/EngineTests.cpp
        tests/dsp/BlockInvarianceTests.cpp
        tests/dsp/SoundSwitchTests.cpp
        tests/dsp/EnvelopeTests.cpp
        tests/dsp/FilterTests.cpp
    tests/dsp/ModulationTests.cpp
    tests/dsp/ModMatrixTests.cpp
        tests/dsp/HalfbandTests.cpp
        tests/dsp/OscillatorTests.cpp
        tests/dsp/TransientTests.cpp
        tests/dsp/UnisonTests.cpp
        tests/fx/FxTests.cpp
        tests/midi/PerformanceTests.cpp
        tests/rhythm/ArpeggiatorTests.cpp
        tests/rhythm/RhythmClockTests.cpp
        tests/rhythm/TranceGateTests.cpp
        tests/midi/ProcessorMidiTests.cpp
        tests/midi/RealtimeTests.cpp
        tests/state/HostNotificationTests.cpp
        tests/state/KitFilesTests.cpp
        tests/state/MacroTests.cpp
        tests/state/ModRoutingTests.cpp
        tests/state/ModMatrixStateTests.cpp
        tests/state/NumberTextTests.cpp
        tests/state/PresetGuardTests.cpp
        tests/state/PeakHoldTests.cpp
        tests/state/PresetScenarioTests.cpp
        tests/state/PresetTests.cpp
        tests/state/PresetWindowsTests.cpp
        tests/state/SafeFileTests.cpp
        tests/state/StateSafetyTests.cpp
        tests/state/SoundGenerationTests.cpp
        tests/state/StateTests.cpp
        tests/state/ParameterRegistryTests.cpp
        tests/tools/RenderToolTests.cpp
        tests/ui/KeyboardFocusTests.cpp
        tests/ui/NumberInputTests.cpp
        tests/ui/UiKitTests.cpp
        tests/ui/ModUiTests.cpp)
    # テストのプログラムだけが、ファイルの書き込みの注入口を持つ (state/SafeFileFaults.h と、CHEEBOW_AUDIO_FILE_FAULTS=1 で
    # コンパイルした Kit の SafeFile)。プラグイン、polybrisk_render、polybrisk_qa には入らない (CTest polybrisk_no_file_faults)。
    # Kit のほかの部品 (jsonHasUnsafeNumber) は CheebowAudioKit::core から。SafeFile の定義は、ここでコンパイルしたものが使われる
    target_sources(polybrisk_tests PRIVATE ${CHEEBOW_CORE_SAFEFILE_SOURCES})
    target_include_directories(polybrisk_tests PRIVATE src tests "${cheebowaudiokit_SOURCE_DIR}/testing/core/include")
    target_compile_definitions(polybrisk_tests PRIVATE
        ${POLYBRISK_JUCE_DEFINITIONS}
        POLYBRISK_FILE_FAULTS=1
        CHEEBOW_AUDIO_FILE_FAULTS=1
        POLYBRISK_TEST_VERSION="${PROJECT_VERSION}"
        POLYBRISK_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_link_libraries(polybrisk_tests
        PRIVATE
            polybrisk_dsp
            PolyBriskPresets
            CheebowAudioKit::core
            CheebowAudioKit::juce_ui
            polybrisk_build_info
            CheebowAudioKit::juce_parameters
            CheebowAudioKit::juce_preset_rules
            CheebowAudioKit::juce_host
            juce::juce_audio_utils
            juce::juce_cryptography
            juce::juce_dsp
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
    if(MSVC)
        # Windows の実行ファイルのメインスレッドのスタックは、既定で 1 MB。テストの関数 (runTest) には、1 つのフレームがそれを
        # 超えるものがある (MSVC は、関数の中のすべてのブロックの変数を 1 つのフレームに取る)。macOS のメインスレッドと同じ 8 MB にする。
        # テストのプログラムだけ: プラグインと Standalone のスタックは変えない
        target_link_options(polybrisk_tests PRIVATE /STACK:8388608)
    endif()
    add_test(NAME polybrisk_tests COMMAND polybrisk_tests)

    # Factory プリセットを WAV に書き出す試聴ツール (音量の計測・UI のスクリーンショットも行う)。
    juce_add_console_app(polybrisk_render PRODUCT_NAME "polybrisk_render")
    target_sources(polybrisk_render PRIVATE
        ${POLYBRISK_SHARED_SOURCES}
        tests/TestHelpers.cpp
        tools/RenderPresets.cpp)
    target_include_directories(polybrisk_render PRIVATE src tests)
    target_compile_definitions(polybrisk_render PRIVATE ${POLYBRISK_JUCE_DEFINITIONS})
    target_link_libraries(polybrisk_render
        PRIVATE
            polybrisk_dsp
            PolyBriskPresets
            CheebowAudioKit::core
            CheebowAudioKit::juce_ui
            polybrisk_build_info
            CheebowAudioKit::juce_parameters
            CheebowAudioKit::juce_preset_rules
            CheebowAudioKit::juce_host
            juce::juce_audio_utils
            juce::juce_cryptography
            juce::juce_dsp
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    # 開発ツールの回帰テスト (LEGACY-012) は、ビルドした polybrisk_render を別プロセスとして実行する
    add_dependencies(polybrisk_tests polybrisk_render)
    target_compile_definitions(polybrisk_tests PRIVATE POLYBRISK_RENDER_TOOL="$<TARGET_FILE:polybrisk_render>")

    # 修正の前後を比べるための出力ツール (パラメーター定義・状態・レンダリングのハッシュ)。標準出力だけに書く。
    juce_add_console_app(polybrisk_qa PRODUCT_NAME "polybrisk_qa")
    target_sources(polybrisk_qa PRIVATE
        ${POLYBRISK_SHARED_SOURCES}
        tests/TestHelpers.cpp
        tools/QaDump.cpp)
    target_include_directories(polybrisk_qa PRIVATE src tests)
    target_compile_definitions(polybrisk_qa PRIVATE ${POLYBRISK_JUCE_DEFINITIONS})
    target_link_libraries(polybrisk_qa
        PRIVATE
            polybrisk_dsp
            PolyBriskPresets
            CheebowAudioKit::core
            CheebowAudioKit::juce_ui
            polybrisk_build_info
            CheebowAudioKit::juce_parameters
            CheebowAudioKit::juce_preset_rules
            CheebowAudioKit::juce_host
            juce::juce_audio_utils
            juce::juce_cryptography
            juce::juce_dsp
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    # Windows の追加自動検証 (M11.1-4c) のための、検証専用のプログラム: 全音色の音の測定、プロセスをまたぐ保存と読み込み、
    # 画面の自動操作の相手になるウィンドウ。保存先は必ず引数で受け取り、ユーザーの実際のフォルダーを使わない。
    # 製品のバイナリーには入らない (scripts/verify-win.ps1 が使う)。
    juce_add_console_app(polybrisk_verify PRODUCT_NAME "polybrisk_verify")
    target_sources(polybrisk_verify PRIVATE
        ${POLYBRISK_SHARED_SOURCES}
        tests/TestHelpers.cpp
        ${POLYBRISK_TEST_OS_SOURCE}
        tools/VerifyHost.cpp)
    target_include_directories(polybrisk_verify PRIVATE src tests)
    target_compile_definitions(polybrisk_verify PRIVATE ${POLYBRISK_JUCE_DEFINITIONS})
    target_link_libraries(polybrisk_verify
        PRIVATE
            polybrisk_dsp
            PolyBriskPresets
            CheebowAudioKit::core
            CheebowAudioKit::juce_ui
            polybrisk_build_info
            CheebowAudioKit::juce_parameters
            CheebowAudioKit::juce_preset_rules
            CheebowAudioKit::juce_host
            juce::juce_audio_utils
            juce::juce_cryptography
            juce::juce_dsp
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    # プラグインと開発ツールに、ファイルの書き込みの注入口がないこと (テストのプログラムが対照)。プラグインのターゲットも
    # ビルドしたフォルダーで実行する (scripts/test.sh はテストだけをビルドするので、これを除く)
    if(WIN32)
        # Windows: AU はない。シェルスクリプトの代わりに、同じ確認を CMake のスクリプトで行う (bash を前提にしない)
        add_test(NAME polybrisk_no_file_faults COMMAND "${CMAKE_COMMAND}"
            "-DFAULTY=$<TARGET_FILE:polybrisk_tests>"
            "-DBINARIES=$<TARGET_FILE:PolyBrisk_VST3>|$<TARGET_FILE:PolyBrisk_Standalone>|$<TARGET_FILE:polybrisk_render>|$<TARGET_FILE:polybrisk_qa>"
            -P "${CMAKE_SOURCE_DIR}/tests/no_file_faults.cmake")
    else()
        add_test(NAME polybrisk_no_file_faults COMMAND "${CMAKE_SOURCE_DIR}/tests/no_file_faults.sh"
            $<TARGET_FILE:polybrisk_tests> $<TARGET_FILE:PolyBrisk_VST3> $<TARGET_FILE:PolyBrisk_AU> $<TARGET_FILE:PolyBrisk_Standalone>
            $<TARGET_FILE:polybrisk_render> $<TARGET_FILE:polybrisk_qa>)
    endif()

    # DSP ベンチマーク (JUCE 非依存)。scripts/bench.sh から Release で実行する。
    add_executable(polybrisk_bench tests/bench/Benchmark.cpp)
    target_link_libraries(polybrisk_bench PRIVATE polybrisk_dsp)
endif()
