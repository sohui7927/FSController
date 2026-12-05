# TODO

未着手・保留中の作業。完了したら該当項目を削除する。
設計の詳細は [FSController/design_document.md](FSController/design_document.md) を参照。

## ハードウェア設計(着手中)

### 進め方
テキスト形式のファイルはgitで差分が追え、Claudeがレビュー・生成できるため、
できるだけテキストベースの形式で設計を進める。

1. **回路仕様をテキストで固める** — 完了。
   [FSController/circuit_design.md](FSController/circuit_design.md) に部品表(BOM)と
   ネットリストがある。基板が出来てから実測で詰める項目は 5. へ移した。
2. **回路をLTspiceで検証** — 完了。結果と考察は [LTspice/](LTspice/) 配下の各READMEを参照。
   再開する場合の方針は CLAUDE.md「ハードウェア設計ドキュメント」のLTspiceの項へ。
3. **回路図・基板はKiCadで作成** — 完了。**基板は発注済み**(2026-08-29)。
   100 × 76mm・2層、階層シート3枚、65部品、65ネット、ERC/DRCとも0違反。
   構成・規約・`kicad-cli` での検査方法、DRC除外7件の理由、自作フットプリントの
   寸法の根拠、`Q_PMOS_GDS` のピン番号取り違え(**ERCもDRCも通ってしまう種類の誤り**)の
   見分け方は [KiCad/README.md](KiCad/README.md)。
   発注したデータそのものと、出力後に確認した項目は
   [KiCad/fab/README.md](KiCad/fab/README.md)。
   発注前の照合表は [KiCad/preorder_check.md](KiCad/preorder_check.md) と
   [KiCad/preorder_pinmap.md](KiCad/preorder_pinmap.md) に残してある
   (現物で見る項目だったコネクタとケーブルの向きは、組立までの動作確認で済んだ)。
4. **筐体の3D CAD** — 完了。
   筐体(SK-13)・天面レイアウト・操作子の実装方式は確定済み
   ([FSController/enclosure_design.md](FSController/enclosure_design.md))。
   **ツールは決定済み** — 3Dパーツは **FreeCAD 1.1**、2Dの加工図と穴の一覧は
   `FSController/tools/` のスクリプトで座標から生成する。規約は
   [FSController/enclosure_3d/README.md](FSController/enclosure_3d/README.md)。
   **1:1の印刷型紙は作らない。** 座標を5mmの倍数に揃えてあるので直接測って
   罫書けるほうが早く、印刷の縮尺ずれという事故要因も持ち込まずに済む
   (5mmの倍数でないのはスライドVRの取付穴とスロットの端、電源SWの回り止めの小穴だけ。
   タクトSWの6穴は実装後の基板を型紙にして写し取る)。
5. **ファームウェアの仕上げと、組立・立ち上げ** ← いまここ

   **5-1. ファームウェアの仕上げ** — 完了。バンク切り替えの実装で残項目は無くなった。
   スライドVRの移動平均の窓は実機の構成でしか判断できないので 5-4 へ移してある。

   **5-2. 天面の加工と配線 / 5-3. 組立** — 完了。全ケーブルを挿して蓋が閉まる(2026-11-29)。

   **5-4. 通電後の確認・校正**

   結果は [KiCad/bringup_log.md](KiCad/bringup_log.md) に書く(初回通電と書き込みの結果もここにある)。

   > **★ 起動ログを見るときは `J_ENC12`(J4)を抜くこと。**
   > IO15(ENC2_B)はストラッピングピンで、エンコーダのB相は静止位置での出力が
   > 規定されていない。Lowだと**ROMブートローダの起動ログが出なくなる**。
   > J4を抜けばIO15が3.3Vに確定する(circuit_design.md の★参照)。

   - [ ] **放電カーブの終わり(3430mV以下)を記録する** — `battery_curve` は実測で決めたが、
         記録が3430mVで途切れたので、10%と5%の点は仮定と外挿による
         ([firmware_design_notes/battery_discharge.md](FSController/firmware_design_notes/battery_discharge.md) 3節・7節)。
         次に電池を使い切るとき `uv run FSController/tools/battery_log.py <出力.csv>` で記録する
         (**Windows Updateを一時停止しておく**)
   - [ ] **過放電保護の確認** — `FSController/main/battery_monitor.c` の
         `BATTERY_PROTECTION_ACTION_ENABLED` は、放電カーブを無人で記録するため1にした。
         3200mVで実際に止まること(LCDの最終メッセージ)と、しきい値が妥当なことは確認済み
         (battery_discharge.md 5節)。**有効のまま残す前に**、以下を確認する:
         - 送信時のサグが max-of-3 のサンプリングで除去できているか
         - ディープスリープ時の実測電流(1〜4mA想定、エンコーダのプルアップ次第)
         - **放電カーブの実測はUSBを抜いた電池のみの状態で行うこと**
           (USB接続中は電池ではなく `SYS_SW` ≒ 4.7V を読むため。
           ファームウェアはこれを検出して保護を一時停止する実装済み)
   - [ ] **R_PROG(充電電流設定抵抗)の最終値の見直し** — 暫定6.8kΩ(約150mA)。
         PTCヒューズ経由の実測電流・筐体内温度を確認して調整する。
         RV1(GF063P)で5.1k〜15.1kΩ(66〜196mA)の範囲に収まる
   - [ ] **RV1の回転方向を確認する** — 時計回りで充電電流が増えるか減るか。
         図面からは断定できていない(preorder_check.md ※4)。確認したら運用メモに書く
   - [ ] **スライドVRの両端にデッドゾーンを付ける** — 端で0と255が出るのは最初だけ。
         `read_slides()` が観測した最小・最大で範囲を広げるので、ノイズの外れ値が端になり、
         以後は端に寄せても届かない(KiCad/bringup_log.md)。範囲の数%を両端で張り付け、
         変換はホストテストできる関数に切り出す
   - [ ] **スライドVRの移動平均の窓を見直す** — `inputs.c` の `RAW_HISTORY_SIZE 4` で、
         20ms周期なので窓は80ms。**追従が鈍いかノイズが乗るようなら数値を変える。**
         ハードウェア側にもワイパーのフィルタ(C15/C16)が入るので、実機の構成で見るのが正しい。
         試作機で先に見ることはしなかった。ブレッドボードに分圧抵抗を組んで
         スライドVRへワニ口で配線する必要があり、得られる情報に手間とショートのリスクが
         見合わないため


## その他

- [ ] **ログの文字列を半角英数記号に統一する** — `battery_monitor.c` に6箇所、
      `inputs.c` に1箇所、日本語を含むログが残っている
      (`ESP_LOGE(TAG, "…のため実際には停止しない")` など)。
      端末やログ収集の環境によっては文字化けするため。**コメントは日本語のままでよい。**

- [ ] **ワイヤプロトコルの二重管理** — `SendDataID` と各構造体レイアウトが
      PC側 `RequestSimVar.cpp` とESP32側 `display_sim_data.c` に独立して手書きされている。
      フィールド追加時に両方を手動同期する必要があり、事故りやすい。共通ヘッダ化を検討する。
