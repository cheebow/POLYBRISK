# POLYBRISK for Windows: インストールの案内 / Installation guide

Windows 版（x64、VST3）のインストーラーの案内です。インストーラーは、この文書を `README-Windows.md` という名前でインストール先に置きます。プラグインの使い方は[ユーザーガイド](https://github.com/cheebow/POLYBRISK/blob/main/docs/USER_GUIDE.md)にあります。

This is the guide to the Windows installer (x64, VST3). The installer puts it next to the uninstaller as `README-Windows.md`. How to use the plug-in: the [User Guide](https://github.com/cheebow/POLYBRISK/blob/main/docs/USER_GUIDE.md) (Japanese).

> **インストーラーとプラグインは、コード署名のない先行公開です。** Windows の保護機能が警告を表示したり、実行を止めたりすることがあります。保護機能を無効にしないでください（下の「インストーラーは署名されていません」）。
>
> **The installer and the plug-in are an early release without a code signature.** Windows may warn about them or refuse to run them. Do not turn your protection off (see "The installer is not signed" below).

[日本語](#日本語) / [English](#english)

---

## 日本語

### 動作環境

- Windows 11（64 ビット、x64）。動作を確かめたのは Windows 11 です。Windows 10（64 ビット）でも動くように作っていますが、実機ではまだ試せていません
- VST3 に対応したホスト（DAW）。インストーラーが入れるのは VST3 プラグインだけです（スタンドアロンアプリは入りません）
- Microsoft Visual C++ 再頒布可能パッケージ（X64）。多くの PC には、すでに入っています。入っていないときは、インストーラーが知らせます（下の「Visual C++ のランタイム」）

### インストーラーは署名されていません

POLYBRISK の Windows 用インストーラーとプラグインには、**コード署名がありません**。そのため、Windows が次のように表示することがあります。

- ダウンロードしたとき、ブラウザーが「一般的にダウンロードされていません」などと表示する。
- 実行したとき、Microsoft Defender SmartScreen が「Windows によって PC が保護されました」と表示する。
- 管理者の確認（ユーザー アカウント制御）の画面で、発行元が「不明な発行元」と表示される。

これらは、署名がないことを知らせる表示です。先へ進む前に、**ファイルが本物であることを自分で確かめてください。**

1. 公式の配布ページ（GitHub の `cheebow/POLYBRISK` の Releases）からダウンロードする。ほかの場所で手に入れたファイルは使わない。
2. 配布ページにある SHA-256 の値と、ダウンロードしたファイルの値を比べる。PowerShell で次を実行すると、ファイルの値が表示されます。

   ```powershell
   Get-FileHash .\POLYBRISK-<バージョン>-Windows-x64-Setup.exe -Algorithm SHA256
   ```

3. 値が同じときだけ、実行する。違うときは、実行しないでファイルを捨てる。

**ウイルス対策ソフト、SmartScreen、スマート アプリ コントロールなどの保護を、無効にしないでください。** このインストーラーのために保護を切る必要はありません。

**保護機能によって、実行できない場合があります。** スマート アプリ コントロールがオンの PC や、組織が管理している PC では、署名のないプログラムの実行が止められることがあります。ウイルス対策ソフトが、署名のないインストーラーやプラグインを止めることもあります。その場合、その PC には、今のインストーラーではインストールできません。保護を切って入れることは、勧めません。

### 「Windows によって PC が保護されました」と表示されたとき

インストーラーを起動すると、Microsoft Defender SmartScreen が「Windows によって PC が保護されました」という画面を表示することがあります。コード署名がないために出る表示です。次の順に進めます。

1. 公式の配布ページからダウンロードしたファイルであり、公開されている SHA-256 と一致することを確かめる（上の手順）。
2. 警告の画面の「**詳細情報**」をクリックする。
3. 「**実行**」ボタンが表示されます。配布元とファイルを信頼できる場合は、「実行」をクリックする。

「実行」ボタンが表示されない場合や、スマート アプリ コントロールなどによって実行が禁止されている場合は、**インストールを中止してください。** その PC には、今のインストーラーではインストールできません。

Windows のセキュリティ機能やウイルス対策ソフトを、無効にしないでください。

### インストール

1. プラグインを使っているホスト（DAW）を、すべて終了する。
2. インストーラー（`POLYBRISK-<バージョン>-Windows-x64-Setup.exe`）を実行する。「Windows によって PC が保護されました」と表示されたら、上の節の順に進める。管理者の確認が出ます。
3. 画面の案内に沿って進める。インストール先は決まっていて、選べません。
4. ホストを起動して、プラグインを読み込み直す（再スキャン）。

インストールされるもの:

| 場所 | 内容 |
|---|---|
| `C:\Program Files\Common Files\VST3\POLYBRISK.vst3` | VST3 プラグイン |
| `C:\Program Files\CHEEBOW\POLYBRISK` | ライセンス、第三者のソフトウェアの表記、この案内、アンインストーラー |

インストーラーが**しないこと**: ショートカットを作る、ホストを閉じる、PC を再起動する、何かをダウンロードする、ほかのプログラムを実行する、あなたのプリセットや設定に触れる。

### アップデート

新しいバージョンのインストーラーを、そのまま実行します。前のバージョンをアンインストールする必要はありません。自分で保存したプリセットと設定は、そのまま残ります。

**古いバージョンへは戻りません。** インストール済みのものより古いインストーラーを実行すると、何も変えずに止まります。意図して古いバージョンに戻すときは、先にアンインストールしてください。

### アンインストール

「設定」>「アプリ」>「インストールされているアプリ」で POLYBRISK を選び、「アンインストール」を実行します。先に、ホストを終了してください。

アンインストーラーが削除するのは、インストーラーが入れたファイルだけです。**自分で保存したプリセットと設定は残ります。** それらも消すときは、次のフォルダーを自分で削除してください。

```text
%APPDATA%\CHEEBOW\POLYBRISK
```

### インストーラーが止まったとき

インストーラーは、何かを変える前に確かめて、次の場合は**何も変えずに**止まります。表示を読んで、対処してから、もう一度実行してください。

| 表示の内容 | 理由 | 対処 |
|---|---|---|
| POLYBRISK が、ほかのプログラムで使用中 | ホストがプラグインを読み込んでいる | 作業を保存してホストを終了する |
| このインストーラーが入れたものではない POLYBRISK.vst3 がある | VST3 のフォルダーに、このインストーラーの記録にない `POLYBRISK.vst3` がある（自分でコピーしたもの、ソースからビルドして置いたもの、別の製品など）。インストーラーは、それを置き換えも削除もしません | 不要なら、そのフォルダーを自分で別の場所へ移動する |
| より新しいバージョンが、すでにインストールされている | 古いバージョンで上書きしない | そのまま使う。意図して戻すなら、先にアンインストールする |
| Microsoft Visual C++ 再頒布可能パッケージが必要 | ランタイムがない、または古い | 下の「Visual C++ のランタイム」 |
| インストール先の指定（/DIR=）はできません | コマンドラインでフォルダーを指定した | 指定を外す |

### Visual C++ のランタイム

POLYBRISK は、PC に入っている Microsoft Visual C++ のランタイム（`vcruntime140.dll`、`vcruntime140_1.dll`、`msvcp140.dll`）を使います。これは POLYBRISK の一部ではなく、インストーラーにも入っていません。インストーラーは、あるかどうかを確かめるだけで、ダウンロードもインストールもしません。

必要だと表示されたときは、Microsoft のサイトから、**X64** 用の最新の「Visual C++ 再頒布可能パッケージ」を入手してインストールし、その後で POLYBRISK のインストーラーをもう一度実行してください。

<https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist>

### ライセンス

POLYBRISK は GNU Affero General Public License v3.0 のフリーソフトウェアです。ソースコードは <https://github.com/cheebow/POLYBRISK> にあります。ライセンスと第三者のソフトウェアの表記は、インストール先の `LICENSE.txt`、`THIRD_PARTY_NOTICES.md`、`licenses` フォルダーにあります。

---

## English

### Requirements

- Windows 11 (64-bit, x64). It was checked on Windows 11. It is built to run on Windows 10 (64-bit) too, but that has not been tried on a real PC yet
- A host (DAW) that loads VST3 plug-ins. The installer installs the VST3 plug-in only (no standalone app)
- The Microsoft Visual C++ Redistributable (X64). Most PCs already have it. If yours does not, the installer tells you (see "The Visual C++ runtime" below)

### The installer is not signed

The Windows installer and the plug-in of POLYBRISK have **no code signature**. Windows may therefore show one of these:

- When you download the file, the browser says that it is not commonly downloaded.
- When you run it, Microsoft Defender SmartScreen says "Windows protected your PC".
- The administrator prompt (User Account Control) shows "Unknown publisher".

These notices tell you that the file is not signed. Before you go on, **check for yourself that the file is the real one.**

1. Download it from the official place only (the Releases of `cheebow/POLYBRISK` on GitHub). Do not use a file from anywhere else.
2. Compare the SHA-256 value on the release page with the value of the file you downloaded. In PowerShell:

   ```powershell
   Get-FileHash .\POLYBRISK-<version>-Windows-x64-Setup.exe -Algorithm SHA256
   ```

3. Run the file only when the two values are the same. If they differ, do not run it; delete it.

**Do not turn off your antivirus software, SmartScreen, Smart App Control or any other protection.** This installer never needs that.

**Your protection may not let it run.** On a PC where Smart App Control is on, or on a PC that an organisation manages, a program without a signature may be blocked. Antivirus software may also stop an unsigned installer or plug-in. In that case the present installer cannot be used on that PC. We do not recommend turning protection off to install it.

### When Windows says "Windows protected your PC"

When you start the installer, Microsoft Defender SmartScreen may show a window that says "Windows protected your PC". It appears because the installer has no code signature. Go on like this:

1. Make sure that the file was downloaded from the official release page and that its SHA-256 matches the published one (the steps above).
2. In the warning window, click "**More info**".
3. A "**Run anyway**" button appears. If you trust the source and the file, click "Run anyway".

If there is no "Run anyway" button, or if Smart App Control or another protection does not allow the file to run, **stop the installation.** The present installer cannot be used on that PC.

Do not turn off the security features of Windows or your antivirus software.

### Installing

1. Quit every host (DAW) that uses the plug-in.
2. Run the installer (`POLYBRISK-<version>-Windows-x64-Setup.exe`). If "Windows protected your PC" appears, follow the section above. Windows asks for administrator approval.
3. Follow the pages. The folders are fixed and cannot be chosen.
4. Start your host and let it scan its plug-ins again.

What is installed:

| Place | Content |
|---|---|
| `C:\Program Files\Common Files\VST3\POLYBRISK.vst3` | the VST3 plug-in |
| `C:\Program Files\CHEEBOW\POLYBRISK` | the licence, the third-party notices, this guide, the uninstaller |

What the installer **never** does: make shortcuts, close a host, restart the PC, download anything, start another program, touch your presets or settings.

### Updating

Run the installer of the new version. You do not need to uninstall the old one first. Your own presets and settings stay as they are.

**It does not go back to an older version.** An installer that is older than the installed plug-in stops and changes nothing. To go back on purpose, uninstall first.

### Uninstalling

Open Settings > Apps > Installed apps, choose POLYBRISK and then Uninstall. Quit your host first.

The uninstaller removes the files the installer installed, and nothing else. **Your own presets and settings stay.** To remove them too, delete this folder yourself:

```text
%APPDATA%\CHEEBOW\POLYBRISK
```

### When the installer stops

Before it changes anything, the installer checks a few things. In the cases below it stops and **changes nothing**. Read the message, do what it says, and run the installer again.

| The message says | Why | What to do |
|---|---|---|
| POLYBRISK is in use by another program | a host has the plug-in loaded | save your work and quit the host |
| A POLYBRISK.vst3 that this installer did not install is already there | the VST3 folder holds a `POLYBRISK.vst3` this installer has no record of (a copy you made, one you built from the source, another product). The installer neither replaces nor removes it | if you do not need it, move that folder to another place yourself |
| A newer version is already installed | an older version never replaces a newer one | keep using it; to go back on purpose, uninstall first |
| The Microsoft Visual C++ Redistributable is needed | the runtime is missing or too old | see "The Visual C++ runtime" below |
| Another folder (/DIR=) cannot be chosen | a folder was given on the command line | run it without that option |

### The Visual C++ runtime

POLYBRISK uses the Microsoft Visual C++ runtime that is installed on your PC (`vcruntime140.dll`, `vcruntime140_1.dll`, `msvcp140.dll`). It is not part of POLYBRISK and it is not in the installer. The installer only looks whether it is there: it downloads and installs nothing.

When the installer says it is needed, get the latest "Visual C++ Redistributable" for **X64** from Microsoft, install it, and then run the installer of POLYBRISK again.

<https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist>

### Licence

POLYBRISK is free software under the GNU Affero General Public License v3.0. The source code is at <https://github.com/cheebow/POLYBRISK>. The licence and the third-party notices are in the installation folder: `LICENSE.txt`, `THIRD_PARTY_NOTICES.md` and the `licenses` folder.
