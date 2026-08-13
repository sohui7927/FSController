# TODO

未着手・保留中の作業。完了したら該当項目を削除する。
設計の詳細は [FSController/design_document.md](FSController/design_document.md) を参照。

## ハードウェア設計(着手中)

### 進め方
テキスト形式のファイルはgitで差分が追え、Claudeがレビュー・生成できるため、
できるだけテキストベースの形式で設計を進める。

1. **回路仕様をテキストで固める** (主要部は完了。残りは実測・筐体設計待ちのため保留)
   [FSController/circuit_design.md](FSController/circuit_design.md) に部品表(BOM)とネットリストを書く。
   ピン配置は design_document.md で確定済みなので、そこから機械的に導ける。
   この段階が最も設計ミスを潰せるので、時間をかけてよい。
   電源部・LCD・バッテリー分圧・ロードシェアリング・自動書き込み回路・入力部の部品選定は
   確定済み。残る未決定事項はいずれも今すぐ決められないもの:
   - [ ] LiPoセルの容量・型番(筐体サイズ次第。調達先はAmazon.co.jpの想定で調査済み、
         詳細はFSController/circuit_design_notes/battery_source.md参照)
   - [ ] R_PROG(充電電流設定抵抗)の最終値の見直し — 暫定6.8kΩ(約150mA)、
         基板完成後にPTCヒューズ経由の実測電流・筐体内温度を確認して調整する
   - [ ] 自動書き込み回路: USB非接続(電池単体動作)時にEN/IO0が正常にHighへ復帰し
         起動することを基板完成後に確認する(原理上は問題ないはずだが未検証。
         詳細は circuit_design_notes/auto_program.md 参照)
2. **回路をLTspiceで検証** — **完了**
   - [x] **自動書き込み回路**(Q_EN/Q_IO0の差動クロス結線)
         → 動作は設計どおり。ただし**EN側コンデンサ0.1µFではマージン不足**と判明し
         **1µFへ変更**した(Espressif公式も1〜10µFを要求していることを後から確認)。
         [LTspice/auto_program/README.md](LTspice/auto_program/README.md)
   - [x] **ロードシェアリング回路**(Q1 + D1 + RPULL)
         → 動作は設計どおりで、配線の向き(ソース=SYS側)が正しいことも確認。
         USB取り外し後のQ1のON遅延を短縮するため**RPULLを100kΩ→10kΩへ変更**。
         検証の過程で**MCP73831の必須バイパスコンデンサがBOMから漏れていた**ことも発見。
         [LTspice/load_sharing/README.md](LTspice/load_sharing/README.md)

   検証しなかった対象: XC9306モジュール内部の動作(完成品モジュールでSPICEモデルが
   無く、データシートの仕様を信頼する方針)、バッテリー分圧・スライドボリューム分圧
   (単純な抵抗分圧で手計算がそのまま正確)。

   今後この工程を再開する場合の方針は CLAUDE.md「ハードウェア設計ドキュメント」の
   LTspice の項を参照(`.cir` 主体、テーマごとにディレクトリ分割)。
   ハマった点として、**`.meas` の `FROM`/`TO`/`TD` に書いた式は `.step` のたびには
   再評価されない**(auto_program/README.md 末尾)、**`.include` のパスに日本語が
   あるとLTspiceが開けない**(load_sharing/ にモデルをコピーして回避)の2点がある。
3. **回路図・基板はKiCadで作成**
   `.kicad_sch`/`.kicad_pcb` はS式のテキスト形式で、git差分が追えてClaudeもレビューできる。
   Fusion Electronicsを使う場合はEAGLE形式(XML)でエクスポートすればレビュー可能。
   → **この工程に入る前に、先に「過放電防止の実装」(後述)を片付ける方針。**
4. **筐体の3D CAD**
   ツールは着手時に決める(Fusion / OpenSCAD など)。バイナリ形式(.f3d等)は中身を読めないため、
   Claudeが関与するならFusionのPython APIスクリプトかOpenSCADになる。

- [ ] **書き込み・ログ用の口をどうするか決める** — 基板実装後にUSBシリアルが繋がらなくなると、
      ファームウェアの更新もログ確認もできなくなる。以下のいずれかを設計段階で決めること。
      - (推奨) 書き込み用ヘッダ/テストパッドを基板に残す。必要なのは TXD0(IO1), RXD0(IO3),
        EN, IO0, GND, 3V3 の6本。コストはピンヘッダ1個で、後述のOTA実装より遥かに安い。
      - Wi-Fi経由のOTA/設定用HTTPサーバを実装する。ESP-IDFの esp_http_server / esp_https_ota を使う。
        ただしESP32-SOLO-1はシングルコアでRAMも限られるため、BLEとWi-Fiの同時稼働は負荷が大きい。
        「設定モードではBLEを止めてWi-Fi APとして起動する」といった排他運用が現実的。
        →この方式を採る場合は独立したタスクとして起票し直すこと。
- [ ] **CAD設計(筐体)** — 部品確定後。

## バッテリー残量測定(ファームウェアは実装済み、ハードウェア待ち)

電源はリチウムポリマー1セルに決定(経緯は circuit_design.md 参照)。
分圧回路(R1=10kΩ, R2=10kΩ, 100nFコンデンサ、分圧比1/2)を実装するまで、
IO32はフローティングのため読み取り値は無意味。BLE上も無意味な残量が見える。

- [ ] **分圧回路の実装** — 電源スイッチの後段に入れること(理由は design_document.md 参照)。
- [ ] **1点校正(忘れやすいので注意)** — 抵抗が5%品のため、無校正だと残量表示で最大±18%ずれる。
      分圧回路を実装したら必ず実施すること。
      1. 電池を繋いだ状態で、起動ログの `battery: ____ mV` を読む。
      2. 同時にテスターで実際の電池電圧を測る。
      3. `FSController/main/inputs.c` の `BATTERY_VOLTAGE_SCALE` を
         `新しい値 = 現在の値 × (テスター実測mV) / (ログのmV)` に更新する。
- [ ] **放電カーブの調整** — `FSController/main/inputs.c` の `battery_curve` は
      一般的な1S LiPoのカーブに基づく暫定値。実使用の負荷をかけた状態で電圧の推移を
      記録し、実測に基づいて調整する。
- [ ] **起動ログの確認** — `ADC calibration: eFuse Vref` と出ることを確認する。
      `default Vref` と出た場合は校正が効いておらず精度が落ちる(本機の個体では
      espefuse.py summary でADC_VREF書き込み済みを確認しているので、通常は出ないはず)。
- [x] **過放電防止の実装** — 実装済み(`FSController/main/battery_monitor.c`)。
      3.5Vで警告(AP表示領域に電圧を常時表示)、3.2VでBLE切断+ディープスリープ。
      設計は design_document.md「過放電の防止」を参照。
      **ただし `BATTERY_PROTECTION_ACTION_ENABLED` は 0 のまま**で、
      実際のシャットダウンは行わない(下記参照)。
- [ ] **過放電保護の有効化** — 分圧回路の実装と1点校正が済んだら、
      `FSController/main/battery_monitor.c` の `BATTERY_PROTECTION_ACTION_ENABLED` を
      1にすること。それまではIO32がフローティングで読み取り値が信用できず、
      誤ってシャットダウンすると開発が止まるため無効にしてある。
      有効化の前に以下も確認する:
      - `battery_curve` の実測調整後、しきい値(3500/3200mV)が妥当か
      - 送信時のサグが max-of-3 のサンプリングで除去できているか
      - ディープスリープ時の実測電流(1〜4mA想定、エンコーダのプルアップ次第)
      - USB接続中は充電中の電圧を見ることになる(分圧はVBAT=充電IC出力に付くため)。
        校正と放電カーブの実測は電池のみで行うこと

## その他

- [ ] **ワイヤプロトコルの二重管理** — `SendDataID` と各構造体レイアウトが
      PC側 `RequestSimVar.cpp` とESP32側 `display_sim_data.c` に独立して手書きされている。
      フィールド追加時に両方を手動同期する必要があり、事故りやすい。共通ヘッダ化を検討する。
