# MadoiTotemPole のビルド(開発者向け)

使うだけなら、ビルドは要らない。[README](README.md) の「はじめかた」を参照。

- ビルド環境: Visual Studio 2022(v143)、x64 のみ
- 対象: OBS Studio 33.0 以降(33.0.1 で確認)、JUCE 9.0.6
- ポータブル版 OBS では `DEPLOY_DIR` を `<OBSフォルダ>\plugins\MadoiTotemPole` にする
- `/utf-8` は使っていない。ソースは BOM 付き UTF-8。JUCE 側の C4819 警告は抑止している

## 1. 用意するもの

| もの | 入手先 | 置き場所(既定) |
|---|---|---|
| Visual Studio 2022 | 「C++ によるデスクトップ開発」ワークロード(Windows 10/11 SDK を含む) | ― |
| JUCE 9.x(9.0.6 推奨) | https://github.com/juce-framework/JUCE/releases から Source code (zip) | `external\JUCE` |
| OBS Studio のソース | https://github.com/obsproject/obs-studio/releases から **インストール済み OBS と同じバージョン** の Source code (zip) | `external\obs-studio` |
| インストール済み OBS Studio | 普段使っているもの | 自動で探す(インストーラーが書くレジストリ → `C:\Program Files\obs-studio` → Steam 版)。ポータブル版などは `Paths.user.props` の `OBS_DIR` で指定 |

置いた後のフォルダ構成:

```
MadoiTotemPole\
  MadoiTotemPole.sln
  Paths.props
  external\
    JUCE\modules\juce_core\...            ← JUCE の zip を展開してフォルダ名を JUCE に
    obs-studio\libobs\obs-module.h ...    ← OBS ソースの zip を展開してフォルダ名を obs-studio に
```

- OBS のソースはヘッダ(`libobs`)を使うだけなので、サブモジュールは不要(zip で十分)。
- `obs.lib` はビルド時に、インストール済みの `obs.dll` から自動生成する(`tools\make-obs-lib.ps1`)。OBS 本体をビルドする必要はない。
- Qt 6 のヘッダとインポートライブラリは、初回のビルド時に自動でダウンロードして `external\qt6` に置く(`tools\get-qt.ps1`、約 250MB)。
  OBS 33.0.1 が使っているものと同じ版。`external\qt6.zip` があれば、ダウンロードせずにそれを使う。
- 場所を変える場合は `Paths.props` を書き換えるか、同じフォルダに `Paths.user.props` を作って上書きする。

```xml
<!-- Paths.user.props の例 -->
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <PropertyGroup>
    <JUCE_DIR>D:\libs\JUCE</JUCE_DIR>
    <OBS_SRC_DIR>D:\libs\obs-studio-33.0.1</OBS_SRC_DIR>
  </PropertyGroup>
</Project>
```

> **バージョンに注意**: OBS は「自分より新しい libobs のヘッダでビルドされたプラグイン」を読み込まない。
> ソースのバージョンは、インストール済み OBS(ヘルプ → バージョン情報)と同じか、それより古いものにする。

## 2. ビルド

1. `MadoiTotemPole.sln` を開く
2. OBS を閉じる(起動中は DLL がロックされていて、入れ替えられない)
3. 構成を `Release | x64` にする(デバッグするときは `Debug | x64`)
4. ビルドする。最後に「このアプリがデバイスに変更を加えることを許可しますか?」と出たら「はい」を押す

> **管理者の確認について**: OBS がプラグインを読む `C:\ProgramData` の下は、インストーラーで入れた後などは管理者でないと書き換えられない。
> そのため、必要なときだけビルドの最後に確認が出る。Visual Studio を管理者として起動しておけば、確認は出ない。
> 「いいえ」を押したり OBS が起動中だったりするとコピーできず、OBS は古いファイルのまま動く。このときは気づけるように、ビルドをエラーにしている(`dist` にはできている)。もう一度ビルドすればよい。

- 初回は JUCE のビルドに数分かかる(`juce_static` プロジェクト)。2 回目以降は差分だけ。
- パスが間違っていると、ビルド開始時に日本語のエラーメッセージが出る。

ビルド後は次の場所にコピーされる:

- `dist\MadoiTotemPole\` … 配布用の一式
- `C:\ProgramData\obs-studio\plugins\MadoiTotemPole\` … OBS が読み込む場所(`Paths.props` の `DEPLOY_TO_OBS` で無効にできる)

```
MadoiTotemPole\
  MadoiTotemPole.dll
  MadoiTotemPoleScanner.exe
  data\locale\en-US.ini, ja-JP.ini
```

手でコピーするときは、DLL だけでなく `data` フォルダも一緒に入れる(古いままだと、画面に `PresetName` のようなキー名が出る)。

### インストーラーを作る

[Inno Setup](https://jrsoftware.org/isinfo.php) 6.7 以降を入れて(`winget install JRSoftware.InnoSetup`)、`tools\make-installer.cmd` を実行する。
Release のビルドからまとめて行い、`build\installer\` に exe ができる。
GitHub では、`v0.1.0` のようなタグを push すると、同じものを自動で作って下書きのリリースに載せる(`.github\workflows\build.yml`)。

版の番号は `installer\MadoiTotemPole.iss` の `AppVersion` に書く(`-Version` を付けたときはそちらが優先)。同じ番号が DLL にも入り、新しい版が出ているかの比較に使われる。
改造版を配るときは、`src\obs\UpdateCheck.cpp` の先頭にある問い合わせ先とダウンロード元、インストーラーのファイル名を、自分のリポジトリに合わせて変える。
画面からの更新は、リリースの `MadoiTotemPole-(番号)-setup.exe` を探して使う。ファイル名と、`.iss` の `/WAITPID`、`/OPENOBS` を変えると、前の版からの更新ができなくなる。

### デバッグ

`MadoiTotemPole` をスタートアッププロジェクトにして F5 を押すと、`obs64.exe` が起動してアタッチされた状態になる。
Debug ビルドでは JUCE の `jassert` で止まることがある(多くはプラグイン側の問題の検知なので、続行してよい)。

## 3. 構成

```
src\obs\    libobs のヘッダだけを使う部分(モジュールの入口、フィルタのコールバック)
            OutputSync.h は libobs にも JUCE にも依存しない(出力ディレイとズレの解析)
            RemoteControl.cpp は obs-websocket とのやり取り(libobs の proc_handler を通すので、リンクもヘッダも要らない)
            PropertiesLayout.cpp は Qt のヘッダだけを使う(プロパティ画面の番号のボタンを横に並べ直す)
            PresetDialogs.cpp も Qt のヘッダだけを使う(プリセットの書き出し・読み込みで選ぶ画面)
            UpdateCheck.cpp は GitHub のリリースに新しい版が無いかを調べ、インストーラーのダウンロードと起動もする(WinHTTP。専用のスレッド)
            UpdateFlow.cpp は更新のボタンを押したときの流れ、UpdateDialog.cpp はその画面(Qt)
src\host\   JUCE のヘッダだけを使う部分(VST3 ホスト、UI、スキャンの安全装置 ScanGuard、
            落ちたときの備え CrashGuard / CrashTrap、診断情報 Diagnostics)
            LevelMeter.h は libobs にも JUCE にも依存しない(メーター、負荷、加工前後の音量差の計算)
src\scanner\ MadoiTotemPoleScanner.exe(スキャン用の子プロセス)
            両者の境界は HostApi.h(どちらのヘッダにも依存しない)
tests\      CrashTests: わざと落ちるプラグインで、落ちたときの動きを確かめる(GitHub Actions で動く。ソリューションには入れていない)
shim\       obsconfig.h(OBS のビルド時に生成されるヘッダの代わり)
juce_static JUCE モジュールの静的ライブラリ(ソースはワイルドカードで JUCE_DIR から拾う)
tools\      obs.lib の生成、Qt のヘッダの用意、ビルド後のコピー
```

スレッドについて:

- JUCE のメッセージスレッドは OBS の UI(Qt)スレッドと同じ。Qt のイベントループが Win32 メッセージを配送するので、JUCE のウィンドウもそのまま動く。
- `filter_audio`(音声スレッド)はロックを TryLock で取る。UI でチェーンを編集している最中のごく短い間だけ、素通し(無加工)になる。
- OBS はフィルタの破棄を別スレッドで行うことがあるため、VST3 の破棄はメッセージスレッドに回している。
