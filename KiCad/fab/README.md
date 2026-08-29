# 製造データ

**発注時にアップロードしたzipをそのまま置く。** 後から不具合を追うとき、
「実際に何を発注したか」が手元にあると効く。
`.gbr` `.drl` は [../.gitignore](../.gitignore) で除外しているので、必ずzipで固めること。

| ファイル | 内容 |
|---|---|
| `FSController_2026-08-29.zip` | 初回。100 × 76mm、2層 |

## 出力の設定

```
kicad-cli pcb export gerbers \
  --layers "F.Cu,B.Cu,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts" \
  --no-protel-ext --subtract-soldermask
kicad-cli pcb export drill \
  --format excellon --drill-origin absolute --excellon-units mm \
  --excellon-separate-th
```

- **ペーストは出していない**(生基板のみ。ステンシルは注文しない)
- `--subtract-soldermask` でシルクをレジスト開口から差し引く(パッドにシルクが乗らない)
- ドリルはPTH/NPTHを分けて出力。原点は絶対座標
- ドリルマップのPDFは zip に含めていない(いつでも再生成できる)

## 出力後に確認したこと

| | 結果 |
|---|---|
| 基板外形 | **100.000 × 76.000 mm** |
| 穴の総数 | PTH 203 = THTパッド145 + ビア58、NPTH 4(取付穴) — 基板と一致 |
| 最小穴径 | **0.30mm** — JLCPCBの標準ビア(0.6/0.3)で追加料金なし。同社の下限と同値なので、下限が0.35mmの業者へ移す場合は要見直し |
| アニュラリング | ビア 0.150 / 0.200mm(下限0.13mm) |
| 外形の閉じ | 4辺が端点を共有して閉ループ |
| U4 | 移動後の y = 67.35 で出力されている |
