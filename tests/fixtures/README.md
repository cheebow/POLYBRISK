# テスト用の fixture

`tests/state/StateSafetyTests.cpp` が使う、ホストの状態（XML）です。

| ファイル | 内容 |
|---|---|
| `state-0.1.0-default.xml` | 0.1.0 の、起動直後の状態 |
| `state-0.1.0-anthem-saw.xml` | Factory の `Anthem Saw` を読んだ状態 |
| `state-0.1.0-sweep-gate-trance.xml` | Factory の `Sweep Gate Trance` を読んだ状態（復元すると `fx.phaser.rate` の最後の 1 ビットが変わる。JUCE の正規化の往復によるもので、0.1.0 でも同じ） |
| `state-0.1.0-edited.xml` | `Anthem Saw` の状態を、0.1.0 が書き得る範囲で編集したもの（CC の割当、カーブ、ステレオの Gate パターン、編集済みの印、User の音色、Dirty、Advanced 表示、OUT、マクロの値） |
| `state-0.1.0-nan.xml` | パラメーターの値が `nan` / `-nan` / `inf` になった状態（0.1.0 は、ホストの数値入力で NaN になったパラメーターを `nan` として保存し得る） |
| `state-0.1.0-no-meta.xml` | `META` のない古い形 |
| `*.expected.xml` | 上の各ファイルを、**0.1.0 のソース（コミット `886c51a`）のビルド**が復元して、保存し直した結果 |

最初の 3 つは、0.1.0 のソースのビルドが実際に書き出したものです（`polybrisk_qa states`）。`edited`・`nan`・`no-meta` は、それを手で編集したものです。

期待値の作り方（基準コミットを別フォルダーへ書き出してビルドし、`tools/QaDump.cpp` だけを足したもの）:

```sh
polybrisk_qa resave tests/fixtures/state-0.1.0-default.xml > tests/fixtures/state-0.1.0-default.expected.xml
```

`resave` は、Factory の 7 番目の音色を読んだ状態から復元します（復元されなかった値が、既定値と見分けられるように）。テストも同じ出発点を使います。

公開した 0.1.0 のバイナリーそのものが書いた状態ではありません（ソースは同じです。`docs/MAINTENANCE_REPORT.md` §9）。

## preset-scenario-0.1.2.txt

プリセットの管理の「同じ操作 → 同じ結果」の記録（`tests/state/PresetScenarioTests.cpp`）。0.1.2 の実装が書き出したもので、操作ごとの結果と文面、一覧、いまの音色、User フォルダーと `settings.json` のファイル名と中身が入っている。プリセットの管理に手を入れたときに、出力がこれと 1 行も違わないことを確かめる（違いは、挙動の変化）。**新しい出力に合わせて書き換えない。**

実行のたびに変わる値（新しく作る ID、一時フォルダーの場所）は、比べる前に置き換えてある。作り方:

```sh
POLYBRISK_WRITE_PRESET_SCENARIO=<出力先> polybrisk_tests --category presetscenario
```
