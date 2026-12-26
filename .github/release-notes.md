OBS Studio のマイクや BGM に、VST3 プラグインを何個でも重ねてかけられる、無料の音声フィルタです。最初の公開版です。

改造や再配布は、ライセンスの範囲で自由に行っていただけます。個別のご要望への対応とサポートは行っておりません。お困りのときは、README やソースコードを AI アシスタントに読み込ませてご相談ください。

**入れ方**

1. 下の `MadoiTotemPole-0.1.2-setup.exe` をダウンロードします
2. OBS を閉じて実行します。途中の画面は「通常版」のまま進めてください
3. OBS を起動し、マイクの「フィルタ」→「+」→「MadoiTotemPole」を選びます

続きは [README の「はじめかた」](https://github.com/beautyplanets/madoi-totempole#はじめかた)にあります。エフェクト本体は付いていません。お持ちでなければ、無料の [MadoiVoice](https://github.com/beautyplanets/madoi-voice) をどうぞ。

**できること**

- プラグインを上から順に重ねる。順番の入れ替えも、1 つずつの一時オフもできる
- 歌枠用、雑談用のようにプリセットを 8 つまで覚えて、番号のボタンで切り替える。名前を付けて、ファイルに書き出すこともできる
- しゃべっている間だけ BGM を下げる、歌と伴奏のズレを直す

**確認すること**

- 必要なもの: Windows 10 / 11(64bit)、OBS Studio 33.0 以降
- 「Windows によって PC が保護されました」と出たら、「詳細情報」→「実行」で進めます。署名をしていないソフトに出る警告です。ファイルは `SHA256SUMS.txt` で確かめられます
- ライセンス: AGPL-3.0

> First public release. An OBS Studio audio filter that hosts a chain of 64-bit VST3 plug-ins, with up to 8 switchable setups. Windows x64, OBS Studio 33.0 or later.
