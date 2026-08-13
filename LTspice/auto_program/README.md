# LTspice検証: 自動書き込み回路 (DTR/RTS → EN/IO0)

対象回路の仕様は [circuit_design.md](../../FSController/circuit_design.md) 「自動書き込み回路」、
設計の根拠と過去の訂正経緯は
[circuit_design_notes/auto_program.md](../../FSController/circuit_design_notes/auto_program.md) を参照。

ネットリスト: [auto_program.cir](auto_program.cir)

```
"D:\ProgramFiles\ADI\LTspice\LTspice.exe" -b auto_program.cir
```
で実行すると `auto_program.log` に `.meas` の結果が出る。

## 検証の目的

この回路は設計中に2回も誤りが出た(DTR/RTSとEN/IO0の対応、抵抗をベースのみに
入れるかエミッタ経路と共用するか)ため、手計算だけでなく波形で確かめたかった。
確認したのは以下の3点。

1. リセット中、ENがESP32のリセット判定電圧 `VIL_nRST` = 0.6V を確実に下回るか。
2. **ENがLow→Highに戻る瞬間にIO0がLowになっているか**(これが成立しないと
   ダウンロードモードに入らない)。
3. エミッタ電流でDTR/RTSの電位が持ち上がらないか(USB-UARTの出力段の負担)。

## モデル化した内容

- NPNは汎用小信号モデル(BF=300)。手持ちの2SC1815-GRのhFEランク(200〜400)の中央付近。
- IO0のプルアップはESP32の内部プルアップのみ(データシート Table 6 の `RPU` = 45kΩ typ)。
- DTR/RTSの駆動源に50Ωの出力抵抗を入れ、エミッタ電流による電位変動を見えるようにした。
- 入力波形はesptoolの `ClassicReset` を**物理電圧に読み替えたもの**。
  実装の本体は esp-pylib の
  [`esp_pylib/serial_reset.py`](https://github.com/espressif/esp-pylib/blob/master/esp_pylib/serial_reset.py)
  にある `classic_bootloader_reset()` で、同ファイルに `PIN_LOW = True` /
  `PIN_HIGH = False` と極性が明示されている(`setDTR(True)` はピンを物理LOWにする)。

## ★ 主要な発見: setDTR() と setRTS() の間隔にシビアな上限がある

esptoolのリセットシーケンスは `setDTR()` と `setRTS()` を**別々に**呼ぶ
(`esp_pylib/serial_reset.py` の `classic_bootloader_reset()`)。

```python
set_dtr(port, PIN_LOW)   # IO0=LOW   ← ここで DTR が物理LOWになる
set_rts(port, PIN_HIGH)  # EN=HIGH   ← ここで RTS が物理HIGHになる
```

同関数のdocstringにも "``DTR`` and ``RTS`` are written one at a time
(no atomic transition) ... can briefly glitch through invalid (DTR, RTS) pairs"
と、この過渡状態の存在が明記されている。

この2行の**間**には、DTR=LOW かつ RTS=LOW という状態が一瞬存在する。真理値表の
「0 0 → EN=1, IO0=1」の行であり、**両方のトランジスタがOFFになってENが立ち上がり
始めるのに、IO0はまだHighのまま**という状態になる。

各行はそれぞれ独立したUSB制御転送になるため、実機では2行の間に1フレーム
(約1ms)程度の時間差が空く。この時間差(`TGAP`)が長すぎると、IO0がLowになる前に
ENがしきい値 `VIH`(0.75×VDD = 2.475V)を超えてしまい、**ダウンロードモードではなく
通常起動してしまう**。

`TGAP` をスイープした結果(`v_io0_at_boot` = ENがVIHを上抜ける瞬間のIO0電圧。
`VIL` = 0.825V 以下なら成功):

| TGAP | C_EN = 0.1µF (当初の設計値) | C_EN = 1µF (**採用値**) |
|---|---|---|
| 100µs | 0.043V ✅ | 0.043V ✅ |
| 500µs | 0.043V ✅ | 0.043V ✅ |
| 1ms | 0.043V ✅ | 0.043V ✅ |
| 1.3ms | 0.043V ✅ | 0.043V ✅ |
| 1.5ms | **3.3V ❌** | 0.043V ✅ |
| 2ms | **3.3V ❌** | 0.043V ✅ |
| 5ms | **3.3V ❌** | 0.043V ✅ |

ENがVIHに達する時刻(`t_en_vih`)から逆算した許容上限:

| C_EN | 時定数 τ = 10kΩ×C_EN | ENがVIHに達するまで | TGAPの許容上限 |
|---|---|---|---|
| 0.1µF(当初) | 1ms | 1.369ms | **約1.37ms** |
| **1µF(採用)** | 10ms | 13.685ms | 約13.7ms |

理論値 τ·ln(VDD/(VDD−VIH)) = τ·ln(4) = 1.386ms とほぼ一致しており、
モデルの妥当性も確認できた。

### 考察

**0.1µFだと許容上限1.37msに対し、実際の間隔が約1msになり得る。マージンが薄い。**
USB制御転送のタイミングはOS・ドライバ・そのときのUSBバスの混み具合に依存するため、
1msを超えることは十分あり得る。ESP32の自動書き込みが環境によって
不安定になる(`Failed to connect ... Wrong boot mode detected` が出る)という
一般によく知られた症状は、この余裕の無さで説明がつく。

**C_ENを1µFにすると許容上限が約10倍(13.7ms)になり、余裕が大きく改善する。**
副作用はパワーオンリセットの遅延が1ms→10msに延びることだが、実用上の問題は無い。
[auto_program.md](../../FSController/circuit_design_notes/auto_program.md) で参照した
[Qiitaの記事](https://qiita.com/nak435/items/f941d929f24e902447ef)が
「より確実にするなら1〜10µF」と述べているのは、おそらくこの理由。

→ **この検証結果を受けて、C_EN を 0.1µF から 1µF へ変更した**
(circuit_design.md「2. ESP32-SOLO-1 周辺」およびBOMに反映済み)。

**追記: Espressif公式ドキュメントも1µF以上を要求していた。**
esptool公式の[Boot Mode Selection](https://docs.espressif.com/projects/esptool/en/latest/esp32/advanced-topics/boot-mode-selection.html)
に "adding a capacitor between the EN pin and GND (**in the 1uF-10uF range**) is
necessary for the reset circuitry to work reliably" とあり、さらにこのコンデンサを
省略したサードパーティ製ボードでは**特にWindowsでリセットが不安定になる**とも
書かれている。当初案の0.1µFは公式の推奨範囲の下限を下回っており、
このシミュレーションで独立に得た結論と一致した。

## その他の確認結果(いずれも問題無し)

| 測定項目 | 結果 | 判定基準 | 判定 |
|---|---|---|---|
| リセット中のEN電圧 `v_en_reset` | 0.066V | `VIL_nRST` = 0.6V 以下 | ✅ 大きく余裕あり |
| IO0のLowレベル `v_io0_low` | 0.043V | `VIL` = 0.825V 以下 | ✅ 大きく余裕あり |
| エミッタ電流によるRTSの浮き `v_rts_reset` | 0.029V | 数百mV以下なら実用上問題無し | ✅ 無視できる |

`v_rts_reset` = 29mV は、エミッタ電流(ベース電流+コレクタ電流 ≒ 580µA)が
出力抵抗50Ωを流れた分とほぼ一致する。USB-UARTの出力段には全く負担にならない。

差動クロス結線(ベースのみ抵抗、エミッタは相手側の信号線に直結)が
設計どおり機能していることも、これらの数値から確認できた。

## このシミュレーションで見ていないこと

- 実際のUSB制御転送の間隔。上記の`TGAP`はあくまで仮定値であり、実機の値は
  OS・ドライバ依存。**基板完成後に自動書き込みが実際に成功するかの確認は必要**。
- CH9102Fの出力段の実特性(ここでは理想電圧源+50Ωで近似)。
- esptoolの他のリセット方式(`UnixTightReset` など)。本機はWindowsから書き込むため
  `ClassicReset` を前提とした。

## LTspiceの使用上の注意(ハマった点)

`.meas` の `FROM` / `TO` / `TD` に書いた式は、**`.step` のたびには再評価されず1回だけ
評価される**。最初はイベント時刻を `T1 = {T0 + TGAP}` のように `TGAP` に依存させて
書いたところ、測定窓が全ステップで同じ値(最後のTGAPで評価した値)に固定されてしまい、
測定結果が無意味になった。**`.step` する変数に依存しない固定値を `.meas` に書くこと。**
このネットリストでは `TGAP` を `T3`(RTSがHIGHに戻る時刻)だけに効かせ、
他のイベント時刻は固定値にすることで回避している。
