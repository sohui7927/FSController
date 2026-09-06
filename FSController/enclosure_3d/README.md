# 筐体の3Dプリント部品(FreeCAD)

SK-13ケースに組み込む3Dプリント部品のソース。**寸法の根拠と決定事項は
[../enclosure_design.md](../enclosure_design.md) が正**で、ここにあるのは
それを形状にしたものだけ。

## ツール

**FreeCAD 1.1**。スライサは Cura 5.4.0、材料はPLA(FDM)。

**OpenSCADから乗り換えた。** OpenSCADはコードで形を記述する方式で、
「面を選んで押し出す」「モデルを分割する」といった**対話的な操作ができない**。
筐体部品は現物合わせで形をいじる場面が多く、直接操作できるほうが向くと判断した。

**`.FCStd` はバイナリ(中身はZIP)なので、gitの差分は形状を表さない。**
これは受け入れる。代わりに **寸法の正は enclosure_design.md 側に置く**
(この分担は元から)。

## Claudeが中身を見る方法

`.FCStd` は ZIP で、`Document.xml` にフィーチャーツリーとスケッチの寸法・拘束が
数値で入っている。取り出して読める:

```
python -c "import zipfile;print(zipfile.ZipFile('lipo_cradle.FCStd').read('Document.xml').decode('utf-8'))"
```

FreeCADに同梱の **`freecadcmd`**(コンソール版)でヘッドレス実行もできる。
ツリーの出力、寸法の読み書き、STEP/STLの書き出しをスクリプトから行える。

## 規約

| | |
|---|---|
| 単位 | **mm** |
| 座標 | **各パーツはローカル座標で作る。** 原点は部品自身の基準点、+Zは印刷時の上 |
| 天面上の位置 | **モデルには持たせない。** enclosure_design.md 2節・8節の表が正 |
| 主要寸法 | **Spreadsheetに置き、スケッチから参照する。** 数値の直書きを避ける |
| ファイル | 1部品1ファイル。`lipo_cradle.FCStd` のように部品名で |

**Spreadsheetを使う理由は2つ。** 現物合わせで1箇所直せば全体が追従することと、
`Document.xml` を見れば**Claudeが寸法を読める・書ける**こと。

**`.FCStd1`(バックアップ)・STL・STEP等の生成物は追跡しない**
(`../.gitignore` で除外)。ソースから再生成できるため。
