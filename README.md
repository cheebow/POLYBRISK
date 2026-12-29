# POLYBRISK

SuperSAW / Synth Brass / Stab に特化したポリフォニック・シンセサイザー（macOS: AU / VST3 / Standalone。Windows: VST3）。

音色を選んで、4 つのノブで曲に合わせれば、すぐに使えます。152 のプリセットが入っています。

0.2.0 で、自由に組めるモジュレーション（Mod Matrix。1 つの音色に 16 ルートまで）が加わりました。LFO 2 と Mod Envelope 1・2 を含む 14 種類のソースを、ノブへドラッグ & ドロップして割り当てられ、音だけでなくエフェクトとマクロも動かせます。上部のバーのロゴか製品名をクリックすると、About の画面が開きます。版、動作中の形式（VST3 / AU / Standalone）、ライセンスを確かめられ、**Check for Updates** で新しい版があるかを確かめられます。POLYBRISK がインターネットに接続するのは、このボタンを押したときだけです（自動でダウンロードやインストールはしません）。

音を聞きたい方、画面を見たい方は [紹介ページ](https://cheebow.info/AudioPlugins/polybrisk/) をどうぞ。使い方は [ユーザーガイド](docs/USER_GUIDE.md)（[Web 版](https://cheebow.info/AudioPlugins/polybrisk/guide.html)）にあります。

## インストール

[最新のリリース](https://github.com/cheebow/POLYBRISK/releases/latest) からインストーラ（`.pkg`）をダウンロードして開き、画面の案内に沿って進めてください。VST3、Audio Unit、スタンドアロンアプリの中から、入れたいものを選べます。

最新版は **0.2.1**（2026-12-29。不具合の修正のアップデート: アルペジエーターの Rate を変えたときの発音、バッファーサイズによって一部の音色の波形が変わる問題、インストーラーの安全。一部の音色は、DAW のバッファーサイズによって 0.2.0 と音が変わります。変更点は [リリースノート](https://github.com/cheebow/POLYBRISK/releases/tag/v0.2.1)）。前の版の上からそのままインストールできます。0.1.x で保存したプロジェクトとプリセットは、そのまま開けます。

- macOS 12 以降
- Apple Silicon と Intel の両方のコードを含みます（Universal）。Intel 向けのコードは Apple Silicon の Mac の Rosetta 2 でテストしましたが、Intel Mac の実機ではまだ試せていません。
- Apple の公証済みです

リリースページには、次のファイルがあります。

| ファイル | 内容 |
|---|---|
| `POLYBRISK-0.2.1-macOS.pkg` | インストーラー（Developer ID で署名し、Apple の公証を受けています） |
| `POLYBRISK-0.2.1-source-with-dependencies.tar.gz` | 依存するソフトウェアを含むソース一式 |
| `POLYBRISK-0.2.1-LICENSES.txt` | ライセンスと、第三者のソフトウェアの表記とライセンスの全文（インストーラーに表示されるものと同じ） |
| `POLYBRISK-0.2.1-SHA256SUMS.txt` | 上の 3 つのファイルの SHA-256 |

ダウンロードしたファイルが元のままであることは、`POLYBRISK-0.2.1-SHA256SUMS.txt` を同じフォルダーに置いて、ターミナルで確かめられます（ダウンロードしていないファイルは飛ばします）。

```sh
shasum -a 256 --ignore-missing -c POLYBRISK-0.2.1-SHA256SUMS.txt
```

### Windows（先行公開。VST3、x64。コード署名なし）

[POLYBRISK 0.2.1 for Windows のリリース](https://github.com/cheebow/POLYBRISK/releases/tag/v0.2.1-windows) から `POLYBRISK-0.2.1-Windows-x64-Setup.exe` をダウンロードして実行し、画面の案内に沿って進めてください。音とプリセットは macOS 版の 0.2.1 と同じです。

- Windows 11（64 ビット、x64）で確かめています。Windows 10（64 ビット）でも動くように作っていますが、実機ではまだ試せていません。入るのは VST3 プラグインだけです（スタンドアロンアプリはありません）
- **インストーラーとプラグインには、コード署名がありません。** Windows が警告（「Windows によって PC が保護されました」、「不明な発行元」など）を表示することがあります。スマート アプリ コントロールがオンの PC や、組織が管理している PC では、実行できない場合があります。**ウイルス対策ソフトや SmartScreen などの保護を、無効にしないでください。**
- 必ずリリースのページからダウンロードして、ページにある SHA-256 と同じであることを確かめてください。PowerShell で `Get-FileHash .\POLYBRISK-0.2.1-Windows-x64-Setup.exe -Algorithm SHA256` を実行すると、ファイルの値が表示されます。
- **「Windows によって PC が保護されました」と表示されたとき**: (1) 公式の配布ページからダウンロードしたファイルで、SHA-256 が一致することを確かめる。(2) 警告の画面の「詳細情報」をクリックする。(3) 「実行」ボタンが表示されるので、配布元とファイルを信頼できる場合は「実行」をクリックする。「実行」ボタンが表示されない場合や、スマート アプリ コントロールなどによって実行が禁止されている場合は、インストールを中止してください。
  - English: if "Windows protected your PC" appears, (1) make sure the file comes from the official release page and its SHA-256 matches, (2) click "More info", (3) click "Run anyway" if you trust the source and the file. If there is no "Run anyway" button, or the file is not allowed to run (Smart App Control and the like), stop the installation. Do not turn off the security features of Windows or your antivirus software. Details: [installation guide](docs/WINDOWS_INSTALL.md#english).
- Microsoft Visual C++ 再頒布可能パッケージ（X64）が要ります。入っていないときは、インストーラーが知らせます（インストーラーには入っていません）。
- 更新、アンインストール、インストーラーが止まったときの対処は [Windows のインストールの案内](docs/WINDOWS_INSTALL.md) にあります。

### アンインストール

Windows では、「設定」>「アプリ」>「インストールされているアプリ」から POLYBRISK をアンインストールします（自分で保存したプリセットと設定は `%APPDATA%\CHEEBOW\POLYBRISK` に残ります）。macOS では、次のものを削除します。自分で保存したプリセットと設定も消すなら、最後の 2 つも削除してください（`POLYBRISK.settings` は、スタンドアロンアプリを使ったときだけあります）。

```text
/Library/Audio/Plug-Ins/VST3/POLYBRISK.vst3
/Library/Audio/Plug-Ins/Components/POLYBRISK.component
/Applications/POLYBRISK.app
~/Library/Application Support/POLYBRISK
~/Library/Application Support/POLYBRISK.settings
```

## 開発者向け

ここから下は、ソースからビルドする人向けの説明です。

- 製品要件の正本: [`SPEC.md`](SPEC.md)（追加仕様: [`docs/ADDON_TRANCE_GATE_ARPEGGIATOR.md`](docs/ADDON_TRANCE_GATE_ARPEGGIATOR.md)）
- 開発ルール: [`AGENTS.md`](AGENTS.md)（[`CLAUDE.md`](CLAUDE.md) はこれを読み込みます）
- 設計: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) / パラメーター: [`docs/PARAMETER_IDS.md`](docs/PARAMETER_IDS.md) / 判断ログ: [`docs/DECISIONS.md`](docs/DECISIONS.md) / テスト: [`docs/TEST_PLAN.md`](docs/TEST_PLAN.md) / 配布の手順: [`docs/RELEASE_CHECKLIST.md`](docs/RELEASE_CHECKLIST.md)

**現在の状態: 0.2.1 を公開しました（2026-12-29）。** 0.2.1 は、自動検証（製品のテスト、pluginval の strictness 10、PluginLab、auval。製品のテストと pluginval は、Apple Silicon と、Rosetta 2 で動かした Intel 向けのコードの両方）と、署名・公証したインストーラーをインストールした後の確認（インストールされたファイルの照合、Audio Unit の auval と pluginval の strictness 10）で確かめました。DAW では、Cubase で、画面の操作と表示で確かめました（前の版のころのプロジェクトが開けること、再生中にアルペジエーターの Rate を変えても出力が続くこと。音は耳では確かめていません）。Logic Pro と Intel Mac の実機では、まだ試せていません。

これまでの版では、次のことを確かめています。0.1.2 は、自動検証（製品のテスト、PluginLab、pluginval、auval）と、Cubase（VST3）での発音・プリセットの切り替え・プロジェクトの保存と復元で確かめました。0.1.0 では、Cubase（VST3）で発音・プロジェクトの保存と復元・テンポ同期・オートメーション・書き出しを、Logic Pro（Audio Unit）で読み込みと発音を確認しました。0.1.1 では、Cubase（VST3）で 0.1.0 のプロジェクトを開いて書き出せることを確かめ、Audio Unit は auval と pluginval で検証しました（Logic Pro では未確認）。Intel Mac の実機と、残りの DAW の確認項目（`docs/TEST_PLAN.md`）は未確認です。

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
scripts/render_presets.sh   # Factory の全音色（152）を build/renders/*.wav に書き出す（試聴用）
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

## Windows でのビルド（開発者向け。試験段階）

Windows 版（VST3）のインストールは、上の「インストール」と [`docs/WINDOWS_INSTALL.md`](docs/WINDOWS_INSTALL.md) を見てください。ここは、ソースから Windows（x64）でビルドして試す開発者のための手順です。確かめた環境は、Windows 11、Visual Studio Build Tools 2022（MSVC）、CMake 4.4、Ninja、PowerShell 7、Git for Windows です。判断と確かめたことは [`docs/DECISIONS.md`](docs/DECISIONS.md) の D-102〜D-108 と D-113 にあります。

```
pwsh -NoProfile -File scripts\build-win.ps1
pwsh -NoProfile -File scripts\build-win.ps1 -Tests -Target polybrisk_tests,PolyBrisk_Standalone,PolyBrisk_VST3
pwsh -NoProfile -File scripts\verify-win.ps1 -Level Quick
```

- `build-win.ps1` は、何も付けなければ開発用の「POLYBRISK Dev」をビルドします（`build\w`）。ビルドしたものを、どこへもコピーしません。DAW で試すときは、`POLYBRISK Dev.vst3` を自分で `C:\Program Files\Common Files\VST3` へコピーします。
- `verify-win.ps1` は、オーディオ装置・DAW・利用者のデータを使わない自動検証です（`-Level Quick`・`Standard`・`Deep`。Standard と Deep は pluginval を使います）。インストール済みの VST3 は対象にしません。
- 新しい作業ツリーで行ってください（改行コードの扱いは D-107）。

**配布用のビルドとインストーラー（手元の試作。署名なし）**

```
pwsh -NoProfile -File scripts\build-win.ps1 -Distribution -BuildKind Trial -Target PolyBrisk_VST3
pwsh -NoProfile -File scripts\verify-win.ps1 -OnlyPluginval -Level Deep -BuildDir build\wd -Vst3Path build\wd\PolyBrisk_artefacts\Release\VST3\POLYBRISK.vst3
pwsh -NoProfile -File scripts\package-win.ps1 -Vst3Path build\wd\PolyBrisk_artefacts\Release\VST3\POLYBRISK.vst3 -Commit <ビルドしたコミット> -OutDir <リポジトリーの外の、新しいフォルダー> -PluginvalSummary <verify-win.ps1 が書いた summary.json>
pwsh -NoProfile -File scripts\test-win-installer.ps1
```

- `-Distribution` は、製品版の名前と識別子（「POLYBRISK」）でビルドします。変更も未追跡のファイルもない、1 つのコミットそのものの作業ツリーが要ります。`-BuildKind` は必ず指定します（手元で使うものは `Trial`、公開するものだけが `Release`）。構成は Release だけです。VST3 ができると、ビルドフォルダーにビルドの記録（`polybrisk-distribution-build.json`）を書きます。
- 開発用と配布用で、ビルドフォルダーを分けてください（既定は `build\w` と `build\wd`）。違う用途で構成したフォルダーを指定すると、スクリプトは何も変えずに止まります。
- `package-win.ps1` は、ビルド済みの VST3 を、ビルドし直さずに Inno Setup 6（`ISCC.exe`）でインストーラーにします。バンドルは、ビルドフォルダーの中のものをそのまま指定します。ビルドの記録と照らして、配布用の Release ビルドであること、`-Commit` のコミットからのものであること、ファイルが記録と同じであることを確かめ、確かめられなければ止まります。スクリプトと違う作業ツリーでビルドしたときは、`build-win.ps1` にも `package-win.ps1` にも `-Source <その作業ツリー>` を付けます。出力先は、新しい（または空の）フォルダーにします。インストーラーの実行、インストール、署名はしません。できるファイルの名前には `TEST` と `UNSIGNED` が入ります。**試作なので、配布しないでください。**
- インストーラーは、まとめて消す処理も、名前を指して消す処理も持ちません（更新はファイルごとの置き換え、アンインストールは入れたファイルだけ）。インストール先は決まっていて、変えられません。プラグインを DAW が使っているあいだは、何も変えずに止まり、DAW を閉じることはしません。この決まりは `scripts\win-installer\check-installer-safety.ps1` が、インストーラーを作る前に確かめます。
- `test-win-installer.ps1` は、その検査、インストーラーの確認、ビルドとパッケージのスクリプトの取り違えの防止を、何もインストールせず、何もビルドせずに確かめます（一時フォルダーの中だけ。管理者の権限は要りません。インストーラーの確認のテストには Inno Setup 6 が要ります。なければ `-OnlyStatic`）。
- `package-win.ps1` は、pluginval の合格の記録（`verify-win.ps1` が書く `summary.json`。強さ 10 以上、エディターのテストあり）を必ず求めます。記録の SHA-256 が、包むバイナリーのものと同じでなければ止まります。pluginval を通していないバイナリー、通した後でビルドし直したバイナリーは、インストーラーにできません。
- インストーラーは、変更の前に次も確かめ、当てはまれば何も変えずに止まって案内を出します（D-113）: このインストーラーが入れたものではない `POLYBRISK.vst3` がすでにある（置き換えも削除もしない）、より新しいバージョンが入っている（古いバージョンで上書きしない）、Microsoft Visual C++ のランタイムがない・古い。
- できた VST3 は Microsoft Visual C++ のランタイム（x64）を使います。ランタイムはインストーラーに入れません。インストーラーは有無を確かめるだけで、ない PC では Microsoft の入手先を案内します（ダウンロードも実行もしません）。必要な版は、`package-win.ps1` がバイナリーから読んでインストーラーに渡します。
- `package-win.ps1 -Public` は、公開するときの名前（`POLYBRISK-<バージョン>-Windows-x64-Setup.exe`）と表示でインストーラーを作ります（種別 `Release` のビルドだけ）。付けなければ、今までどおり `TEST`・`UNSIGNED` の付いた手元の試作です。どちらも署名はなく、このスクリプトは何も公開しません。

## アイコン・ロゴ・紹介ページ

- `assets/branding/` — `icon.svg`、`logo-mark.svg`、`logo-wordmark-dark.svg` / `-light.svg`（SVG が正本）。
  `scripts/make_icons.sh` で `icon-1024.png` と `POLYBRISK.icns` を再生成します。
- 製品紹介ページは <https://cheebow.info/AudioPlugins/polybrisk/> にあります（2026-12 に GitHub Pages から移しました）。`site/` には、旧 URL（<https://cheebow.github.io/POLYBRISK/>）からの転送のページと、画像の元（`site/assets/`）を置いています。

## ライセンス

POLYBRISK は [GNU Affero General Public License v3.0](LICENSE) で公開しています。使っているソフトウェアは [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) にまとめてあります。JUCE 本体はこのリポジトリに含めず、ビルド時に取得します。

0.2.1 のインストーラーに対応するソースコードは、macOS 版はこのリポジトリーのタグ `v0.2.1` のコミット、Windows 版（先行公開）はタグ `v0.2.1-windows` のコミットです（Windows 版のタグは、`v0.2.1` に Windows 用のインストーラーと、Windows での About の表示の対応を加えたもの。音源のコードは同じです）。それぞれのリリースのページに、そのコミットのソース一式とライセンスのファイルを置いています。0.2.1 のリリースのページには、依存するソフトウェアを含むソース一式（`POLYBRISK-0.2.1-source-with-dependencies.tar.gz`）と、ライセンスと第三者のソフトウェアの表記・ライセンスの全文（`POLYBRISK-0.2.1-LICENSES.txt`。インストーラーに表示されるものと同じ）も置いています。JUCE に含まれる第三者のソフトウェアの一覧は [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)、そのライセンスの全文は [`licenses/ADDITIONAL_THIRD_PARTY_NOTICES.txt`](licenses/ADDITIONAL_THIRD_PARTY_NOTICES.txt) にあります。
