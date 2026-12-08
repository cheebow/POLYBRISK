# POLYBRISK

SuperSAW / Synth Brass / Stab に特化した macOS 用ポリフォニック・シンセサイザー（AU / VST3 / Standalone）。

音色を選んで、4 つのノブで曲に合わせれば、すぐに使えます。128 のプリセットが入っています。

音を聞きたい方、画面を見たい方は [紹介ページ](https://cheebow.info/AudioPlugins/polybrisk/) をどうぞ。使い方は [ユーザーガイド](docs/USER_GUIDE.md)（[Web 版](https://cheebow.info/AudioPlugins/polybrisk/guide.html)）にあります。

## インストール

[最新のリリース](https://github.com/cheebow/POLYBRISK/releases/latest) からインストーラ（`.pkg`）をダウンロードして開き、画面の案内に沿って進めてください。VST3、Audio Unit、スタンドアロンアプリの中から、入れたいものを選べます。

最新版は **0.1.2**（2026-12-08。不具合を直し、ユーザープリセットの扱いを改善したメンテナンスアップデート。変更点は [リリースノート](https://github.com/cheebow/POLYBRISK/releases/tag/v0.1.2)）。0.1.0・0.1.1 の上からそのままインストールできます。ダウンロードしたファイルは、リリースページの SHA-256 と照らし合わせられます。

- macOS 12 以降
- Apple Silicon。Intel Mac でも動くように作っていますが、実機ではまだ試せていません。
- Apple の公証済みです

### アンインストール

次のものを削除します。自分で保存したプリセットと設定も消すなら、最後の 1 つも削除してください。

```text
/Library/Audio/Plug-Ins/VST3/POLYBRISK.vst3
/Library/Audio/Plug-Ins/Components/POLYBRISK.component
/Applications/POLYBRISK.app
~/Library/Application Support/POLYBRISK
```

## 開発者向け

ここから下は、ソースからビルドする人向けの説明です。

- 製品要件の正本: [`SPEC.md`](SPEC.md)（追加仕様: [`docs/ADDON_TRANCE_GATE_ARPEGGIATOR.md`](docs/ADDON_TRANCE_GATE_ARPEGGIATOR.md)）
- 開発ルール: [`CLAUDE.md`](CLAUDE.md)
- 設計: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) / パラメーター: [`docs/PARAMETER_IDS.md`](docs/PARAMETER_IDS.md) / 判断ログ: [`docs/DECISIONS.md`](docs/DECISIONS.md) / テスト: [`docs/TEST_PLAN.md`](docs/TEST_PLAN.md) / 配布の手順: [`docs/RELEASE_CHECKLIST.md`](docs/RELEASE_CHECKLIST.md)

**現在の状態: 0.1.2 を公開しました（2026-12-08）。** 0.1.2 は、自動検証（製品のテスト、PluginLab、pluginval、auval）と、Cubase（VST3）での発音・プリセットの切り替え・プロジェクトの保存と復元で確かめました。0.1.0 では、Cubase（VST3）で発音・プロジェクトの保存と復元・テンポ同期・オートメーション・書き出しを、Logic Pro（Audio Unit）で読み込みと発音を確認しました。0.1.1 では、Cubase（VST3）で 0.1.0 のプロジェクトを開いて書き出せることを確かめ、Audio Unit は auval と pluginval で検証しました（Logic Pro では未確認）。Intel Mac の実機と、残りの DAW の確認項目（`docs/TEST_PLAN.md`）は未確認です。

## 必要な環境

| | 検証済み |
|---|---|
| macOS | 26.7.3（Apple Silicon）。ビルド対象は macOS 12.0 以降。開発用のビルドは arm64、配布用（`scripts/package.sh`）は Universal |
| Xcode | 27.2（Command Line Tools を含む） |
| CMake | 4.4.5（3.25 以上が必要。CheebowAudioKit-Shared の要件） |
| JUCE | 9.0.6。初回の CMake 構成時に `external/_deps/` へ自動取得（ネットワーク接続が必要） |
| CheebowAudioKit-Shared | [`cheebow/CheebowAudioKit-Shared`](https://github.com/cheebow/CheebowAudioKit-Shared)（CHEEBOW のプラグインシリーズの共有ライブラリー。ファイルの安全な保存と読み取り、フォルダーのロック、JSON の数値の検査、エディターの共通 UI など）。CMake の構成のときに、`CMakeLists.txt` で固定したコミットを自動で取得し、中身を確かめます（ネットワーク接続が必要） |

## ソースからビルドする

公開されているリポジトリーだけでビルドできます。作者の非公開のリポジトリーや、手元の環境は要りません。

**必要なもの**: macOS と Xcode（Command Line Tools を含む。できるプラグインは macOS 12 以降が対象です）、CMake 3.25 以降、Git、ネットワーク接続（最初の構成で依存を取得します）。確かめた環境は、macOS 26.7.3・Xcode 27.2・CMake 4.4.5（Apple Silicon）と、GitHub Actions の `macos-latest` です。

```sh
git clone https://github.com/cheebow/POLYBRISK.git
cd POLYBRISK
cmake -S . -B build/out -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release -DPOLYBRISK_COPY_PLUGIN=OFF
cmake --build build/out --parallel
ctest --test-dir build/out --output-on-failure
```

- `-DPOLYBRISK_COPY_PLUGIN=OFF` は、ビルドしたプラグインを `~/Library/Audio/Plug-Ins` へ自動でコピーしないための指定です（付けなくてもコピーしません。既定は OFF です。明示しておくと、前の構成が残ったビルドフォルダーでも OFF になります）。オプションは 1 つずつ別の引数で渡してください。
- できるもの（`build/out/PolyBrisk_artefacts/Release/` の下）: `VST3/POLYBRISK Dev.vst3`、`AU/POLYBRISK Dev.component`、`Standalone/POLYBRISK Dev.app`。DAW で使うときは、VST3 と AU を自分で `~/Library/Audio/Plug-Ins/VST3`・`~/Library/Audio/Plug-Ins/Components` へコピーします。
- 既定では、開発用の「POLYBRISK Dev」になります。製品版（インストーラーで入れるもの）とは名前も識別子も別で、DAW には別のプラグインとして並びます。

**依存**（構成のときに自動で取得します。このリポジトリーには入っていません）

| 依存 | 固定している版 | ライセンス |
|---|---|---|
| [JUCE](https://github.com/juce-framework/JUCE) | 9.0.6（コミット `654bdbc7a9db0dae90849b44abe91f339e9f0768`。`external/_deps/` へ取得） | AGPLv3（JUCE のデュアルライセンスのうち） |
| [CheebowAudioKit-Shared](https://github.com/cheebow/CheebowAudioKit-Shared) | `CMakeLists.txt` の `POLYBRISK_KIT_SDK_COMMIT` の完全なコミット SHA（版は `POLYBRISK_KIT_SDK_VERSION`）。取得した中身を、同梱の `SDK-MANIFEST.json` と照合します | AGPL-3.0-or-later |

CheebowAudioKit-Shared は、CHEEBOW のプラグインシリーズの共有ライブラリーです（旧名 CheebowAudioKit-SDK。前の URL は新しい URL へ転送されます）。ライセンスは [`LICENSE`](LICENSE)、使っているソフトウェアの表記は [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) にあります。

## 開発用のビルド（スクリプト）

`scripts/build.sh` は、既定ではビルドしたプラグインをどこへもコピーしません。`~/Library/Audio/Plug-Ins` へコピーするのは、下の `POLYBRISK_COPY_PLUGIN=ON` を付けたときだけです。

```bash
scripts/build.sh            # Debug と Release
scripts/build.sh Release    # 片方だけ
```

成果物は `build/<Config>/PolyBrisk_artefacts/<Config>/` 以下:

| 形式 | パス |
|---|---|
| VST3 | `VST3/POLYBRISK Dev.vst3` |
| AU | `AU/POLYBRISK Dev.component` |
| Standalone | `Standalone/POLYBRISK Dev.app` |

**開発用のビルドは「POLYBRISK Dev」という別のプラグインになります。** 名前も識別子も製品版（インストーラーで入れる「POLYBRISK」）と違うので、両方を入れても重複せず、DAW には別々のプラグインとして並びます。画面のロゴの横には `DEV` と出ます。ユーザープリセットと設定は、製品版と共通です（`~/Library/Application Support/POLYBRISK`）。開発用で保存した DAW のプロジェクトは、製品版では開けません。

DAW で試すときは、AU と VST3 を `~/Library/Audio/Plug-Ins/Components` と `~/Library/Audio/Plug-Ins/VST3` へコピーするビルドにします（最後にビルドした構成が残ります）:

```bash
POLYBRISK_COPY_PLUGIN=ON scripts/build.sh
```

## テスト

```bash
scripts/test.sh Debug       # JUCE UnitTest ランナーを CTest 経由で実行
scripts/validate.sh Release # auval（pluginval があれば VST3 / AU も検証）
scripts/bench.sh            # DSP の CPU 計測（Release）
scripts/render_presets.sh   # Factory 128 音色を build/renders/*.wav に書き出す（試聴用）
scripts/package.sh          # インストーラー（Universal の .pkg）を build/dist/package/ に作る。署名と公証は docs/RELEASE_CHECKLIST.md
```

## 動かしてみる

- **Standalone**: `open "build/Release/PolyBrisk_artefacts/Release/Standalone/POLYBRISK Dev.app"`
  ウインドウ左上の **Options → Audio/MIDI Settings…** で出力デバイスと MIDI 入力を選び、MIDI キーボードを弾きます。
  画面下の鍵盤をクリックして試奏できます。
- **Cubase**: VST3 を再スキャンし、Instrument Track に POLYBRISK Dev を挿入。
- **Logic Pro**: Audio Units の一覧（CHEEBOW > POLYBRISK Dev）から Software Instrument として挿入。

使い方は [`docs/USER_GUIDE.md`](docs/USER_GUIDE.md) を参照してください。上部のプリセット名をクリックするとブラウザーが開きます。

**SuperSAW を鳴らすには**: Advanced の OSC タブで Wave を SuperSAW にすると、ユニゾンが 1 本のときは自動で 7 本になります。ホストの汎用パラメーター表示から Wave だけを変えた場合は 1 本のままなので、`Unison Voices` も設定してください（`docs/DECISIONS.md` D-016）。

## アイコン・ロゴ・紹介ページ

- `assets/branding/` — `icon.svg`、`logo-mark.svg`、`logo-wordmark-dark.svg` / `-light.svg`（SVG が正本）。
  `scripts/make_icons.sh` で `icon-1024.png` と `POLYBRISK.icns` を再生成します。
- 製品紹介ページは <https://cheebow.info/AudioPlugins/polybrisk/> にあります（2026-12 に GitHub Pages から移しました）。`site/` には、旧 URL（<https://cheebow.github.io/POLYBRISK/>）からの転送のページと、画像の元（`site/assets/`）を置いています。

## ライセンス

POLYBRISK は [GNU Affero General Public License v3.0](LICENSE) で公開しています。使っているソフトウェアは [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) にまとめてあります。JUCE 本体はこのリポジトリに含めず、ビルド時に取得します。
