# 本体基板の立ち上げ記録

**この基板1枚の実測と確認結果。** 後で問題が起きたときの切り分けに使う。
設計値は設計文書に、実装の手順は [assembly_checklist.md](assembly_checklist.md) にある。
新しい確認をしたら、日付を付けて下へ書き足す。

## 個体の情報

| 項目 | 値 | 出所 |
|---|---|---|
| ESP32-SOLO-1 | チップ v1.0、フラッシュ 4MB(GD) | 起動ログ |
| BLEアドレス | `b4:e6:2d:d7:cb:9f` | 起動ログ |
| ADC校正 | eFuse Vref 書き込み済み | 起動ログ `ADC calibration: eFuse Vref` |
| U4(CH9102F) | 開発機では COM11 | デバイスマネージャ |

## 実装中の確認(2026-11-01〜03)

| 確認 | 結果 |
|---|---|
| U4のジャンパ J1 を3.3Vへ移動 | VIOが3.3V。RxDとTxDの短絡で入力文字が返る |
| 空の基板の電源間の短絡 | なし |
| U2(180°回して付けた) | 抵抗レンジで、パッド3〜CE・パッド1〜TRIMとも期待どおり([u2_mounting.md](u2_mounting.md)) |
| U3のブリッジ・はんだ付け | ルーペと抵抗レンジで確認。問題なし |
| Q2・Q3(長く熱した) | ダイオードレンジで、導通すべき接合が960〜975、逆方向とC-E間は導通なし。2本で揃っている |
| 通電前の `+3.3V` `VUSB` `SYS` `VBAT` とGNDの短絡 | なし |
| RV1 | U1パッド5(PROG)〜GND を6.8kΩに調整 |
| U4の位置 | [usb_connector_position.md](../FSController/enclosure_design_notes/usb_connector_position.md) の「実測」 |

## 初回通電(2026-11-03)

PCのUSBポートから給電した。LiPoは繋いでいない。

| 状態 | 測った場所 | 値 |
|---|---|---|
| J2を開けたまま | `VUSB` | 5.0V |
| | `VBAT`(U1パッド3) | 4.2V |
| J2の1-2番を短絡 | `+3.3V` | 3.3V |

D2(充電LED)は、テスターを当てたときなどにちらついた。セルが無いときの充電ICの動きで、異常ではない。

## 書き込みと起動(2026-11-03)

ファームウェアは `58f7bd6`(ESP-IDF v5.4)。`idf.py -p COM11 flash`。

- **自動書き込みが働いた。** ボタン操作なしで書き込みが始まり、RTSで自動リセットされて起動した
- BLEは起動から約5秒でPCと接続し、暗号化とHIDの subscribe まで進んだ
- エラーログは無し

起動ログの要点:

```text
I (512) Inputs: ADC calibration: eFuse Vref
W (453) spi_flash: Detected size(4096k) larger than the size in the binary image header(2048k). Using the size in the binary image header.
W (902) BatteryMon: over-discharge protection is disabled (BATTERY_PROTECTION_ACTION_ENABLED=0). ...
I (11092) BatteryMon: battery: 4798 mV (100%)
I (11092) BatteryMon: battery voltage 4798 mV: assuming USB is connected, pausing over-discharge protection
```

- `battery: 4798 mV` はUSB給電中の `SYS_SW` を読んだ値(`VUSB` 5.0V − D1の降下)。未校正
- フラッシュの容量の警告は、`sdkconfig` が2MBのままのため。アプリは1MBの領域の59%なので実害は無い
- 過放電保護の無効の警告は、校正前なので意図どおり(TODO.md 5-4)

## LiPoを繋いだ確認(2026-11-07)

セルは EEMB 2000mAh。J1の極性を確かめてから挿した。

| # | 状態 | 結果 |
|---|---|---|
| 1 | セルだけ(USB無し、J2開) | `VBAT` 3.84V、`SYS` 3.84V(Q1がONで電圧降下なし)、D2消灯 |
| 2 | J2を閉じる | **電池だけで起動し、BLEでPCに接続した。** 残量表示64% |
| 3 | USBを挿す | D2点灯(充電中)、BLEは切れない。残量表示100% |
| 4 | USBを抜く | **BLEは切れない**(電池へ途切れずに切り替わる)。D2消灯、残量表示64% |

- 2から、**USB非接続でも自動書き込み回路がEN/IO0を邪魔しない**ことが確かめられた
- 3の100%は、USB接続中に `SYS_SW`(約4.8V)を読むため。ファームウェアの仕様どおり
- 残量表示は未校正の値(TODO.md 5-4)
- U1の温度と充電電流は測っていない

## 操作子を繋いだ確認(2026-11-27)

天面に付けて配線したエンコーダ・スライドVR・電源SWと、タクトSW基板(天面に付ける前)を
J2・J4〜J7に挿し、USB給電で確認した。HIDの入力はブラウザのゲームパッドテスターで見た
(`joy.cpl` ではボタン数が多く見づらいため)。

| 操作子 | 結果 |
|---|---|
| 電源SW | ONで起動、OFFで停止 |
| エンコーダ ×4 | 4個とも回す向きとボタンの対応が揃っている(下記の修正後) |
| スライドVR ×2 | 左が1本目、右が2本目の軸。奥へ押すと増える |
| タクトSW ×6 | すべて反応 |

- **ENC3は左右どちらに回しても右回転として反応した。** 原因はJ5のB相(2番)の圧着不良で、
  圧着し直して直った。A相の立ち下がりでB相のレベルを見て向きを決める実装なので、
  B相が届かないと(プルアップでHighに張り付き)向きが一方に固定される。
  J4とJ5のケーブルを入れ替えても症状がENC3から動かないことで、本体基板ではなく配線側と切り分けた
- **スライドVRは、端で最大・最小が出るのは最初だけ。** 両端の約2mm手前で止まる
  (enclosure_design_notes/slide_vr_mount.md)が、範囲は初期値より外まで届いている。
  以後は、観測した最小・最大にノイズの外れ値が入るため、端に寄せても届かない。
  ファームウェアで両端にデッドゾーンを付けて直す(TODO.md 5-4)
