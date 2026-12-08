# POLYBRISK: 開発の指示（AI のセッション向け。Claude Code は `CLAUDE.md` からこのファイルを読む）

POLYBRISK: SuperSAW / Synth Brass / Stab に特化した macOS のシンセ（AU / VST3 / スタンドアロン）。このリポジトリーは公開されている。

## 最初に読むもの

`SPEC.md`（製品要件の正本）と追加仕様 `docs/ADDON_TRANCE_GATE_ARPEGGIATOR.md`、`docs/PARAMETER_IDS.md`、`docs/DECISIONS.md`。作業の前に `git status` と対象のコミットを確かめ、利用者の未コミットの変更を上書きしない。

## 製品と共通基盤の役割

- **この製品のもの**: 音源エンジンと DSP、Trance Gate・アルペジオ、パラメーターの表（`docs/PARAMETER_IDS.md`）、プリセットの形式・ブラウザーの振る舞いと Factory 音色、画面のレイアウトと見た目。製品固有の見た目・操作性・音は、共通化のために変えない。
- **共通基盤（CheebowAudioKit-Shared）のもの**: ファイルの安全な保存とロック、JSON の数値の検査、シリーズ共通の UI 部品（テーマ、ノブ・スライダー・選択・トグル、ヘッダー、メニューとダイアログ、フォーカスの見張り）、ビルドの検査（`cmake/CheebowProductBuild.cmake`）など。`CMakeLists.txt` で公開した Shared の完全なコミットを固定して取得する。**Shared の側を直接直さない**（Shared は、保守者の開発リポジトリー CheebowAudioKit から生成される）。共通の部品を製品の中で作り直さない。
- 共通の部品の不具合・不足に当たったら、製品の中で回避の実装を作らず、何が足りないかを記録して利用者に伝える。共通基盤の変更は、利用者の承認を得て、開発リポジトリーの側で行う。その後、その製品だけが新しい Shared の版を固定する（全製品を一斉に更新しない）。

## 日常の開発

1. 枝を作る（`main` へ直接コミットしない）。小さな単位で、テスト → 実装 → ビルド → 回帰テスト。
2. ビルドとテストは README の手順。下の「この製品の決まり」のビルドと検証の安全を必ず守る（自動コピー `OFF`、`CMakeCache.txt` の確認、検証は空の `HOME`・`CFFIXED_USER_HOME`・`TMPDIR`）。
3. 変更に合った深さで検証する（下）。
   ビルドのフォルダー（`build*/`）は、消しても何も失わない一時領域にする。残す配布物・検証の証跡を置かない（保守者は CheebowAudioKit の `artifacts/`・`evidence/` に置く）。安全に再利用できるビルドは再利用し、作業の終わりに不要なものを消す。
4. コミット、push、CI。合格したら `main` へ統合し、統合した枝を消す（どれも利用者の指示・承認の範囲で）。
5. **製品だけの変更では、ほかの製品のビルドや検証、Shared の更新をしない。**
6. 判断と互換性への影響は `docs/DECISIONS.md` に、今の状態は `docs/IMPLEMENTATION_STATUS.md`（あれば）に書く。失敗と未実施を隠さない。実行していない検証を確認済みと書かない。

## 検証の深さ（変更に応じて選ぶ）

| 深さ | いつ | すること |
|---|---|---|
| Quick | 通常の変更 | 差分と影響範囲の確認、arm64 のビルド、変更箇所に関係するテスト、CI |
| Standard | DSP、ホストのパラメーター、状態の復元、ファイル管理、RT 処理に触れた | 影響に応じて必要なものだけ: 全テスト、x86_64（Rosetta 2）、pluginval、PluginLab の音声・状態・パラメーターの比較、サニタイザー。選んだ理由と省いた理由を報告に書く |
| Deep | 正式リリースの前 | 全テスト、両アーキテクチャー、pluginval 強さ 10、配布用ビルドの検証、PluginLab、auval |

- 先送りしない: データの消失、互換性（パラメーターの ID・順序・範囲・既定値・versionHint、プリセットと DAW の状態の保存形式）、RT 安全性は、その変更の工程で確かめる。
- 既存のプリセット・DAW のプロジェクトとの互換性を保つ。前の版で保存したものが同じ音・同じパラメーターで開けることを、自動検証（製品のテスト、PluginLab の公開版との比較）で確かめる。公開版から採った比較の基準（fixture・baseline）を書き換えない。
- 同じコミット・同じバイナリーの合格済みの検証を繰り返さない。DSP に影響しない変更では、全音色の比較を省く。
- 利用者に頼む手動確認は、実際の DAW でしか確かめられず、リリースの判断に重要なもの（既存のプロジェクトを開く、実際の操作感）だけ。自動で確かめられることを頼まない。利用者が持っていない DAW・機材での確認を求めない。

## 保守者の道具（`scripts/kit.sh`）

保守者の環境では、検証・PluginLab・リリースの道具（開発リポジトリー CheebowAudioKit にある。Private）を、このフォルダーから `scripts/kit.sh` で使う。Kit の場所は `CHEEBOW_KIT_DIR`、なければこのリポジトリーの隣の `../CheebowAudioKit`。詳しい手順は `scripts/kit.sh doc` が示す文書。

| コマンド | すること |
|---|---|
| `scripts/kit.sh where` | Kit と製品のコミット、版、固定した Shared |
| `scripts/kit.sh check quick` / `standard --items …` / `deep` | この製品だけのビルドとテスト（`--dry-run` で内容だけ。`--kit local` で手元の Kit の変更を試す） |
| `scripts/kit.sh release plan` / `notes` / `build` / `verify …` / `pluginlab` / `record …` / `status` | リリース候補の作成と検証（記録は Kit の側。このリポジトリーには書かない） |
| `scripts/kit.sh release package` / `dist-check` / `install-check` / `publish` | 署名・公証・配布物の検証・公開（下の承認が要る） |

Kit がない環境（一般の開発者）では、README の手順でビルドとテストを行う。製品のビルドとテストに Kit を必要とする変更をしない。

## 利用者の承認が要る操作

- commit・push・`main` への統合・枝の削除（利用者の指示の範囲を超えて行わない）。force push はしない。
- 署名、公証、インストール、リリースのタグ、GitHub Release、製品ページ・総合サイトの更新。リリースの道具の `--approve-sign`、`--approve-notarize`、`--approve-publish` は、利用者がその操作を明示して承認した後でだけ付ける（動作の確認のために付けない）。インストールは利用者が行う。
- Shared の新しい版の固定、共通基盤の変更、依存（JUCE など）の版の変更。
- 既存のタグ・Release・公開した pkg を消したり上書きしたりしない。

## リリースの流れ（保守者の環境）

1. 版を上げる（`CMakeLists.txt`）。README と `README.md` と `site/`（GitHub Pages。`main` の最上位を公開） の版の表記は、公開の後に直す。
2. 枝 → CI → `main` へ統合。
3. `scripts/kit.sh check deep`、`release build`、`release verify --items static,pluginval,tests,gui --attach-series <Deep の記録>`、`release pluginlab` の手順 → `release record pluginlab …`。ここまでが署名前のリリース候補。
4. リリースノート（利用者に見える変更。内部の整理は書かない。日本語と英語）。
5. 承認の後: `release package`（署名・公証）→ `release dist-check` → 利用者がインストール → `release install-check` → 必要最小限の DAW の確認 → `release publish` → 公開の後の作業。

## 公開リポジトリーへの注意

- 開発者の手元の絶対パス、開発リポジトリーの内部の文書の中身、署名・公証の情報（ID・プロファイル名）、個人の情報を、コード・文書・コミットのメッセージ・CI に書かない。
- 一般の開発者がこのリポジトリーをビルドするのに、Private のリポジトリーを必要としない状態を保つ。

## この製品の決まり（ビルドと検証の安全を含む）

### 最重要ルール
1. **最初に `SPEC.md` 全体を読む。** `SPEC.md` を製品要件の正本とする。追加仕様 `docs/ADDON_TRANCE_GATE_ARPEGGIATOR.md`（Trance Gate / Arpeggiator）も読み、衝突する箇所は追加仕様を優先する。
2. 変更ごとに **ビルド可能な状態、テスト、動作手順** を必ず残す。
3. オーディオコールバックでメモリ確保、ロック待機、ファイルI/O、JSONパースをしない。
4. DSPとUI/プリセット管理の依存関係を分離する。
5. StableなParameter IDを一か所で管理し、ホストオートメーションと状態復元を壊さない。
6. 仕様に曖昧さがある場合、SPECの`[暫定]`を初期値として使い、`docs/DECISIONS.md`に採用した判断を記録する。
7. 128プリセット（当初の目標は256。D-060で変更）を単純な数値差分やダミーデータで水増ししない。
8. 失敗したコマンド・未テスト項目は隠さず報告する。

### ビルドと検証: インストール済みプラグインを変えない（最重要）

`POLYBRISK_COPY_PLUGIN` の既定値は `OFF` です（2026-12-07、Kit 段階 6H の H-7。それまでは `ON`）。コピーするのは、`POLYBRISK_DEV_IDENTITY=ON` と `-DPOLYBRISK_COPY_PLUGIN=ON` を明示した開発用ビルドだけです。配布用ビルド、CI（環境変数 `CI`）、`-DCHEEBOW_FORBID_PLUGIN_COPY=ON` を付けた検証用ビルドでは、`ON` は構成が止まります。**既定値を変えても、前に構成したビルドフォルダーのキャッシュに残った `ON` は `ON` のままです**（下の 3 の確認は、今までどおり毎回行う）。`ON` のままビルドすると、ビルドの最後に `~/Library/Audio/Plug-Ins` へ AU と VST3 がコピーされ、そこにある「POLYBRISK Dev」が置き換わります。FXtend では 2026-12-01 に、引数の渡し方の誤りでこの種の事故が起きました（`../FXtend/docs/MAINTENANCE_COMPLETION_REPORT.md` §8）。

検証用のビルドでは、必ず次の順に行います。

1. **CMake の引数は、配列または個別の引数として渡す。** 複数の `-D…` を 1 つの文字列の変数にまとめない。zsh は引用符のない変数を分割しないので、全体が 1 つ目のオプションの値になり、`OFF` のつもりが「有効」と解釈される。

   ```sh
   args=(-G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release -DPOLYBRISK_COPY_PLUGIN=OFF -DJUCE_COPY_PLUGIN_AFTER_BUILD=OFF)
   cmake -S . -B "$build" "${args[@]}"
   ```

   検証用のビルドのジェネレーターは **Unix Makefiles** にします（下の手順 3 の検索が、この形式の生成物を前提にしているため）。

   `CMakeLists.txt` は、次の 3 つで構成を止めます（どれも、依存ライブラリの取得より前）。ただし、これは最後の歯止めです。手順 2〜3 の確認は、必ず行います。

   - `POLYBRISK_COPY_PLUGIN` が厳密に `ON` か `OFF` でない（`OFF -DFOO=…` のような値を「有効」として通さない）。
   - どれかの変数の値に、ほかの `-D名前=…` が紛れ込んでいる（1 つの文字列にまとめた引数。`POLYBRISK_COPY_PLUGIN` が先頭でなくても止まる。`-D 名前=…` のように、`-D` のあとに空白がある形も止まる。例: `CMAKE_BUILD_TYPE` が `Release -DPOLYBRISK_COPY_PLUGIN=OFF`）。止まったあとのビルドフォルダーは、消してから構成し直す。
   - 製品版の識別子（`POLYBRISK_DEV_IDENTITY=OFF`）と自動コピー `ON` の組み合わせ。

   この検査は `scripts/test_cmake_guards.sh` で確かめられます（構成だけを行い、ビルドはしない）。 検査の本体は、シリーズ共通の CheebowAudioKit-Shared の `cmake/CheebowProductBuild.cmake` と、その検査のテスト `cmake/cheebow_product_guards.sh` です（Kit 段階 6H の H-7）。検証用のビルドには `-DCHEEBOW_FORBID_PLUGIN_COPY=ON` も付けます（コピーの指定がキャッシュに残っていれば、構成が止まる）。検証のコマンドは `HOME`・`CFFIXED_USER_HOME`・`TMPDIR` を空のフォルダーにして実行します（`HOME` だけでは、JUCE は本来のホームを使う）。

2. **ビルドの前に `CMakeCache.txt` を確かめる。** 次の行が、厳密にこのとおりであること。

   ```
   POLYBRISK_COPY_PLUGIN:BOOL=OFF
   ```

   **決め手は、この `POLYBRISK_COPY_PLUGIN` の行です。** コピーの手順を生成するかどうかは、この値だけで決まります（`juce_add_plugin` の `COPY_PLUGIN_AFTER_BUILD` に渡している）。`JUCE_COPY_PLUGIN_AFTER_BUILD:BOOL=OFF` の行は、コピーの手順が生成された構成でも `OFF` のままなので、安全の根拠にはなりません（`ON` になっていれば、意図しない指定があったということなので、やはり中止する）。

3. **厳密に `OFF` でなければ、ビルドを中止する。** 値のあとに余分な文字がある、行がない、`ON` である、のどれでも中止する。ジェネレーターが Unix Makefiles であることと、生成されたビルド設定にコピーの手順（`copyDir.cmake`、`Audio/Plug-Ins`）がないことも確かめる。

   ```sh
   grep -qx 'POLYBRISK_COPY_PLUGIN:BOOL=OFF' "$build/CMakeCache.txt" \
     && ! grep -qx 'JUCE_COPY_PLUGIN_AFTER_BUILD:BOOL=ON' "$build/CMakeCache.txt" \
     || { echo "auto-copy is not OFF: stop"; exit 1; }
   grep -qx 'CMAKE_GENERATOR:INTERNAL=Unix Makefiles' "$build/CMakeCache.txt" \
     || { echo "not a Unix Makefiles build folder (the search below would see nothing): stop"; exit 1; }
   ! grep -rl -e 'copyDir.cmake' -e 'Audio/Plug-Ins' "$build" --include='*.make' --include='Makefile' \
     || { echo "a plug-in copy step was generated: stop"; exit 1; }
   ```

   コピーの手順が生成された場合、Unix Makefiles では `CMakeFiles/PolyBrisk_AU.dir/build.make` と `CMakeFiles/PolyBrisk_VST3.dir/build.make` に現れます。Ninja や Xcode の生成物（`build.ninja`、`*.pbxproj`）は、この検索の対象外です。それらのジェネレーターを使う場合は、同じ 2 つの文字列を、その生成物の中で探してください。

4. **検証の前後で、インストール済みプラグインが変わっていないことを確かめる。** システム側とユーザー側の両方を見る。ファイルの一覧、更新時刻、ハッシュを前後で比べ、違えば作業を止めて報告する（独断で戻したり消したりしない）。

   - `/Library/Audio/Plug-Ins/VST3/POLYBRISK.vst3`、`/Library/Audio/Plug-Ins/Components/POLYBRISK.component`、`/Applications/POLYBRISK.app`（製品版。インストーラーが入れる場所）
   - `~/Library/Audio/Plug-Ins/VST3/POLYBRISK Dev.vst3`、`~/Library/Audio/Plug-Ins/Components/POLYBRISK Dev.component`（開発用。自動コピーの行き先）

5. **明示的な許可なしに、プラグインをインストールしない。** コピー、上書き、削除、インストーラーの実行のどれも、その都度の許可が要る。以前の許可は、次の作業には及ばない。製品版だけでなく、既存の「POLYBRISK Dev」にも触れない。ビルド成果物を、インストール済みプラグインの場所へコピーしない。

6. **`scripts/build.sh` は、既定では自動コピーを `OFF` にして `build/Debug`・`build/Release` を構成する（2026-12-07 から。`POLYBRISK_COPY_PLUGIN=ON scripts/build.sh` のときだけコピーする）**（移動の前の場所で構成した古い 2 つのフォルダーは、2026-12-07 に削除した。Kit 段階 6H-R）。検証には、別のビルドフォルダー（`build/qa…`。`build/` は Git 管理外）を、自動コピー `OFF` で新しく構成する。`scripts/build.sh` は検証には使わない（使う場合は、上の 2〜3 を行う）。

テストだけが必要な場合は、`--target polybrisk_tests` でテストだけをビルドする（プラグインのコピーは走らない）。

#### 検証で守ること

- JUCE は取得し直さない: `-DFETCHCONTENT_SOURCE_DIR_JUCE="$PWD/external/_deps/juce-src"` で、取得済みの JUCE を参照する。ビルドフォルダーごとに `-DFETCHCONTENT_BASE_DIR="$build/_deps"` を付けると、既存のビルドと中間生成物を共有しない。
- CheebowAudioKit SDK（`docs/DECISIONS.md` D-085）は、`CMakeLists.txt` で固定した完全なコミットを、構成のときに取得して中身を確かめる（`<ビルド>/polybrisk-kit-source.txt` の `kind=sdk`）。そのため `-DFETCHCONTENT_FULLY_DISCONNECTED=ON` は使わない（SDK を取得できない。配布用ビルドは拒否する）。公開前の SDK は `-DPOLYBRISK_KIT_SDK_REPOSITORY=file://<ローカルの SDK のリポジトリー>` で渡す。Kit と一緒に変えるときだけ `-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=<手元の CheebowAudioKit>`（構成が `local-kit-…` と表示する）。配布用ビルド（`-DPOLYBRISK_DISTRIBUTION_BUILD=ON`、`scripts/package.sh`）は、手元の Kit を拒否し、固定した SDK だけを使う。SDK の側を直接直さない（直すのは CheebowAudioKit の開発リポジトリー）。
- ファイルの書き込みのテストの注入口（`src/state/SafeFileFaults.h`）は、テストのプログラム（`polybrisk_tests`）だけに入る。プラグインと開発ツールに入っていないことは CTest `polybrisk_no_file_faults` が確かめる（プラグインのターゲットもビルドしたフォルダーで実行する）。
- ユーザーの実際のデータ（`~/Library/Application Support/POLYBRISK`）を使わない・変えない。テストは一時フォルダーを使う（`POLYBRISK_TEST_TEMP_DIR` で場所を変えられる）。テストや開発ツールを実行するときに `CFFIXED_USER_HOME` を一時フォルダーに向けると、プリセットの場所を省略したコードも実際のフォルダーを読まない。
- 開発ツール（`polybrisk_render`）は、既にあるファイルを置き換えない。毎回新しい出力先を指定する。意図して上書きするときだけ `--overwrite` を付ける。
- 事故や意図しない変更が起きたら、それ以上の操作を止めて、状況を報告する。

### 変更ルール
- 仕様改訂が必要なら `SPEC.md` の関連項目と `docs/DECISIONS.md` をセットで更新。
- パラメーターの範囲・デフォルト変更では既存プリセットの互換性を評価。
- コミット/PRメッセージにはテスト結果を含める。
