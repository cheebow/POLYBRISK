cmake_minimum_required(VERSION 3.22)

# 対象環境 (SPEC §1 / docs/DECISIONS.md D-077)。project() より前に設定する。
# 開発用のビルドは arm64 だけ (速い)。配布用は scripts/package.sh が arm64 + x86_64 の Universal でビルドする。
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version")
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Target architectures")

project(PolyBrisk VERSION 0.1.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(POLYBRISK_COPY_PLUGIN "Copy built AU/VST3 into ~/Library/Audio/Plug-Ins" ON)

# 開発用のビルドは、製品版とは別のプラグイン「POLYBRISK Dev」にする (D-078)。
# インストーラーで入れた製品版 (/Library) と、開発用のコピー (~/Library) が、同じ名前・同じ識別子で重複しないようにするため。
# 配布用 (scripts/package.sh) は OFF にして、製品の名前と識別子でビルドする。
option(POLYBRISK_DEV_IDENTITY "Build as the separate plugin 'POLYBRISK Dev' (own name and IDs) instead of the release identity" ON)
option(POLYBRISK_BUILD_TESTS "Build the unit test runner" ON)

# 自動コピーの設定は、厳密に ON か OFF でなければ構成を止める (LEGACY-014 / CLAUDE.md「ビルドと検証」)。
# シェルで複数の -D を 1 つの文字列にまとめて渡すと、"OFF -DFOO=..." のような値になる。CMake はそれを「有効」と解釈し、
# 意図せずプラグインを ~/Library/Audio/Plug-Ins へコピーする。
if(NOT "${POLYBRISK_COPY_PLUGIN}" MATCHES "^(ON|OFF)$")
    message(FATAL_ERROR "POLYBRISK_COPY_PLUGIN must be exactly ON or OFF, but is \"${POLYBRISK_COPY_PLUGIN}\". "
                        "Pass each -D option as a separate argument (see CLAUDE.md).")
endif()

# 複数の -D を 1 つの文字列にまとめて渡すと、先頭のオプションの値に、残り全部が入る
# (例: CMAKE_BUILD_TYPE が "Release -DPOLYBRISK_COPY_PLUGIN=OFF ...")。POLYBRISK_COPY_PLUGIN が先頭でなければ、
# 上の検査は通ってしまい、自動コピーは既定の ON のままになる。そこで、キャッシュの変数の値 (と、値の一部が紛れ込んだ名前) に
# 「空白 + -D名前=」の形があれば、構成を止める。-D と名前のあいだに空白を置く形 (-D 名前=値) も同じ。依存ライブラリの取得より前に調べる。
get_cmake_property(POLYBRISK_CACHE_VARIABLES CACHE_VARIABLES)
foreach(POLYBRISK_CACHE_VARIABLE IN LISTS POLYBRISK_CACHE_VARIABLES)
    if("${POLYBRISK_CACHE_VARIABLE} ${${POLYBRISK_CACHE_VARIABLE}}" MATCHES "[ \t]-D[ \t]*[A-Za-z_][A-Za-z0-9_]*(:[A-Za-z]+)?=")
        message(FATAL_ERROR "Several -D options were passed as one string: \"${POLYBRISK_CACHE_VARIABLE}\" is "
                            "\"${${POLYBRISK_CACHE_VARIABLE}}\". Pass each -D option as a separate argument (see CLAUDE.md). "
                            "Nothing was configured; delete this build folder before trying again.")
    endif()
endforeach()

# 製品版の名前と識別子のビルドは、自動コピーしない (インストーラーで入れた製品版と重複させない。D-078)。
if(POLYBRISK_COPY_PLUGIN AND NOT POLYBRISK_DEV_IDENTITY)
    message(FATAL_ERROR "POLYBRISK_COPY_PLUGIN=ON cannot be combined with POLYBRISK_DEV_IDENTITY=OFF: "
                        "the release identity is installed only by the installer.")
endif()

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
set(POLYBRISK_KIT_SDK_VERSION "0.12.0")
set(POLYBRISK_KIT_SDK_COMMIT "a079e6b310297a272a0cf00aefabd6bd023bca98")
set(POLYBRISK_KIT_SOURCE_COMMIT "91c50cf1108eb14ae0668a98922f4a748d27cab7")
# The public repository was renamed from CheebowAudioKit-SDK to CheebowAudioKit-Shared (2026-12-07); the old URL
# redirects, history, tags and commit SHAs are the same. The name inside SDK-MANIFEST.json ("CheebowAudioKit-SDK",
# checked below) identifies the manifest and was not renamed.
set(POLYBRISK_KIT_SDK_REPOSITORY "https://github.com/cheebow/CheebowAudioKit-Shared.git" CACHE STRING
    "Git URL of the CheebowAudioKit SDK (the pinned commit decides the content)")
option(POLYBRISK_DISTRIBUTION_BUILD "Distribution build (scripts/package.sh): release identity, no auto-copy, the pinned SDK only" OFF)

set(_polybrisk_kit_override "")
if(DEFINED FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT AND NOT "${FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT}" STREQUAL "")
    set(_polybrisk_kit_override "${FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT}")
endif()
if(POLYBRISK_DISTRIBUTION_BUILD)
    if(POLYBRISK_DEV_IDENTITY)
        message(FATAL_ERROR "POLYBRISK_DISTRIBUTION_BUILD=ON needs POLYBRISK_DEV_IDENTITY=OFF (the release identity)")
    endif()
    if(NOT POLYBRISK_COPY_PLUGIN STREQUAL "OFF")
        message(FATAL_ERROR "POLYBRISK_DISTRIBUTION_BUILD=ON needs POLYBRISK_COPY_PLUGIN=OFF")
    endif()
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
# JUCE 9 (コミットハッシュで固定。docs/DECISIONS.md D-001)
# ---------------------------------------------------------------------------
# include(FetchContent) より前に設定する (Debug / Release のビルドディレクトリで共有)
set(FETCHCONTENT_BASE_DIR "${CMAKE_SOURCE_DIR}/external/_deps" CACHE PATH "")
include(FetchContent)
set(POLYBRISK_JUCE_TAG "9.0.6")
set(POLYBRISK_JUCE_COMMIT "654bdbc7a9db0dae90849b44abe91f339e9f0768")
FetchContent_Declare(JUCE
    URL "https://github.com/juce-framework/JUCE/archive/${POLYBRISK_JUCE_COMMIT}.tar.gz"
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(JUCE)

# ---------------------------------------------------------------------------
# CheebowAudioKit SDK の取得と検証 (固定と配布用ビルドの前提の検査は、JUCE の取得より前。上)
# ---------------------------------------------------------------------------
set(CHEEBOW_KIT_WITH_JUCE ON CACHE BOOL "POLYBRISK uses the Kit's Core and its common UI (built with POLYBRISK's JUCE)" FORCE)
FetchContent_Declare(CheebowAudioKit GIT_REPOSITORY "${POLYBRISK_KIT_SDK_REPOSITORY}" GIT_TAG "${POLYBRISK_KIT_SDK_COMMIT}" EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(CheebowAudioKit)
find_package(Git REQUIRED)

# <dir> は、SDK-MANIFEST.json が記述するとおりの、POLYBRISK_KIT_SOURCE_COMMIT から書き出した SDK か
function(polybrisk_check_sdk dir out_problem)
    set(_problem "")
    file(READ "${dir}/SDK-MANIFEST.json" _manifest)
    string(JSON _name GET "${_manifest}" name)
    string(JSON _version GET "${_manifest}" version)
    string(JSON _source GET "${_manifest}" source commit)
    if(NOT _name STREQUAL "CheebowAudioKit-SDK" OR NOT _version STREQUAL POLYBRISK_KIT_SDK_VERSION OR NOT _source STREQUAL POLYBRISK_KIT_SOURCE_COMMIT)
        set(_problem "it is ${_name} ${_version} from ${_source}, not CheebowAudioKit-SDK ${POLYBRISK_KIT_SDK_VERSION} from ${POLYBRISK_KIT_SOURCE_COMMIT}")
    endif()
    set(_listed "SDK-MANIFEST.json")
    string(JSON _count LENGTH "${_manifest}" files)
    math(EXPR _last "${_count} - 1")
    foreach(_i RANGE ${_last})
        string(JSON _path GET "${_manifest}" files ${_i} path)
        string(JSON _sha GET "${_manifest}" files ${_i} sha256)
        list(APPEND _listed "${_path}")
        if(NOT EXISTS "${dir}/${_path}")
            string(APPEND _problem " ${_path} is missing;")
        else()
            file(SHA256 "${dir}/${_path}" _actual)
            if(NOT _actual STREQUAL _sha)
                string(APPEND _problem " ${_path} differs from SDK-MANIFEST.json;")
            endif()
        endif()
    endforeach()
    file(GLOB_RECURSE _present LIST_DIRECTORIES false RELATIVE "${dir}" "${dir}/*")
    list(FILTER _present EXCLUDE REGEX "^\\.git/")
    list(REMOVE_ITEM _present ".git")
    list(REMOVE_ITEM _present ${_listed})
    if(_present)
        string(APPEND _problem " files that are not part of the SDK: ${_present};")
    endif()
    set(${out_problem} "${_problem}" PARENT_SCOPE)
endfunction()

set(_polybrisk_kit_dir "${cheebowaudiokit_SOURCE_DIR}")
execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_polybrisk_kit_dir}" rev-parse HEAD
                OUTPUT_VARIABLE _polybrisk_kit_head OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_polybrisk_kit_dir}" status --porcelain --untracked-files=all
                OUTPUT_VARIABLE _polybrisk_kit_status OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(EXISTS "${_polybrisk_kit_dir}/SDK-MANIFEST.json")
    polybrisk_check_sdk("${_polybrisk_kit_dir}" _polybrisk_sdk_problem)
    if(NOT _polybrisk_kit_head STREQUAL POLYBRISK_KIT_SDK_COMMIT)
        string(APPEND _polybrisk_sdk_problem " the commit is ${_polybrisk_kit_head}, not the pinned ${POLYBRISK_KIT_SDK_COMMIT};")
    endif()
    if(NOT _polybrisk_kit_status STREQUAL "")
        string(APPEND _polybrisk_sdk_problem " it has uncommitted changes;")
    endif()
    if(_polybrisk_sdk_problem STREQUAL "")
        set(POLYBRISK_KIT_SOURCE_KIND "sdk")
        message(STATUS "CheebowAudioKit: the pinned SDK ${POLYBRISK_KIT_SDK_VERSION} (${POLYBRISK_KIT_SDK_COMMIT}, from CheebowAudioKit ${POLYBRISK_KIT_SOURCE_COMMIT}), verified")
    elseif(POLYBRISK_DISTRIBUTION_BUILD)
        message(FATAL_ERROR "The CheebowAudioKit SDK in ${_polybrisk_kit_dir} is not the pinned one:${_polybrisk_sdk_problem}")
    else()
        set(POLYBRISK_KIT_SOURCE_KIND "other-sdk")
        message(WARNING "CheebowAudioKit: ${_polybrisk_kit_dir} is not the pinned SDK:${_polybrisk_sdk_problem} (development only)")
    endif()
elseif(POLYBRISK_DISTRIBUTION_BUILD)
    message(FATAL_ERROR "A distribution build needs the CheebowAudioKit SDK, but ${_polybrisk_kit_dir} is not an SDK (no SDK-MANIFEST.json)")
else()
    # 開発用のリポジトリー (手元の override): 固定した SDK の元と同じソースか
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_polybrisk_kit_dir}" diff --quiet "${POLYBRISK_KIT_SOURCE_COMMIT}" --
                            core testing/core cmake CMakeLists.txt sdk/template sdk/sdk.json
                    RESULT_VARIABLE _polybrisk_kit_differs ERROR_QUIET)
    if(_polybrisk_kit_differs EQUAL 0)
        set(POLYBRISK_KIT_SOURCE_KIND "local-kit-matching")
        message(STATUS "CheebowAudioKit: local development checkout ${_polybrisk_kit_dir}; its core/, testing/core/, cmake/, sdk/template/, "
                       "sdk/sdk.json and CMakeLists.txt are those of ${POLYBRISK_KIT_SOURCE_COMMIT}, the source of the pinned SDK ${POLYBRISK_KIT_SDK_VERSION}")
    else()
        set(POLYBRISK_KIT_SOURCE_KIND "local-kit-different")
        message(WARNING "CheebowAudioKit: the local development checkout ${_polybrisk_kit_dir} differs from ${POLYBRISK_KIT_SOURCE_COMMIT}, the "
                        "source of the pinned SDK ${POLYBRISK_KIT_SDK_VERSION} (or does not have that commit). Fine while the Kit and POLYBRISK "
                        "are changed together; distribution builds use the pinned SDK only.")
    endif()
endif()
# このビルドフォルダーが使う CheebowAudioKit (人とスクリプトが読む。バイナリーには入らない)
file(WRITE "${CMAKE_BINARY_DIR}/polybrisk-kit-source.txt"
     "kind=${POLYBRISK_KIT_SOURCE_KIND}\npath=${_polybrisk_kit_dir}\nhead=${_polybrisk_kit_head}\n"
     "pinnedSdkVersion=${POLYBRISK_KIT_SDK_VERSION}\npinnedSdkCommit=${POLYBRISK_KIT_SDK_COMMIT}\nsourceCommit=${POLYBRISK_KIT_SOURCE_COMMIT}\n"
     "distribution=${POLYBRISK_DISTRIBUTION_BUILD}\n")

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
target_compile_options(polybrisk_dsp PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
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

target_sources(PolyBrisk PRIVATE ${POLYBRISK_SHARED_SOURCES})
target_include_directories(PolyBrisk PRIVATE src)
target_compile_definitions(PolyBrisk PUBLIC ${POLYBRISK_JUCE_DEFINITIONS}
    POLYBRISK_DEV_IDENTITY=$<BOOL:${POLYBRISK_DEV_IDENTITY}>)   # 開発用のビルドは、画面のロゴの横に DEV と出す
target_link_libraries(PolyBrisk
    PRIVATE
        polybrisk_dsp
        PolyBriskPresets
        CheebowAudioKit::core       # SafeFile、FolderLock、jsonHasUnsafeNumber (注入口なし)
        CheebowAudioKit::juce_ui    # 共通 UI (D-087)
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
    juce_add_console_app(polybrisk_tests PRODUCT_NAME "polybrisk_tests")
    target_sources(polybrisk_tests PRIVATE
        ${POLYBRISK_SHARED_SOURCES}
        tests/TestMain.cpp
        tests/TestHelpers.cpp
        tests/dsp/EngineTests.cpp
        tests/dsp/SoundSwitchTests.cpp
        tests/dsp/EnvelopeTests.cpp
        tests/dsp/FilterTests.cpp
    tests/dsp/ModulationTests.cpp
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
        tests/state/NumberTextTests.cpp
        tests/state/PresetGuardTests.cpp
        tests/state/PresetTests.cpp
        tests/state/SafeFileTests.cpp
        tests/state/StateSafetyTests.cpp
        tests/state/StateTests.cpp
        tests/state/ParameterRegistryTests.cpp
        tests/tools/RenderToolTests.cpp
        tests/ui/KeyboardFocusTests.cpp
        tests/ui/NumberInputTests.cpp
        tests/ui/UiKitTests.cpp)
    # テストのプログラムだけが、ファイルの書き込みの注入口を持つ (state/SafeFileFaults.h と、CHEEBOW_AUDIO_FILE_FAULTS=1 で
    # コンパイルした Kit の SafeFile)。プラグイン、polybrisk_render、polybrisk_qa には入らない (CTest polybrisk_no_file_faults)。
    # Kit のほかの部品 (jsonHasUnsafeNumber) は CheebowAudioKit::core から。SafeFile の定義は、ここでコンパイルしたものが使われる
    target_sources(polybrisk_tests PRIVATE ${CHEEBOW_CORE_SAFEFILE_SOURCES})
    target_include_directories(polybrisk_tests PRIVATE src tests "${cheebowaudiokit_SOURCE_DIR}/testing/core/include")
    target_compile_definitions(polybrisk_tests PRIVATE
        ${POLYBRISK_JUCE_DEFINITIONS}
        POLYBRISK_FILE_FAULTS=1
        CHEEBOW_AUDIO_FILE_FAULTS=1
        POLYBRISK_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_link_libraries(polybrisk_tests
        PRIVATE
            polybrisk_dsp
            PolyBriskPresets
            CheebowAudioKit::core
            CheebowAudioKit::juce_ui
            CheebowAudioKit::juce_parameters
            CheebowAudioKit::juce_preset_rules
            CheebowAudioKit::juce_host
            juce::juce_audio_utils
            juce::juce_cryptography
            juce::juce_dsp
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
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
    add_test(NAME polybrisk_no_file_faults COMMAND "${CMAKE_SOURCE_DIR}/tests/no_file_faults.sh"
        $<TARGET_FILE:polybrisk_tests> $<TARGET_FILE:PolyBrisk_VST3> $<TARGET_FILE:PolyBrisk_AU> $<TARGET_FILE:PolyBrisk_Standalone>
        $<TARGET_FILE:polybrisk_render> $<TARGET_FILE:polybrisk_qa>)

    # DSP ベンチマーク (JUCE 非依存)。scripts/bench.sh から Release で実行する。
    add_executable(polybrisk_bench tests/bench/Benchmark.cpp)
    target_link_libraries(polybrisk_bench PRIVATE polybrisk_dsp)
endif()
