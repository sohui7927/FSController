# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## プロジェクト概要

MSFS2024(Microsoft Flight Simulator 2024)向けの自作BLEコントローラー。互いに独立した2つのコードベースが、独自定義のBLE GATTプロトコルで通信することで成り立っている。両者は1つのgitリポジトリ(モノレポ、トップレベルが`main`ブランチ)で管理されている。

1. **[FSController/](FSController/)** — ESP32-SOLO1上で動くファームウェア(ESP-IDF, C言語)。
2. **[SimConnect_FSController/](SimConnect_FSController/)** — Windows上で動くSimConnectクライアント(C++, Visual Studio)。MSFS2024からシムデータを取得し、BLE経由でESP32に送る。

このほかに、ビルド対象ではないがハードウェア設計の成果物として追跡しているディレクトリとして [LTspice/](LTspice/) がある(後述の「ハードウェア設計ドキュメント」参照)。

それ以外のトップレベルのディレクトリ(`ESP32_Samples/`, `MSDEV/`, `Hardware_Datasheets/`, `spleen/`、および `ReportMap*.h/.hid`, `OutReportMap.h`)は参考資料・サードパーティ素材(`spleen`はビットマップフォント)・HIDレポート記述子の検討スクラッチであり、実際のビルド対象ではない。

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
- **ファームウェアを変更したら、`tools/check_style.py`(コーディング規約)と
  `tools/run_host_tests.py`(ハードウェア非依存のロジックをホストのgccでビルドして実行)を
  毎回実行すること。** どちらも1秒未満で、失敗があれば終了コード1。
  実機を要するテスト(ESP-IDF同梱のUnity、pytest-embedded)は未導入。
- **LCDの表示を変えたら `uv run FSController/tools/lcd_png.py` で画面を見る。** 実物の
  `display_sim_data.c` をホストで動かし、`tools/lcd_out/` にPNGを書き出す。
- **`export.ps1` が「ESP-IDF Python virtual environment not found」で失敗する**ことがある。
  `export.ps1` は素の `python` で `tools/activate.py` を呼び、`activate.py` は実行中の
  インタプリタのバージョンからvenv名を組み立てる。開発機ではPATH上の `python` が3.12で、
  venvは `idf5.4_py3.11_env` なので見つからない。**ターミナルからビルドするときは毎回、
  venv側のpythonを明示して環境を作る:**
  ```powershell
  $env:IDF_PATH="$HOME\esp\v5.4\esp-idf"
  $py="$HOME\.espressif\python_env\idf5.4_py3.11_env\Scripts\python.exe"
  $exports = & $py "$env:IDF_PATH\tools\activate.py" --export 2>$null
  Invoke-Expression ($exports -join "`n")
  ```

### PC側SimConnectクライアント(SimConnect_FSController/)

Visual Studio 2022 (PlatformToolset v143) で [SimConnect_FSController.sln](SimConnect_FSController/SimConnect_FSController.sln) を開き、Debug/Release x64でビルドする(または Developer Command Prompt から `msbuild`)。

- ビルドには MSFS 2024 SDK が必要。`SimConnect_FSController.vcxproj` は環境変数 `$(MSFS2024_SDK)`(SDKインストーラーが設定する。末尾`\`付き、例: `D:\MSFS 2024 SDK\`)を使って `SimConnectClient.props` をImportしているため、SDKがインストール済みでこの環境変数が設定されていれば、プロジェクトフォルダの場所によらずビルドできる。
- BLE通信にはWinRT (`winrt::Windows::Devices::Bluetooth::GenericAttributeProfile`) を使用するため、Windows向けのみ。
- **`RequestSimVar.cpp` か `display_sim_data.c` を変えたら、`uv run SimConnect_FSController/tools/replay/replay.py`
  を実行し、`tools/replay/out/` の画面も見る。** 機体ごとに記録したSimVarを、実物の両方のコードに流す
  (約5秒。詳細は [tools/replay/README.md](SimConnect_FSController/tools/replay/README.md))。
- 機体ごとのSimVarの記録(地上・空中、自動操縦での飛行)は
  [tools/aircraft_survey/README.md](SimConnect_FSController/tools/aircraft_survey/README.md)。MSFSの起動だけ人が行う。
- **Releaseはコンソール無し**で、出力はexeと同じ名前の `.log` に書く(Debugはコンソールのまま)。
  MSFSと一緒に起動させる登録は `tools/install_autostart.ps1`(**ユーザーが通常のPowerShellで実行する**。
  ClaudeのアプリからAppData配下に書いても、MSFSから見えないことがあるため)。

## アーキテクチャ

### ESP32側: 2つの独立したBLE役割の合成([main.c](FSController/main/main.c) / [ble_manager.c](FSController/main/ble_manager.c) で束ねられる)

1. **標準BLE HID Gamepadサービス**([ble_hid.c](FSController/main/ble_hid.c))
   PCがReportキャラクタリスティックをsubscribeすると `hid_task` が起動し、20ms周期で2本のスライドボリューム(ADC、[inputs.c](FSController/main/inputs.c))・4つのロータリーエンコーダ(PCNTで相対差分を計測)・6つのタクトスイッチ(GPIO)を読み取り、GATT Notifyで送信する。タクトスイッチのうち2つでバンク(8つ)を切り替え、エンコーダの回転と残りのタクトスイッチを96個のボタンとして報告する([encoder_bank.c](FSController/main/encoder_bank.c))。HIDレポート記述子は `main.c` の `gamepad_report_map` に手書きで定義されており、`struct gamepad_report_def` とバイト単位で一致している必要がある(自動生成ではない)。

2. **独自の"sim data"サービス**([ble_sim_data.c](FSController/main/ble_sim_data.c)、UUID `da21bd9b-...`)
   PC→ESP32方向のWRITEのみ。書き込まれたデータは `sim_data_cb`(`interprete_rev_sim_data` in [display_sim_data.c](FSController/main/display_sim_data.c))に渡り、タグ付きバイナリストリームとしてパースされ、SPI接続の128x48モノクロLCD(ST7565系コントローラ、[lcd_manager.c](FSController/main/lcd_manager.c))に独自ビットマップフォント([font.c](FSController/main/font.c))で描画される。描画は差分更新方式で、パース結果からどの画面レイアウト(周波数/プロペラ・ミクスチャ/トリム/フラップ/AP変数/APモード)を再描画するかを判定し、`draw_loop` タスクへ通知する。

3. その他の標準GATTサービス: Device Information([ble_device_info.c](FSController/main/ble_device_info.c))、Battery([ble_battery.c](FSController/main/ble_battery.c))。
   Batteryには標準の残量%に加え、独自UUID(`da21bd9d-...`)の電池電圧[mV]があり、
   [tools/battery_log.py](FSController/tools/battery_log.py) がPCで購読してCSVに記録する。
   **GATTの構成を変えたら、Windowsでペアリングし直す**(WindowsはペアリングしたときのGATT構成を
   キャッシュし続け、HID接続中の機器には問い直しもできないため、新しいキャラクタリスティックが見えない)。

ピン配置(LCD, スライドボリューム, ロータリーエンコーダ, ボタン)は各Cファイル冒頭の `#define` コメントと [design_document.md](FSController/design_document.md)(ピン配置、HIDレポートとバンク、電池電圧の測定と過放電の防止)に記載されている。

### PC側: SimConnect → BLE ブリッジ

[RequestSimVar.cpp](SimConnect_FSController/SimConnect_FSController/RequestSimVar.cpp) がSimConnectでMSFS2024に接続し、グループ単位(COM/NAV/ADF周波数、プロペラ/ミクスチャレバー、翼定数、翼変数、オートパイロットモード/変数)でデータ定義を登録して `SIMCONNECT_PERIOD_SIM_FRAME` + `CHANGED`(周波数グループのみ `TAGGED` も併用)でリクエストする。ディスパッチのたびに変化した値だけを共有バッファへタグ付きバイナリ形式で詰め(トリム・ミクスチャ・プロペラは、パイロットの操作のKey Eventから1秒以内の変化だけ。APや自動ミクスチャが動かす値でLCDの画面を奪わないため)、`sim_var_change_cb`([SimConnect_FSController.cpp](SimConnect_FSController/SimConnect_FSController/SimConnect_FSController.cpp) で `BLECom::write_data` に結線)を呼んでESP32へ書き込む。[BLECom.cpp](SimConnect_FSController/SimConnect_FSController/BLECom.cpp) はハードコードされたBLE MACアドレスとService/Characteristic UUIDでデバイスへ接続する(実機のBLEアドレスや `ble_sim_data.c` 側のUUIDと一致している必要がある)。

### ⚠️ ワイヤプロトコルの結合

`SendDataID` enumとその後続の各構造体レイアウト(いずれも `#pragma pack(1)`)は、PC側 `RequestSimVar.cpp` とESP32側 `display_sim_data.c` の**2箇所に独立して手書き**されている。共有スキーマやコード生成の仕組みは無いため、フィールドを追加・変更する際は両ファイルを手動で同期させる必要がある。

**共通ヘッダ化はしない**(PC側はC++の機能を使っていて書き直しが要るわりに、変更の頻度が低いため)。代わりに両ファイルに構造体サイズの `static_assert` を置き、片方だけ変えるとビルドが止まるようにしてある。**止まったら数値だけを直して通さず、もう片方も直す**(PC側は先頭に `id` を持つので1大きい)。

## ハードウェア設計ドキュメント

FSController/ 配下のハードウェア設計ドキュメントは、確定事項と検討過程を分離する方針で管理している。

- [design_document.md](FSController/design_document.md) — ファームウェアの仕様。ピン配置、HIDレポートとバンク、電池電圧の測定と過放電の防止。
- [circuit_design.md](FSController/circuit_design.md) — 回路仕様。**決定済みの仕様のみ**を記載する(型番・主要スペック・安全上重要な注意事項)。未決定の項目は「未決定」と明記する。
- [circuit_design_notes/](FSController/circuit_design_notes/) — 検討過程(候補比較・却下案・データシートの読み解き等)をテーマ別ファイルに分離したもの。circuit_design.md の各節から該当ファイルへリンクしている。
- [enclosure_design.md](FSController/enclosure_design.md) — 筐体と操作子の機械設計。circuit_design.md と同じく**決定済みの仕様のみ**。
- [enclosure_design_notes/](FSController/enclosure_design_notes/) — 筐体まわりの検討過程。
  なお `FSController/.gitignore` は `*` で全除外してから許可リストで拾う方式なので、
  **新しいドキュメントを追加したらここに `!` 行を足すこと**(忘れると追跡されない)。
- [enclosure_3d/](FSController/enclosure_3d/) — 筐体の3Dプリント部品を **FreeCAD**(`.FCStd`)で。
  規約とビルド方法は [enclosure_3d/README.md](FSController/enclosure_3d/README.md)。
  **STL等の生成物は追跡しない。** 天面パネル等の2D加工図と穴の一覧は、座標を
  `FSController/tools/` のスクリプトに1箇所だけ持たせて生成する(表と図の食い違いを防ぐため)。
- [LTspice/](LTspice/) — 回路シミュレーションによる検証。**テーマごとにディレクトリを分ける**(例: `LTspice/auto_program/`)。回路図(`.asc`)ではなく手書きのSPICEネットリスト(`.cir`)を主とし、検証の目的・結果の考察は各ディレクトリの `README.md` に書く。LTspiceの生成物(`.raw`等)は [LTspice/.gitignore](LTspice/.gitignore) で除外している。

新しい検討を始める際は、まず circuit_design_notes/ に検討ログを書き、結論が出たら
circuit_design.md 側に決定事項のみを転記してリンクを張る、という流れに従うこと。
LTspiceでの検証結果が回路仕様に影響する場合も、同様に circuit_design.md 側へ反映する。

## Claude運用ルール

- **ファイル編集とgitコミットは別ステップにする。** 編集した直後に無許可でコミットしない。
- コミットする前に、変更内容(diffの要点)を説明し、ユーザーの許可を得てから `git commit` を実行する。
- 複数ファイルにまたがる変更でも、コミット前には必ず変更点の説明 → 許可 → コミット、の順を守る。

### コミットメッセージは英語で書く

**件名も本文も英語。** 既存の履歴がそうなっているため。

**適用されるのはコミットメッセージだけ。** コード中のコメント、設計ドキュメント、
ユーザーへの説明はいずれも日本語でよい(ASCII限定なのはログの文字列のみ。
後述の「C言語のコーディング規約」#1)。

### コミットメッセージの接頭辞

**接頭辞は「どの領域を変えたか」で選ぶ。** 使用中のものは以下:

| 接頭辞 | 対象 |
|---|---|
| `circuit_design:` | `FSController/circuit_design.md` と `circuit_design_notes/` |
| `enclosure:` | `FSController/enclosure_design.md` と `enclosure_design_notes/` `enclosure_design_figures/` `enclosure_3d/` |
| `kicad:` | `KiCad/` 配下(回路図・基板・フットプリント・プロジェクト設定) |
| `ltspice:` | `LTspice/` 配下 |
| `firmware:` | `FSController/main/` 配下(コントローラの挙動そのもの) |
| `firmware_design:` | `FSController/firmware_design_notes/` 配下(検討ドキュメント) |
| `simconnect:` | `SimConnect_FSController/` 配下(PC側のSimConnectクライアント) |
| `docs:` | **上のどれにも属さない文書。** `TODO.md`、各 `README.md`、`CLAUDE.md` など |

**`docs:` は受け皿ではない。** 領域を持つファイルを変えたなら、その領域の接頭辞を使う
(例: `enclosure_design.md` を変えたら `docs:` ではなく `enclosure:`)。

**接頭辞を増やしたくなったら、勝手に使わずユーザーに確認し、承認されたらこの表に
追記する。**(例: 3D CADのファイルを追跡し始めたとき)
なお `FSController/tools/` は `firmware:` に含める。

**この対応は `tools/git-hooks/commit-msg` が見る**(有効化は [README.md](README.md) の「gitフック」の節)。
**判断は縛らない作りにしてある。** 複数の領域にまたがるとき「どれを主とするか」は
判断なので、**触れた領域のいずれかに一致していれば通る**。指摘するのは
「どの領域とも無関係な接頭辞」のときだけ。**警告のみでコミットは止めない**ので、
意図的に外したいときの邪魔にもならない。

### 複数回の編集・レビューが見込まれる作業テーマのブランチ運用

1つのテーマ(例: ある回路ブロックの検討)で、下書き→指摘→修正のような複数回の
編集往復が見込まれる場合、mainに直接コミットせずトピックブランチで作業する。
これは、mainだけを見たときに検討過程の細かい修正コミットが散らばって分かりにくく
なるのを避けつつ、途中経過も追えるようにするため。

- **大きなテーマはブランチで束ねない**(束ねるのはTODO.md)。単独で完結するサブテーマごとにmainから直接切る。
- **着手前にブランチを作成する。** 複数回の往復が見込まれると分かった時点(通常は
  最初の下書きを書く前)で、`git checkout -b <branch>` してから編集を始める。
  - 同じテーマの未マージブランチが既にあれば(前回のセッションでテーマが完了せず
    マージ前に終わった場合など)、新規作成せずそれを使う。マージ済みのブランチは
    後述の通り削除するため、残っているブランチは基本的に未完了のテーマとみなせる。
  - 既にmain上で編集を始めてしまっていた場合は、`git stash` → ブランチ作成 →
    切り替え → `git stash pop` → コミット、で退避してからブランチ作業に切り替える。
- **ブランチ名は既存のコミットメッセージの接頭辞に合わせる**
  (例: `circuit_design/auto-program`, `docs/xxx`)。
- **ブランチ内では、指摘・修正のたびに区切って個別にコミットする**
  (1コミット = 1つの下書き、または1回の修正)。コミットの前後の手順(説明→許可→
  コミット)は上記の通り毎回守る。
- **テーマが完了したらmainへマージする。**
  - ブランチのコミットが1つだけの場合: fast-forward mergeでよい(マージコミット無し)。
  - ブランチのコミットが2つ以上の場合: **常に`--no-ff`でマージする**
    (`git merge --no-ff <branch>`)。マージコミットを残すことで、mainの履歴上でも
    テーマのまとまりが`git log --graph`等で見える。
  - **squash mergeは使わない。** 検討過程の個別コミットが失われ、往復の経緯を
    後から追えなくなるため。
  - **マージ後はそのブランチを削除する**(`git branch -d <branch>`。一般的な
    Gitのベストプラクティスに従う。履歴はmain上のマージコミットに残るため
    削除して問題ない)。
- 往復が見込まれない小さく完結した修正(typo修正など)は、従来通りmainに直接
  コミットしてよい。

## C言語のコーディング規約(FSController/main/)

**土台はESP-IDFのスタイル**(4スペース・タブ無し・snake_case・ALL_CAPSマクロ)。
以下はそれに足すプロジェクト固有の規則で、**現状のコードを実測して決めたもの**。

**機械判定できるものは `FSController/tools/check_style.py` が見る。**
firmwareを変更したら実行すること(違反があれば終了コード1)。

| # | 規則 |
|---|---|
| 1 | **ログの文字列はASCIIのみ。** 全角の括弧・句読点も不可。**コメントは日本語でよい** |
| 2 | **`MODLOG_DFLT` は使わない。** ESP-IDFのポートではタグが `"NimBLE"` 固定になり、スタック側のログレベルを下げると自作のログまで消える。`ESP_LOGx(TAG, ...)` を使う |
| 3 | ログを使う `.c` は自分の `TAG` を持つ(`#define` でも `const char *TAG` でもよい) |
| 4 | インデントは**4スペース、タブ禁止** |
| 5 | `if(` `for(` `while(` `switch(` `){` — **括弧とブレースの前に空白を入れない** |
| 6 | マクロは `ALL_UPPER`、関数・変数は `snake_case` |
| 7 | **初期化系(`init_*` / `*_init` / `*_start`)の `esp_err_t` は戻り値を見る** |

**判断が要るので機械判定しないもの:**

- **`esp_err_t` を捨ててよいのは、呼び出し先がログを出していて呼び出し元に打つ手が無い場合。**
  表示更新・アドバタイズ再開などが該当する(実測で31箇所あり、いずれも意図的)。
  **初期化では捨てない**(#7)。後始末(`deinit_*`)は、既にエラーを返す経路から呼ぶので捨ててよい。
  なお「戻り値を捨てない」は**MISRA C:2012 Rule 17.7 であってESP-IDFの規則ではない**。
- **ログレベル:** 起動時の構成情報はINFO、**周期的に出るものはDEBUG**、異常はWARN/ERROR。
  20ms周期のタスクからINFOを出すと毎秒50行になる。
- **コメントは短く、行数を増やさない。** 変数やマクロの説明は、宣言の後ろに1行で書く。
  変えた経緯や根拠(どの機体で何が起きたか等)は設計ドキュメントに書き、コメントには書かない。

**`.clang-format` は使わない。** clang-formatには「二項演算子の空白を消す」「`{` の前の空白を消す」
設定が無く、導入すると既存コードの66%の行が別の書式へ書き換わるため
(検証済み)。書式は整形せず、上記の検査で逸脱だけを見る。
