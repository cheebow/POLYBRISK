# POLYBRISK: 開発の指示（Claude Code と Codex で共通。`CLAUDE.md` はこのファイルを読み込む）

POLYBRISK: SuperSAW / Synth Brass / Stab に特化したシンセ（macOS は AU / VST3 / スタンドアロン、Windows は VST3 / スタンドアロン）。このリポジトリーは公開されている。

## 最初に読むもの

`SPEC.md`（製品要件の正本）と追加仕様 `docs/ADDON_TRANCE_GATE_ARPEGGIATOR.md`（Trance Gate / Arpeggiator。衝突する箇所は追加仕様を優先）。必要に応じて `docs/PARAMETER_IDS.md`、`docs/DECISIONS.md`。

## 進め方と承認

**1 つ上のフォルダーに、シリーズ共通の開発ルール（`../AGENTS.md`）があれば、先に読む**（保守者の環境。進め方・承認・Git・検証・リリース・報告は、そちらが優先）。なければ、このファイルだけで足りる。

- 承認された作業は、実装・検証・文書・コミットまで 1 つの作業として進め、承認済みのことを聞き直さない。技術的な判断と、作業の枝へのコミットに、個別の承認は要らない。
- **利用者の判断が要るもの**: 製品仕様の重大な変更、既存の音が変わる変更、互換性を失う変更、このリポジトリーへの push と `main` への統合（指示に含まれていれば、改めて聞かない）、署名・公証・タグ・Release・サイトの公開、インストール（利用者が行う）、依存（JUCE、共有ライブラリーなど）の版の変更、ライセンスの実質的な問題、復旧できない削除。
- 枝を作って作業する（`main` へ直接コミットしない）。force push をしない。始める前に `git status` を見て、利用者の未コミットの変更を守る。
- 変更に伴う文書の更新は、同じ作業の中で続けて行う。判断と互換性への影響は `docs/DECISIONS.md` に書く。失敗と未実施を隠さず、実行していない検証を確認済みと書かない。

## 製品と共通基盤

- **この製品のもの**: 音源エンジンと DSP、Trance Gate・アルペジオ、パラメーターの表（`docs/PARAMETER_IDS.md`）、プリセットの形式・ブラウザーの振る舞いと Factory 音色、画面のレイアウトと見た目。共通化のために、見た目・操作性・音を変えない。
- **共通基盤（CheebowAudioKit-Shared）のもの**: ファイルの安全な保存、JSON の検査、共通の UI 部品、ビルドの検査など。`CMakeLists.txt` が、公開した版の完全なコミットを固定して取得する。**Shared の側を直接直さない**（保守者の開発リポジトリー CheebowAudioKit から生成される）。製品の中で同じ部品や回避の実装を作らず、足りないものを記録して利用者に伝える。
- 製品だけの変更では、ほかの製品のビルド・検証と、Shared の更新をしない。

## 検証（変更の種類で選ぶ）

| 変更 | すること |
|---|---|
| 内部文書、README やガイドの誤字 | 差分とリンクを見る。ビルド・テスト・CI は要らない |
| ユーザーガイド、同梱文書（利用条件など） | 原稿から作り直し、内容とリンクを見る。配布物の中身は、配布物を作り直すときに照合する。製品のテストと音の検証は要らない |
| UI など、音・状態・ファイルに触れないコード | arm64 のビルド、関係するテスト、変えた画面とフォーカスの確認（`scripts/kit.sh check quick`） |
| DSP、リアルタイム処理 | 全テスト（確保の検出を含む）、公開版との音の比較。影響に応じて x86_64・pluginval・サニタイザー。既存の音が変わるなら、変える前に利用者の判断を求める |
| パラメーター、プリセット、状態の保存形式 | パラメーターの一覧の照合、前の版の状態とプリセットの読み込みと往復、公開版との比較 |
| インストーラー | 実行せずに中身を確かめる。利用者のファイル・ほかの製品・プラグインのフォルダーを消さない（まとめて消す処理を作らない） |
| 正式リリース | Deep（全テスト、両アーキテクチャー、pluginval 強さ 10、配布用ビルド、公開版との比較）を 1 回 |

- 前の版で保存した DAW のプロジェクトとプリセットが、同じ音・同じパラメーターで開けることを保つ（パラメーターの ID・順序・範囲・既定値・versionHint、保存形式）。公開版から採った比較の基準を書き換えない。
- 同じコミット・同じバイナリーの合格済みの検証を繰り返さない。データの消失・互換性・リアルタイム安全性の確認は先送りしない。
- 利用者に頼む手動の確認は、実際の DAW でしか分からない重要なものだけ。

## ビルドと検証: インストール済みプラグインを変えない

保守者は `scripts/kit.sh check` を使う（下の確認を自動で行う）。手でビルドするときは:

1. CMake の引数は、配列か個別の引数で渡す（複数の `-D` を 1 つの文字列にしない）。検証には、新しいビルドフォルダーを使う。

   ```sh
   args=(-G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release -DPOLYBRISK_COPY_PLUGIN=OFF -DJUCE_COPY_PLUGIN_AFTER_BUILD=OFF -DCHEEBOW_FORBID_PLUGIN_COPY=ON)
   cmake -S . -B "$build" "${args[@]}"
   grep -qx 'POLYBRISK_COPY_PLUGIN:BOOL=OFF' "$build/CMakeCache.txt" || { echo "auto-copy is not OFF: stop"; exit 1; }
   ```

2. **`POLYBRISK_COPY_PLUGIN` が厳密に `OFF` でなければ、ビルドしない。** 既定は `OFF` だが、前に構成したフォルダーには `ON` が残ることがある。`ON` にできるのは、`POLYBRISK_DEV_IDENTITY=ON` の開発用ビルドだけ。構成の検査は `cmake/CheebowProductBuild.cmake`（Shared）、そのテストは `scripts/test_cmake_guards.sh`。
3. テストと開発ツールは、`HOME`・`CFFIXED_USER_HOME`・`TMPDIR` を空のフォルダーにして実行する（`HOME` だけでは、JUCE は本来のホームを使う）。利用者の実際のプリセットと設定を使わない・変えない。
4. プラグインをインストールしない（コピー・上書き・削除、インストーラーの実行は利用者が行う）。インストール済みのものが変わったら、独断で戻さず、止めて報告する。

この製品では:

- 検証は `build/qa…`（Git 管理外）に新しく構成する。`scripts/build.sh`（開発用）は使わない。
- JUCE は `-DFETCHCONTENT_SOURCE_DIR_JUCE="$PWD/external/_deps/juce-src"` で取得済みのものを使う。`-DFETCHCONTENT_BASE_DIR="$build/_deps"` を付けると、ほかのビルドと中間生成物を共有しない。
- Shared は構成のときに取得して中身を確かめる（`<ビルド>/polybrisk-kit-source.txt` の `kind=sdk`）。`-DFETCHCONTENT_FULLY_DISCONNECTED=ON` は使わない。公開前の Shared は `-DPOLYBRISK_KIT_SDK_REPOSITORY=file://<ローカルのリポジトリー>`、Kit と一緒に変えるときだけ `-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=<手元の CheebowAudioKit>`（配布用ビルドは拒否する）。
- ファイルの書き込みのテストの注入口（`src/state/SafeFileFaults.h`）は、`polybrisk_tests` だけに入る。CTest `polybrisk_no_file_faults` が確かめる（プラグインもビルドしたフォルダーで実行する）。
- `polybrisk_render` には、毎回新しい出力先を指定する（意図した上書きだけ `--overwrite`）。テストの一時フォルダーは `POLYBRISK_TEST_TEMP_DIR` で変えられる。
- テストだけなら `--target polybrisk_tests`（プラグインのコピーは走らない）。
- ビルドのフォルダーは、消しても何も失わない一時領域にする。残す配布物と証跡を置かず、作業の終わりに不要なものを消す。

## 保守者の道具（`scripts/kit.sh`）

保守者の環境では、検証とリリースの道具（非公開の CheebowAudioKit。`CHEEBOW_KIT_DIR` か、隣の `../CheebowAudioKit`）をこのフォルダーから使う。手順は `scripts/kit.sh doc` が示す文書。

- `check quick` / `check standard --items …` / `check deep`: ビルドとテスト（自動コピー OFF の確認と、隔離した環境を含む。`--dry-run` で内容だけ）
- `prepare run POLYBRISK`: リリースの準備をまとめて行う（止まったら同じコマンドで再開）
- `release …`・`backup …`: 署名・公証、配布物の検証、外部バックアップ（公開の前に必須）、公開。`--approve-…` は、利用者がその操作を承認しているときだけ付ける

公開したタグ・Release・配布物を、消したり上書きしたりしない。README とサイトの版の表記は、公開の後に直す。

## 公開リポジトリーへの注意

- 手元の絶対パス、開発リポジトリーの内部の文書の中身、署名・公証の情報、個人の情報を、コード・文書・コミットのメッセージ・CI に書かない。
- 非公開のリポジトリーがなくても、README の手順でビルドとテストができる状態を保つ。

## この製品の決まり

1. オーディオコールバックで、メモリ確保、ロック待機、ファイル I/O、JSON の解析をしない。
2. DSP と、UI・プリセット管理の依存を分ける。
3. パラメーターの ID を 1 か所で管理し、ホストのオートメーションと状態の復元を壊さない。範囲・既定値を変えるときは、既存のプリセットの互換性を評価する。
4. 仕様が曖昧なら、SPEC の `[暫定]` を初期値に使い、`docs/DECISIONS.md` に記録する。仕様を改訂するときは、`SPEC.md` と `docs/DECISIONS.md` を一緒に直す。
5. 128 プリセットを、単純な数値差分やダミーデータで水増ししない。
