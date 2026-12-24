# MadoiTotemPole

OBS Studio 用の音声フィルタ。VST3 プラグインを複数直列につないで処理する、VST3プラグインホスト for OBS Studio。旧名: obs-vst3-host。
VST3 のホスト処理には JUCE を使用。

> An OBS Studio audio filter that hosts a chain of 64-bit VST3 plug-ins. Windows x64, OBS Studio 33.0 or later. The UI is in Japanese and English.

## インストール

1. [Releases](https://github.com/beautyplanets/madoi-totempole/releases) から `MadoiTotemPole-(バージョン)-setup.exe` をダウンロードする
2. OBS を閉じてから実行する。途中の画面では、普通は「通常版」のまま進む(OBS を標準と違うフォルダに入れていても同じ)。OBS のフォルダに `portable_mode.txt` がある場合だけ「ポータブル版」を選び、OBS のフォルダを指定する
3. OBS を起動し、音声ソースの「フィルタ」→「+」→「MadoiTotemPole」(使い方は「3. 使い方」)

- 対応: Windows 10 / 11(64bit)、OBS Studio 33.0 以降。32.x 以前では読み込まれない
- 署名をしていないため、Windows の SmartScreen が警告を出すことがある。「詳細情報」→「実行」で進む
- アンインストールは Windows の「設定」→「アプリ」→「MadoiTotemPole」。設定(`%APPDATA%\obs-studio\plugin_config\MadoiTotemPole`)は残る
- 旧名(obs-vst3-host)の版が入っていれば、インストーラーが外す。フィルタの種類は同じなので、シーンコレクションのフィルタとチェーンはそのまま使える。
  設定(スキャン対象フォルダ、プラグイン一覧、無視リスト)は、初回の起動時に `plugin_config\obs-vst3-host` から写す(元のファイルも残る)
- 名前の変わった MadoiVoice のプラグイン(SplineEQ → MadoiBendEQ、MadoiAutoKey → MadoiAutoAdapt、MadoiDeRoom → MadoiDeRev)がチェーンに入っていれば、新しいファイルへ自動でつなぎ直す

以下は開発者向けの情報も含む。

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
2. 構成を `Release | x64` にする(デバッグするときは `Debug | x64`)
3. ビルド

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

OBS の起動中は DLL がロックされているため、コピーに失敗して警告が出る(ビルド自体は成功扱い)。OBS を閉じてからビルドする。
権限エラーになる場合は、一度だけ管理者として VS を起動してビルドするか、`dist` の中身を手でコピーする。

### インストーラーを作る

[Inno Setup](https://jrsoftware.org/isinfo.php) 6.7 以降を入れて(`winget install JRSoftware.InnoSetup`)、`tools\make-installer.cmd` を実行する。
Release のビルドからまとめて行い、`build\installer\` に exe ができる。
GitHub では、`v0.1.0` のようなタグを push すると、同じものを自動で作って下書きのリリースに載せる(`.github\workflows\build.yml`)。

### デバッグ

`MadoiTotemPole` をスタートアッププロジェクトにして F5 を押すと、`obs64.exe` が起動してアタッチされた状態になる。
Debug ビルドでは JUCE の `jassert` で止まることがある(多くはプラグイン側の問題の検知なので、続行してよい)。

## 3. 使い方

1. OBS で音声ソース(マイクなど)を右クリック → フィルタ → 「+」→「MadoiTotemPole」
2. 「プラグイン一覧 / スキャン...」→「スキャン対象フォルダ」タブでフォルダを確認し、「このフォルダ群をスキャン」
   (フォルダの追加・削除はその場で保存される)
3. 「プラグインチェーンを開く...」→「追加...」でプラグインを選ぶ。上から順に処理される
4. 行をダブルクリック、または「エディタを開く」でプラグインの画面を開く

- チェーンの構成と各プラグインの状態は、OBS のシーンコレクションに保存される。
- プラグイン一覧は `%APPDATA%\obs-studio\plugin_config\MadoiTotemPole\known-plugins.xml` に保存される。
- 前回の起動時に読み込めなかったプラグインは「[読み込み失敗]」と表示し、状態はそのまま保持する(再インストールすれば復帰する)。

### スキャンと無視リスト

- スキャンは `MadoiTotemPoleScanner.exe`(DLL と同じフォルダ)が 1 ファイルずつ別プロセスで行う。プラグインが落ちても固まっても OBS は無事。
- 読み込む前に必ずログへ書く(`scan.log`、1 行ごとに閉じるので直後に落ちても残る)。OBS のログにも同じ内容が出る。
- クラッシュ・60 秒無応答・情報が取れなかったプラグインは、無視リスト(`ignore-list.txt`)に理由付きで追記され、以後のスキャンでは読み込まない。
- 無視リストはスキャン画面の上半分に表示される。対象プラグインを更新したら、チェックを付けて「チェックした項目を再チェック」。
  落ちずに情報が取れたら無視リストから外れ、プラグイン一覧に登録される。失敗したらリストに残る。
- スキャンは差分で行う。前回から中身(バンドルなら `Contents\x86_64-win` の DLL と `moduleinfo.json` のサイズ・更新時刻)が変わっていないファイルは読み込まない。
  記録は `scan-cache.txt`。プラグインを更新したのに反映されないときは「全部スキャンし直す」ボタンで、すべて読み込み直す。
- `ignore-list.txt` は手で編集してもよい(1 行 1 パス、`#` で始まる行はコメント)。画面には数秒で反映される。
- `MadoiTotemPoleScanner.exe` が無い場合は OBS 内でスキャンする。その場合も「スキャン中」の印を残すので、OBS ごと落ちたら次回起動時にそのプラグインが無視リストに入る。

VST3(64bit)専用。ほかの形式と 32bit のプラグインには対応しない。

ファイルの場所(すべて `%APPDATA%\obs-studio\plugin_config\MadoiTotemPole\`):

| ファイル | 内容 |
|---|---|
| `known-plugins.xml` | スキャン済みのプラグイン一覧 |
| `ignore-list.txt` | 無視リスト |
| `scan-cache.txt` | 差分スキャンの記録(消すと、次のスキャンは更新時刻だけで判断する) |
| `scan.log` / `scan.old.log` | スキャンのログ(1MB を超えたら old に回す) |

### サイドチェーン(別のソースの音をキーにする)

フィルタのプロパティの「サイドチェーン(キー)のソース」で、音声を持つ別のソースを選ぶ(「なし」で無効)。

- 選んだソースの音(そのソースのフィルタ後)を、サイドチェーン入力を持つプラグインの 2 本目の入力に渡す。
  例: BGM のソースにこのフィルタを付けて MadoiGate(動作 = ダッキング、キー = 外部)を入れ、サイドチェーンにマイクを選ぶ
  → しゃべっている間だけ BGM が下がる
- サイドチェーン入力を持たないプラグインには影響しない。チェーン表示では、使っているプラグインに「[サイドチェーン]」と付く
- 選んだソースがまだ無い(後から作る、名前を変えた)ときは 2 秒ごとに探し直す。ソースの名前を変えたら選び直す
- 選んだソースがミュートのときは無音が渡る
- OBS がソースを処理する順番によっては、キーが 1 回分(約 21ms)遅れることがある。ゲート・ダッキングでは問題にならない

### 出力タイミング(2 ラインの同期)

カラオケ配信などで、伴奏とマイクのように 2 つのソースのタイミングがずれるときに使う。
フィルタのプロパティの「出力タイミング(2 ラインの同期)」にまとまっている。

- **出力ディレイ**(0〜2000ms、0.5ms 刻み): チェーンの最後で、このソースの音を遅らせる。
  配信・録画・モニタリングのすべてに効く。値を変えたときは 20ms のクロスフェードで切り替える
- **同期グループ名**: 同じ名前を付けたチェーン同士で、プラグインのレイテンシ(リミッターの先読みなど)の差を自動で埋める。
  一番レイテンシの大きいチェーンに合わせて、ほかのチェーンに差の分のディレイを足す。
  プラグインがパラメータでレイテンシを変えても追従する(上限 1000ms)。手動の出力ディレイとは別に足される
- **ズレの測定**: 「ズレを測る相手のソース」を選んで「ズレを測定(8 秒)」を押すと、
  このソースと相手のソースの音(どちらもフィルタ後)を 8 秒録って突き合わせ、どちらが何 ms 遅れているかを表示する。
  「測定結果を適用」で出力ディレイに反映する。「測定結果を自動で適用する」をオンにすると、信頼度 30% 以上のときは測定後すぐ反映する
  - 早い方を遅らせる。相手のソースにも MadoiTotemPole があれば、足すディレイが最小になるように両方を書き換える
    (例: 相手に 30ms 入っていて、自分が 10ms 早いなら、相手を 20ms に減らす)
  - 相手を遅らせる必要があるのに、相手にこのフィルタが無いときは、その旨を表示する

測定のしかた(例: 伴奏ソースとマイクソース):

1. 伴奏ソースのフィルタで、相手にマイクのソースを選ぶ(マイク側に付けて伴奏を選んでもよい)
2. 伴奏を流し、ヘッドホンをマイクに近づける(またはスピーカーから流す)。伴奏がマイクにも入る状態にする
3. 「ズレを測定」を押して 8 秒待つ。終わると結果と信頼度がプロパティ画面に出る
4. 結果を見て「測定結果を適用」。最後は録画して耳で確かめる

- 伴奏は OBS に入れる前の段階(プレイヤーやオーディオインターフェース)でモニタリングする前提。
  OBS のモニタリングで伴奏を聞いていると、伴奏を遅らせたぶん歌も遅れるので、ズレは縮まらない
- 立ち上がり(音の頭)の位置で突き合わせるので、手拍子や打楽器のはっきりした曲だと信頼度が上がる
- 探す範囲は ±1000ms。測定中も音はそのまま流れる(配信には影響しない)
- OBS のミックスと同じく「タイムスタンプ + 同期オフセット」の時刻で揃えてから比べる。
  メディアソースなど時刻の基準が違うソースでは、音が届いた時刻で代用する(誤差が数 ms〜十数 ms 出ることがある。結果にその旨が出る)
- 常時の自動追従はしていない。歌っている間はマイクに伴奏が入らないので測れず、ディレイが勝手に動くと音が揺れるため

## 4. 構成

```
src\obs\    libobs のヘッダだけを使う部分(モジュールの入口、フィルタのコールバック)
            OutputSync.h は libobs にも JUCE にも依存しない(出力ディレイとズレの解析)
src\host\   JUCE のヘッダだけを使う部分(VST3 ホスト、UI、スキャンの安全装置 ScanGuard)
src\scanner\ MadoiTotemPoleScanner.exe(スキャン用の子プロセス)
            両者の境界は HostApi.h(どちらのヘッダにも依存しない)
shim\       obsconfig.h(OBS のビルド時に生成されるヘッダの代わり)
juce_static JUCE モジュールの静的ライブラリ(ソースはワイルドカードで JUCE_DIR から拾う)
tools\      obs.lib の生成、ビルド後のコピー
```

スレッドについて:

- JUCE のメッセージスレッドは OBS の UI(Qt)スレッドと同じ。Qt のイベントループが Win32 メッセージを配送するので、JUCE のウィンドウもそのまま動く。
- `filter_audio`(音声スレッド)はロックを TryLock で取る。UI でチェーンを編集している最中のごく短い間だけ、素通し(無加工)になる。
- OBS はフィルタの破棄を別スレッドで行うことがあるため、VST3 の破棄はメッセージスレッドに回している。

## 5. 制限・注意

- スキャンは別プロセスだが、チェーンに入れたプラグインの実行は OBS のプロセス内。実行中にプラグインが落ちると OBS も落ちる。
- 先読みするプラグイン(リミッター等)のレイテンシ分は、そのソースの中では補正しない(OBS には遅延補正の仕組みが無い)。ほかのソースと揃えるには、同期グループか出力ディレイを使う(「出力タイミング」の節)。
- プラグインのパラメータは、エディタを閉じたとき・チェーン変更時・シーンコレクション保存時に保存される。
- JUCE 9 より前(`juce_audio_processors_headless` が無いバージョン)には対応していない。

## 6. ライセンス

[GNU AGPL v3.0](LICENSE)(Copyright (c) 2026 Madoi Mihoshi)。JUCE(AGPLv3)と libobs(GPLv2 以降)を使っているため。
使っているソフトウェアの一覧は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

出力タイミングのズレは、2 つの音の包絡線の立ち上がりどうしの相互相関で求める(一般的な手法に基づく独自実装)。

## 7. 商標

OBS Studio は OBS Project の商標、VST は Steinberg Media Technologies GmbH の商標です。本製品は各社・各団体と提携・承認関係にありません。
