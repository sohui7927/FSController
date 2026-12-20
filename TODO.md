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
5. **ファームウェアの仕上げと、組立・立ち上げ** — 完了(2026-12-06)。

   **5-1. ファームウェアの仕上げ** — 完了。バンク切り替えの実装で残項目は無くなった。

   **5-2. 天面の加工と配線 / 5-3. 組立** — 完了。全ケーブルを挿して蓋が閉まる(2026-11-29)。

   **5-4. 通電後の確認・校正** — 完了。結果は [KiCad/bringup_log.md](KiCad/bringup_log.md)。

## MSFSとの結合確認(着手中)

C172では、シムデータがLCDに出ることを一通り確認した(2026-12-12)。
エレベータートリムは-10度以下が描けていなかったので、e3edc4bで直した。

- **機体ごとに取れるデータを記録する。** 次節で進める。
- **APモードの表示が更新されないことがある。** AP領域(画面の右側)を描き直すのは
  `LAYOUT_AP_MODE` のときだけだが、1回の書き込みに別の値も入っていると、最後の値の画面だけが
  描かれる(続けて書き込まれたときも、通知が上書きされて同じ)。LCDエミュレータで確認した。
  MSFSに接続した直後は、全部の値がほぼ同時に届くので起きやすい。
- **スライドVRの片方がうまく認識されていない気がする。** 症状の確認から。
- **PCクライアントのReleaseビルドが何もしない。** `RequestSimVar.cpp` で
  `SimConnect_AddToDataDefinition` / `SimConnect_RequestDataOnSimObject` を
  `assert(...)` の中で呼んでいるため(47箇所)、`NDEBUG` で呼び出しごと消える。
  当面はDebugビルドを使う。

## 機体ごとのデータ収集と、ホストでの検証環境(着手中)

今のLCDの表示仕様はC172で取れるデータを前提に作ってあるが、機体によって値の範囲や
変化の仕方が違う(例: エレベータートリムの範囲、A320neoのフラップ角)。
機体ごとのデータを記録し、表示のテストや仕様の見直しの土台にする。
機体ごとに処理を分ける必要が出ても、MSFSも実機も使わずに変更を確かめられるようにする。

**記録はClaudeがSimConnect経由で自動で取る**(PythonからSDKの `SimConnect.dll` を ctypes で呼ぶ)。
MSFSの起動とフリーフライトに入るまでは人が行い、記録中はMSFSに触らない。

1. **全機体の記録と一覧表。** 機体ごとに次を取り、一覧表はスクリプトで生成する。
   - 定数(フラップ段数、トリムの最小・最大、AP・ADF・プロペラの有無、エンジンの種類など)
   - 何も触らない30秒間に各SimVarが「変化あり」で届く回数(地上と飛行中)
   - フラップ・トリムを端から端まで動かしたときの推移(落ち着くまでの時間、刻み)
2. **記録を再生して、PC側からLCDまでをホストでつなぐ。** 記録したSimVarの時系列 →
   `RequestSimVar.cpp` → LCDエミュレータ(`FSController/tools/lcd_emu.h`)→ PNG。
   - `SimConnect.h` は本物を使い、関数の中身だけを偽物にする。`GetTickCount64` と
     `WaitForSingleObject` も差し替え、記録の時刻に合わせて進める。処理は分割しない
     (データ定義の登録と受信ループもテストに入るように)。
   - g++で通すため、`RequestSimVar.hpp` に `<cstdint>` を足し、`static enum` の `static` を取る。
   - 周波数は記録ではMHzなので、クライアントが受け取るBCD32に直す。
   - Releaseビルドが何もしない件(前節)もここで直し、`NDEBUG` 付きでもテストする。
3. **記録を見て、機体ごとの分岐や表示仕様の見直しが要るかを決める。**

検討の経緯は `FSController/firmware_design_notes/` に書く。
