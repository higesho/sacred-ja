# セイクリッド シリーズ 日本語化プロジェクト

セイクリッド（Sacred）シリーズを日本語で遊べるようにする、非公式のファンメイド日本語化プロジェクトです。
Steam で販売されている版を対象にしています。
開発元・販売元とは関係ありません。

- サイト（作品の紹介・入れ方）: https://higesho.github.io/sacred-ja/
- ダウンロード: [リリース](https://github.com/higesho/sacred-ja/releases)

## 作品一覧

| 作品 | 状態 | ダウンロード |
|---|---|---|
| セイクリッド ゴールド（Sacred Gold） | 公開中 | [SacredGold_JP.zip](https://github.com/higesho/sacred-ja/releases/tag/gold-v1.0) |

入れ方と外し方は、サイトの各作品のページをご覧ください。
どのパッチも、ゲームのファイルを書き換えません。配布物には原作のプログラムやデータは入っていません。

## ソース

`src/gold/`（セイクリッド ゴールド）は、日本語化 DLL（`winmm.dll`）のソースです。Visual Studio 2022 の `build.bat` でビルドします。

## ご意見・誤訳の報告

誤訳や不自然な訳に気づいたら、Issues で教えてください。

## クレジット・権利

- Sacred の権利は THQ Nordic にあります。ゲームの画像・文章の権利は原作の権利者にあります。
- 文字の表示には Noto Serif JP と Corporate Yawamin（どちらも SIL Open Font License 1.1）を元にしたフォントを使っています。
