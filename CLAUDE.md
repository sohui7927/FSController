# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## プロジェクト概要

MSFS2024(Microsoft Flight Simulator 2024)向けの自作BLEコントローラー。互いに独立した2つのコードベースが、独自定義のBLE GATTプロトコルで通信することで成り立っている。両者は1つのgitリポジトリ(モノレポ、トップレベルが`main`ブランチ)で管理されている。

1. **[FSController/](FSController/)** — ESP32-SOLO1上で動くファームウェア(ESP-IDF, C言語)。
2. **[SimConnect_FSController/](SimConnect_FSController/)** — Windows上で動くSimConnectクライアント(C++, Visual Studio)。MSFS2024からシムデータを取得し、BLE経由でESP32に送る。

それ以外のトップレベルのディレクトリ(`ESP32_Samples/`, `MSDEV/`, `LTspice/`, `Hardware_Datasheets/`, `spleen/`、および `ReportMap*.h/.hid`, `OutReportMap.h`)は参考資料・サードパーティ素材(`spleen`はビットマップフォント)・回路シミュレーション草稿・HIDレポート記述子の検討スクラッチであり、実際のビルド対象ではない。

## コマンド

### ESP32ファームウェア(FSController/)

ESP-IDF (v5.4を利用中。`IDF_PATH`環境変数の設定と`export.ps1`/`export.bat`の実行が必要)を使用。対象チップは `esp32`(`CONFIG_IDF_TARGET=esp32`、`sdkconfig`参照)。

```bash
idf.py build
idf.py -p COM6 flash
idf.py -p COM6 monitor
idf.py -p COM6 flash monitor
idf.py menuconfig
idf.py fullclean
```

- シリアルポートは開発機では `COM6`([.vscode/settings.json](FSController/.vscode/settings.json)参照)だが、接続環境によって変わる。
- 自動テストは無し。

### PC側SimConnectクライアント(SimConnect_FSController/)

Visual Studio 2022 (PlatformToolset v143) で [SimConnect_FSController.sln](SimConnect_FSController/SimConnect_FSController.sln) を開き、Debug/Release x64でビルドする(または Developer Command Prompt から `msbuild`)。

- ビルドには MSFS 2024 SDK が必要。`SimConnect_FSController.vcxproj` は環境変数 `$(MSFS2024_SDK)`(SDKインストーラーが設定する。末尾`\`付き、例: `D:\MSFS 2024 SDK\`)を使って `SimConnectClient.props` をImportしているため、SDKがインストール済みでこの環境変数が設定されていれば、プロジェクトフォルダの場所によらずビルドできる。
- BLE通信にはWinRT (`winrt::Windows::Devices::Bluetooth::GenericAttributeProfile`) を使用するため、Windows向けのみ。
- 自動テストは無し。

## アーキテクチャ

### ESP32側: 2つの独立したBLE役割の合成([main.c](FSController/main/main.c) / [ble_manager.c](FSController/main/ble_manager.c) で束ねられる)

1. **標準BLE HID Gamepadサービス**([ble_hid.c](FSController/main/ble_hid.c))
   PCがReportキャラクタリスティックをsubscribeすると `hid_task` が起動し、500ms周期でスライドボリューム(ADC、[inputs.c](FSController/main/inputs.c))・4つのロータリーエンコーダ(PCNTで相対差分を計測)・6つのボタン(GPIO)を読み取り、GATT Notifyで送信する。HIDレポート記述子は `main.c` の `gamepad_report_map` に手書きで定義されており、`struct gamepad_report_def` とバイト単位で一致している必要がある(自動生成ではない)。

2. **独自の"sim data"サービス**([ble_sim_data.c](FSController/main/ble_sim_data.c)、UUID `da21bd9b-...`)
   PC→ESP32方向のWRITEのみ。書き込まれたデータは `sim_data_cb`(`interprete_rev_sim_data` in [display_sim_data.c](FSController/main/display_sim_data.c))に渡り、タグ付きバイナリストリームとしてパースされ、SPI接続の128x48モノクロLCD(ST7565系コントローラ、[lcd_manager.c](FSController/main/lcd_manager.c))に独自ビットマップフォント([font.c](FSController/main/font.c))で描画される。描画は差分更新方式で、パース結果からどの画面レイアウト(周波数/プロペラ・ミクスチャ/トリム/フラップ/AP変数/APモード)を再描画するかを判定し、`draw_loop` タスクへ通知する。

3. その他の標準GATTサービス: Device Information([ble_device_info.c](FSController/main/ble_device_info.c))、Battery([ble_battery.c](FSController/main/ble_battery.c))。

ピン配置(LCD, スライドボリューム, ロータリーエンコーダ, ボタン)は各Cファイル冒頭の `#define` コメントと [design_document.md](FSController/design_document.md)(スライドボリュームのADC減衰・分圧設計の日本語メモ)に記載されている。

### PC側: SimConnect → BLE ブリッジ

[RequestSimVar.cpp](SimConnect_FSController/SimConnect_FSController/RequestSimVar.cpp) がSimConnectでMSFS2024に接続し、グループ単位(COM/NAV/ADF周波数、プロペラ/ミクスチャレバー、翼定数、翼変数、オートパイロットモード/変数)でデータ定義を登録して `SIMCONNECT_PERIOD_SIM_FRAME` + `CHANGED`(周波数グループのみ `TAGGED` も併用)でリクエストする。ディスパッチのたびに変化した値だけを共有バッファへタグ付きバイナリ形式で詰め、`sim_var_change_cb`([SimConnect_FSController.cpp](SimConnect_FSController/SimConnect_FSController/SimConnect_FSController.cpp) で `BLECom::write_data` に結線)を呼んでESP32へ書き込む。[BLECom.cpp](SimConnect_FSController/SimConnect_FSController/BLECom.cpp) はハードコードされたBLE MACアドレスとService/Characteristic UUIDでデバイスへ接続する(実機のBLEアドレスや `ble_sim_data.c` 側のUUIDと一致している必要がある)。

### ⚠️ ワイヤプロトコルの結合

`SendDataID` enumとその後続の各構造体レイアウト(いずれも `#pragma pack(1)`)は、PC側 `RequestSimVar.cpp` とESP32側 `display_sim_data.c` の**2箇所に独立して手書き**されている。共有スキーマやコード生成の仕組みは無いため、フィールドを追加・変更する際は両ファイルを手動で同期させる必要がある。

## ハードウェア設計ドキュメント

FSController/ 配下のハードウェア設計ドキュメントは、確定事項と検討過程を分離する方針で管理している。

- [design_document.md](FSController/design_document.md) — ピン配置(確定)。バッテリー電圧測定の設計。
- [circuit_design.md](FSController/circuit_design.md) — 回路仕様。**決定済みの仕様のみ**を記載する(型番・主要スペック・安全上重要な注意事項)。未決定の項目は「未決定」と明記する。
- [circuit_design_notes/](FSController/circuit_design_notes/) — 検討過程(候補比較・却下案・データシートの読み解き等)をテーマ別ファイルに分離したもの。circuit_design.md の各節から該当ファイルへリンクしている。

新しい検討を始める際は、まず circuit_design_notes/ に検討ログを書き、結論が出たら
circuit_design.md 側に決定事項のみを転記してリンクを張る、という流れに従うこと。

## Claude運用ルール

- **ファイル編集とgitコミットは別ステップにする。** 編集した直後に無許可でコミットしない。
- コミットする前に、変更内容(diffの要点)を説明し、ユーザーの許可を得てから `git commit` を実行する。
- 複数ファイルにまたがる変更でも、コミット前には必ず変更点の説明 → 許可 → コミット、の順を守る。
