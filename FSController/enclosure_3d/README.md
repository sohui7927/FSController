# 筐体の3Dプリント部品(OpenSCAD)

SK-13ケースに組み込む3Dプリント部品のソース。**寸法の根拠と決定事項は
[../enclosure_design.md](../enclosure_design.md) が正**で、ここにあるのは
それを形状にしたものだけ。

## ツール

**OpenSCAD 2021.01**(`D:\ProgramFiles\OpenSCAD`)。テキストベースでgitの差分が
追え、CLIでSTL出力とレンダまで回せるため採用した。スライサは Cura 5.4.0、
材料はPLA(FDM)。

**STEPは読めない**(OpenSCADはSTL/DXF/SVGのみ)。エンコーダ等の実物形状を
突き合わせる必要が出たら、STEPのB-repから寸法を読み出して手で反映する
(前例は enclosure_design.md 6節の「出典と確認方法」)。

## ビルド

```
openscad.com -o out.stl part.scad          # STL出力
openscad.com -o out.png --imgsize=800,600 --autocenter --viewall part.scad
```

**Windowsでは `openscad.exe` ではなく `openscad.com` を使う。**
`.exe` はコンソールに繋がらないので、警告もエラーも見えない。

**STL出力時のログの `Simple: yes` を必ず確認すること。** `no` なら多様体でない
(自己交差・ゼロ厚など)形状が出ており、スライスできない。

## 規約

| | |
|---|---|
| 単位 | **mm**(OpenSCADは無次元だが全て mm として扱う) |
| 座標 | **各パーツはローカル座標で作る。** 原点は部品自身の基準点、+Zは印刷時の上 |
| 天面上の位置 | **モデルには持たせない。** enclosure_design.md 2節・8節の表が正 |
| 共通の寸法 | `params.scad` に集約し、各パーツから `include` する |
| 曲面の分割 | ねじ穴など嵌合に効く円は `$fn` を明示する(既定値に頼らない) |

**STL・PNG等の生成物は追跡しない**(`../.gitignore` で除外)。ソースから
再生成できるため。
