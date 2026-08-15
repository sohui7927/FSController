# KiCad プロジェクト

FSControllerの回路図と基板。回路仕様は [../FSController/circuit_design.md](../FSController/circuit_design.md)
で確定済みで、**本プロジェクトはそれを図面に落としたもの**。仕様とここが食い違ったら
circuit_design.md 側が正。

KiCad 8.0.2 で作成。

## なぜプロジェクトは1つなのか

LTspiceはテーマごとにディレクトリを分けているが、KiCadは**1プロジェクト**にする。

LTspiceの `.cir` は1つ1つが独立した実験なので分割できた。対してKiCadのプロジェクトは
**回路図と基板を1組に束ねる単位**であり、両者はネットリストで結合された「同じ設計の
2つの見え方」である。作る基板は1枚なので、プロジェクトを分けると部品番号(R1, R2...)が
衝突し、ERC/DRCがプロジェクトを跨いだ配線を検証できず、BOMも1つにまとまらない。

テーマ分割は**階層シート**で行う。子シートはそれぞれ独立した `.kicad_sch` ファイルとして
保存されるので、**gitの差分はテーマ単位で読める**。分割して得たかった性質はこれで満たせる。

## 構成

| ファイル | 内容 | circuit_design.md の対応節 |
|---|---|---|
| `FSController.kicad_sch` | ルート。シートの箱と箱の間の結線のみ | ブロック図 |
| `power.kicad_sch` | MCP73831、ロードシェアリング、XC9306、電源SW、バッテリー分圧、充電LED | 1. 電源部 / 5. バッテリー電圧測定 |
| `mcu.kicad_sch` | ESP32-SOLO-1、EN周辺、自動書き込み回路、書き込みヘッダ | 2. ESP32-SOLO-1 周辺 |
| `inputs.kicad_sch` | エンコーダ×4 + RCフィルタ、ボタン×6、スライドVR×2 | 3. 入力部 |
| `lcd.kicad_sch` | AE-AQM1248 | 4. LCD |
| `FSController.kicad_pcb` | 基板(レイアウト着手時に作成) | — |
| `FSController.kicad_sym` | 自作シンボル | — |
| `FSController.pretty/` | 自作フットプリント | — |
| `sym-lib-table` / `fp-lib-table` | 上記2つをプロジェクト内ライブラリとして登録する表 | — |

シート間の接続は、子シート側の**階層ラベル**と親シート側の**シートピン**を対応させる。
`GND` や `+3V3` のように全体に現れるネットは**電源シンボル**を使う(階層をまたいで
自動的に同じネットになる)。

## 作業の順序

**シンボルは回路図に、フットプリントは基板に必要**という依存関係になっている。
この2つは別物で、回路図を描くのにフットプリントは要らない。

1. **自作シンボルの作成** — 標準ライブラリに無いモジュール類のみ
2. **回路図キャプチャ**(4シート)
3. **ERC + ネットリスト照合** ← 最大の検査。フットプリントが無くても実行できる
4. **自作フットプリントの作成** — データシートの寸法から起こす
5. フットプリント割り当て
6. Update PCB from Schematic
7. レイアウト + DRC
8. 製造用出力

フットプリントを後回しにしているのは、**設計ミスを最も多く捕まえられる3.を、
退屈な4.を挟まずに先に回すため**。回路図を描く過程で部品やピンの漏れが見つかると、
必要なフットプリントの種類自体が変わることもある。

## コマンドラインでの検査

`kicad-cli` はPATHに入っていないのでフルパスで呼ぶ。

```powershell
$cli="C:\Program Files\KiCad\8.0\bin\kicad-cli.exe"
# 電気的規則検査
& $cli sch erc --output erc.rpt FSController.kicad_sch
# ネットリスト書き出し(circuit_design.md のネットリスト表との照合用)
& $cli sch export netlist --output netlist.net FSController.kicad_sch
# デザインルール検査(基板作成後)
& $cli pcb drc --output drc.rpt FSController.kicad_pcb
```

**ネットリストの照合が最も価値が高い。** circuit_design.md に確定したネットリストが
あるので、書き出した `.net` と突き合わせれば配線ミスを機械的に検出できる。
出力は `.gitignore` で除外してある。

## 標準ライブラリの棚卸し

KiCad 8.0.2 の標準ライブラリを実際に検索した結果。当初は「本機の部品はほとんど
該当しない」と見込んでいたが、**自作が必要なのは5点だけ**だった。

### そのまま使えるもの

| 部品 | シンボル | フットプリント |
|---|---|---|
| MCP73831 | `Battery_Management:MCP73831-2-OT` | `Package_TO_SOT_SMD:SOT-23-5` |
| 2SC1815 | `Transistor_BJT:2SC1815` | `Package_TO_SOT_THT:TO-92_Inline` 他 |
| SSM3J332R | 汎用 `Device:Q_PMOS_GDS` | `Package_TO_SOT_SMD:SOT-23` ※1 |
| SBM245L | 汎用 `Device:D_Schottky` | `Diode_THT:D_DO-41_SOD81_*` |
| EC12E2420801 | 汎用 `Device:RotaryEncoder` | `Rotary_Encoder:RotaryEncoder_Alps_EC12E_Vertical_H20mm` ※1 |
| COSLAND DTS-6 | 汎用 `Switch:SW_Push` | `Button_Switch_THT:SW_PUSH_6mm` ※1 |
| 充電ステータスLED | 汎用 `Device:LED` | `LED_THT:LED_D5.0mm` |
| ESP32-SOLO-1 | `RF_Module:ESP32-WROOM-32` ※2 | `RF_Module:ESP32-WROOM-32` |
| 抵抗・コンデンサ・ピンヘッダ | 汎用 | 手持ち品の実寸に合わせて選ぶ |

**※1 パッド寸法・ピッチの照合が必要。** 型番が完全一致しているわけではないので、
`../Hardware_Datasheets/` のデータシートと突き合わせてから使うこと。特にSSM3J332Rの
パッケージは東芝呼称の「SOT-23F」で、標準のSOT-23と同一とは限らない。

**※2 ESP32-SOLO-1のPIN27/28に注意。** データシートは図1(IO16/IO17)と表2(NC1/NC2)で
矛盾しており、**実測の結果、図1が正しい**。WROOM-32のシンボルを流用する際、この2ピンが
どう定義されているかを必ず確認すること。詳細は
[../FSController/circuit_design.md](../FSController/circuit_design.md)「PIN27 / PIN28」を参照。

### 自作が必要なもの

いずれも秋月の完成品モジュールか国内向け部品。寸法は `../Hardware_Datasheets/` にある。

| 部品 | 備考 |
|---|---|
| AE-XC9306-3V3 | 8.5×7.6mm、端面スルーホール |
| AE-AQM1248 | 変換基板付きLCD |
| AE-CH9102F-TYPEC-BO | 標準にあるのは素の `Interface_USB:CH9102F`(QFN)で、モジュールではない |
| SL4515N-B100K | ストローク45mm。シンボルは `Device:R_Potentiometer` で代用可、フットプリントは自作 |
| COSLAND 1MS1 | トグルSW。シンボルは `Switch:SW_SPDT` で代用可、フットプリントは自作 |

### ★ MCP73831 は型番で充電電圧が変わる

**KiCadは `-2` / `-3` / `-4` / `-5` の4種すべてのシンボルを持っている。**
このサフィックスは充電の定電圧値そのもの(データシート p.4 Regulated Output Voltage)。

| 型番 | VREG | 1S LiPoへの適合 |
|---|---|---|
| **MCP73831-2** | **4.20V** (4.168〜4.232) | **これを選ぶこと** |
| MCP73831-3 | 4.35V | 過充電になる |
| MCP73831-4 | 4.40V | 過充電になる |
| MCP73831-5 | 4.50V | 過充電になる |

誤って `-3` 以降を選んでも警告は出ず、**毎回の充電でセルの保護回路を作動させることに
なる**。circuit_design.md の安全要件が「保護回路は最終防衛線であり、通常運用で作動させる
べきではない」としている状態そのものなので、シンボル配置時に必ず確認すること。
