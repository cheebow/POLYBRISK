# Claude Code 開発指示 — POLYBRISK

## 目的
`SPEC.md` に記載した SuperSAW / Synth Brass / Stab 特化の macOS AU/VST3 シンセを、段階的に開発する。

## 最重要ルール
1. **最初に `SPEC.md` 全体を読む。** `SPEC.md` を製品要件の正本とする。追加仕様 `docs/ADDON_TRANCE_GATE_ARPEGGIATOR.md`（Trance Gate / Arpeggiator）も読み、衝突する箇所は追加仕様を優先する。
2. いきなりすべてを実装しない。`SPEC.md` の Phase 0 → Phase 7 の順に進む（Phase 4 と 5 の間に Phase 4.5 — Rhythm）。
3. 各フェーズで **ビルド可能な状態、テスト、動作手順** を必ず残す。
4. オーディオコールバックでメモリ確保、ロック待機、ファイルI/O、JSONパースをしない。
5. DSPとUI/プリセット管理の依存関係を分離する。
6. StableなParameter IDを一か所で管理し、ホストオートメーションと状態復元を壊さない。
7. 仕様に曖昧さがある場合、SPECの`[暫定]`を初期値として使い、`docs/DECISIONS.md`に採用した判断を記録する。
8. 128プリセット（当初の目標は256。D-060で変更）を単純な数値差分やダミーデータで水増ししない。
9. 失敗したコマンド・未テスト項目は隠さず報告する。
10. JUCEの採用バージョン、ライセンス、Xcode/CMake環境は実装開始時に検証する。

## ビルドと検証: インストール済みプラグインを変えない（最重要）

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

### 検証で守ること

- JUCE は取得し直さない: `-DFETCHCONTENT_SOURCE_DIR_JUCE="$PWD/external/_deps/juce-src"` で、取得済みの JUCE を参照する。ビルドフォルダーごとに `-DFETCHCONTENT_BASE_DIR="$build/_deps"` を付けると、既存のビルドと中間生成物を共有しない。
- CheebowAudioKit SDK（`docs/DECISIONS.md` D-085）は、`CMakeLists.txt` で固定した完全なコミットを、構成のときに取得して中身を確かめる（`<ビルド>/polybrisk-kit-source.txt` の `kind=sdk`）。そのため `-DFETCHCONTENT_FULLY_DISCONNECTED=ON` は使わない（SDK を取得できない。配布用ビルドは拒否する）。公開前の SDK は `-DPOLYBRISK_KIT_SDK_REPOSITORY=file://<ローカルの SDK のリポジトリー>` で渡す。Kit と一緒に変えるときだけ `-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=<手元の CheebowAudioKit>`（構成が `local-kit-…` と表示する）。配布用ビルド（`-DPOLYBRISK_DISTRIBUTION_BUILD=ON`、`scripts/package.sh`）は、手元の Kit を拒否し、固定した SDK だけを使う。SDK の側を直接直さない（直すのは CheebowAudioKit の開発リポジトリー）。
- ファイルの書き込みのテストの注入口（`src/state/SafeFileFaults.h`）は、テストのプログラム（`polybrisk_tests`）だけに入る。プラグインと開発ツールに入っていないことは CTest `polybrisk_no_file_faults` が確かめる（プラグインのターゲットもビルドしたフォルダーで実行する）。
- ユーザーの実際のデータ（`~/Library/Application Support/POLYBRISK`）を使わない・変えない。テストは一時フォルダーを使う（`POLYBRISK_TEST_TEMP_DIR` で場所を変えられる）。テストや開発ツールを実行するときに `CFFIXED_USER_HOME` を一時フォルダーに向けると、プリセットの場所を省略したコードも実際のフォルダーを読まない。
- 開発ツール（`polybrisk_render`）は、既にあるファイルを置き換えない。毎回新しい出力先を指定する。意図して上書きするときだけ `--overwrite` を付ける。
- 事故や意図しない変更が起きたら、それ以上の操作を止めて、状況を報告する。

## 開始時に実行すること
- 現在のリポジトリと開発環境を検査する。
- `docs/ARCHITECTURE.md`、`docs/PARAMETER_IDS.md`、`docs/DECISIONS.md`、`docs/TEST_PLAN.md` を作成・更新する。
- Phase 0 の作業計画と受け入れテストを確認して着手する。
- `juce_add_plugin` を使いAU/VST3 Instrumentがビルドできるようにする。
- MIDIノートで音が出て、DAWのプロジェクトを保存復元できるまでを最初の完了条件とする。

## 変更ルール
- 仕様改訂が必要なら `SPEC.md` の関連項目と `docs/DECISIONS.md` をセットで更新。
- パラメーターの範囲・デフォルト変更では既存プリセットの互換性を評価。
- コミット/PRメッセージにはPhaseとテスト結果を含める。

## 各フェーズ終了時の報告形式
- 実装したもの
- 変更ファイル
- 実行したビルド/テストと結果
- DAWでの実機確認事項と未確認事項
- 次フェーズの作業候補
