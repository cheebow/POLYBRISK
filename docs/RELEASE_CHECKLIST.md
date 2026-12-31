# POLYBRISK: リリース前のチェックリスト

次の版を出すときに使う。検証の種類と承認は [`AGENTS.md`](../AGENTS.md)。保守者は `scripts/kit.sh prepare run POLYBRISK` で、1〜2 の自動の項目をまとめて行う。前の版の結果は [`DECISIONS.md`](DECISIONS.md) にある。

## 1. コードとテスト（自動）

- [ ] 全テストが arm64 と x86_64（Rosetta 2）で合格（`scripts/test.sh`、[`TEST_PLAN.md`](TEST_PLAN.md)）
- [ ] pluginval 強さ 10（VST3・AU）
- [ ] 公開版との比較: パラメーター、状態、プリセット、音（意図した違いは、理由が `DECISIONS.md` にある）

## 2. 識別子と版

- [ ] 識別子が公開版と同じ: Bundle ID `info.cheebow.polybrisk`、AU `aumu Pbrk Chbw`
- [ ] `CMakeLists.txt` の `project(POLYBRISK VERSION x.y.z)` が、出す版
- [ ] ホストパラメーターの ID とプリセットの形式を、公開版から壊していない（[`PARAMETER_IDS.md`](PARAMETER_IDS.md)）

## 3. 配布物（署名・公証は、利用者の承認の後）

`SIGN_APP`・`SIGN_PKG`・`NOTARY_PROFILE` を環境変数で渡して `scripts/package.sh` を実行すると、Universal のビルド、署名、公証、チケットの添付まで行う（値を文書やログに書かない）。省くと、署名なしの手元用になる。

- [ ] 3 つの部品が Universal、`DEV` の印なし、入れ先が `/Library/Audio/Plug-Ins/VST3`・`/Library/Audio/Plug-Ins/Components`・`/Applications`
- [ ] `spctl --assess --type install -vv <pkg>` が「Notarized Developer ID」
- [ ] インストーラーの中身が、ほかのファイルを消さない（実行せずに展開して確かめる）
- [ ] 利用者がインストールした製品版で `auval -v aumu Pbrk Chbw` が合格
- [ ] DAW での最小限の確認（既存のプロジェクトを開く、発音、保存と再読み込み）。利用者が持っている DAW だけ

## 4. 公開（利用者の承認の後）

- [ ] 配布物の外部バックアップ
- [ ] タグと GitHub Release（インストーラー、SHA-256）
- [ ] 公開した場所から取り直して、SHA-256 を照合
- [ ] README・ユーザーガイド・公式サイトの版の表記

## 判断が済んでいないもの

- 製品名とロゴの商標の確認（D-013）。

Windows 版は、Mac 版とは別に準備と公開をする。
