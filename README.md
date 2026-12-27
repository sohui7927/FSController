# FSController

Microsoft Flight Simulator 2024 用の自作ワイヤレス(BLE)コントローラー。
ツマミとボタンでシムを操作し、手元の小さなLCDに無線の周波数やトリム、オートパイロットの状態を表示する。

![FSControllerの実機。左に2本のスライドボリューム、中央に4つのロータリーエンコーダ、右上に6つのタクトスイッチ、右下にLCD](docs/fscontroller.jpg)

*A handmade Bluetooth LE controller for MSFS 2024: knobs and buttons appear as a standard gamepad,
and a small LCD shows radio frequencies, trim, flaps and autopilot state read via SimConnect.
Documents are in Japanese.*

## できること

- **ドライバ不要のゲームパッド。** WindowsにBLE HIDゲームパッドとしてペアリングし、
  MSFSのコントロール設定で自由に割り当てる。
- **操作子**
  - ロータリーエンコーダ ×4:1クリックずつボタンとして出る(左右で別のボタン)
  - タクトスイッチ ×6:うち2つでバンク(8つ)を切り替え、エンコーダと残り4つを使い回す。
    合わせて96ボタン
  - スライドボリューム ×2:X軸・Y軸
- **128×48のLCD表示。** PC側のクライアントがSimConnectで読んだ値を表示する。
  - 左側:COM/NAV/ADFの周波数、プロペラ・ミクスチャ、トリム、フラップ、APの設定値(高度・昇降率・方位・速度)。
    **パイロットが操作したものに画面が切り替わる**
  - 右側:動作中のAPモード(`ALT` `VS` `HDG` `NAV` など)と、今のバンク番号
- **電池で動く。** リチウムポリマー1セル。USB-Cで充電しながら使え、過放電の前に自動で止まる。
  残量はBLE標準のBattery Serviceで通知する。

## 全体の構成

```
MSFS 2024 ── SimConnect ──▶ PCクライアント ── BLE(表示データ)──▶ ESP32 ──▶ LCD
MSFS 2024 ◀── Windows ◀──────────── BLE HID(ボタン・軸)──────────── ESP32
```

ゲームパッドとしての操作はPCクライアントが無くても使える。LCDの表示にはPCクライアントが要る。

| ディレクトリ | 内容 |
|---|---|
| [FSController/](FSController/) | ESP32-SOLO-1のファームウェア(ESP-IDF, C) |
| [SimConnect_FSController/](SimConnect_FSController/) | Windows上のPCクライアント(C++)。SimConnect → BLE |
| [KiCad/](KiCad/) | 回路図と基板 |
| [FSController/enclosure_3d/](FSController/enclosure_3d/) | 筐体の3Dプリント部品(FreeCAD) |
| [LTspice/](LTspice/) | 回路シミュレーションによる検証 |

## 動かすには

**必要なもの:** 本機のハードウェア(部品は [circuit_design.md](FSController/circuit_design.md))、
BLE対応のWindows 10/11、ESP-IDF v5.4、Visual Studio 2022、MSFS 2024 SDK。

1. **ファームウェアを書き込む。** `FSController/` で `idf.py build` → `idf.py -p <COMポート> flash`。
   起動ログ(`idf.py monitor`)の `Device Address:` が本機のBLEアドレス。
2. **Windowsでペアリングする。** 設定 → Bluetoothとデバイス → デバイスの追加で `esp-fsc` を選ぶ。
3. **PCクライアントをビルドする。** [BLECom.cpp](SimConnect_FSController/SimConnect_FSController/BLECom.cpp)
   の `MAC_ADDRESS` を**1で調べた自分の機体のアドレスに書き換えて**から、
   `SimConnect_FSController.sln` をビルドする。
4. **PCクライアントをMSFSと一緒に起動するように登録する。** 通常のPowerShellで次を実行すると、
   Releaseをビルドして `%LOCALAPPDATA%\FSController\` に置き、MSFSの `exe.xml` に登録する
   (外すときは `-Uninstall`)。
   ```powershell
   powershell -ExecutionPolicy Bypass -File SimConnect_FSController\tools\install_autostart.ps1
   ```
   以後はMSFSを起動するだけでよい。コントローラーの電源を後から入れても、途中で入れ直しても表示が出る。
   ウィンドウは出さず、ログは `%LOCALAPPDATA%\FSController\SimConnect_FSController.log`。

ESP-IDFとSDKの準備で詰まりやすい点は、次の「開発の準備」にある。

## 開発の準備

クローン直後に一度だけ行う。設計の詳細・作業の進め方・コーディング規約は [CLAUDE.md](CLAUDE.md) にある。

### gitフック

コミットメッセージの接頭辞が、変更したファイルの領域と対応しているかを見るフックがある。

```
git config core.hooksPath tools/git-hooks
```

`.git/` はクローンで運ばれないため、**リポジトリごとに一度実行する必要がある**
(フックが自動で入るとクローンしただけで任意のコードが動いてしまうので、gitが意図的に防いでいる)。

警告を出すだけでコミットは止めない。規約そのものは CLAUDE.md にある。

### ESP-IDF (v5.4)

`IDF_PATH` を設定して `export.ps1` を実行する。VS Code経由のビルドでは環境が整った
状態から始まるので、通常は意識しなくてよい。

#### ★ `export.ps1` が「ESP-IDF Python virtual environment not found」で失敗する場合

`export.ps1` は素の `python` で `tools/activate.py` を呼ぶが、`activate.py` は
**実行中のインタプリタのバージョンからvenv名を組み立てる**。
開発機ではPATH上の `python` が 3.12 で、venvは `~/.espressif/python_env/idf5.4_py3.11_env`
のため、存在しない `idf5.4_py3.12_env` を探しに行って失敗する。

**venv側のpythonを明示すればよい:**

```powershell
$env:IDF_PATH="$HOME\esp\v5.4\esp-idf"
$py="$HOME\.espressif\python_env\idf5.4_py3.11_env\Scripts\python.exe"
$exports = & $py "$env:IDF_PATH\tools\activate.py" --export 2>$null
Invoke-Expression ($exports -join "`n")
```

### PCクライアント

Visual Studio 2022 で `SimConnect_FSController/SimConnect_FSController.sln` を開く。
**MSFS 2024 SDK が必要**で、SDKインストーラーが設定する環境変数 `$(MSFS2024_SDK)`
を使って props を読み込むため、SDKが入っていればプロジェクトの場所によらずビルドできる。

## 文書の置き場所

| | |
|---|---|
| [CLAUDE.md](CLAUDE.md) | 全体像・コマンド・アーキテクチャ・規約 |
| [TODO.md](TODO.md) | 未着手の作業 |
| [FSController/design_document.md](FSController/design_document.md) | ファームウェアの仕様(ピン配置、HIDレポート、電池) |
| [FSController/circuit_design.md](FSController/circuit_design.md) | 回路仕様(決定事項のみ) |
| [FSController/enclosure_design.md](FSController/enclosure_design.md) | 筐体設計(決定事項のみ) |
| `FSController/*_notes/` | 検討過程 |
| [KiCad/README.md](KiCad/README.md) | 回路図・基板の作業メモ |
| [LTspice/](LTspice/) | 回路シミュレーションによる検証 |
| [Hardware_Datasheets/README.md](Hardware_Datasheets/README.md) | 参照しているデータシートの入手元(ファイル自体は追跡しない) |
| `SimConnect_FSController/tools/` | 機体ごとのSimVarの記録と、LCDまでの再生 |

## ライセンス

MIT([LICENSE](LICENSE))。LCDのフォント(`FSController/main/font.c`)は
[Spleen](https://github.com/fcambus/spleen)(BSD 2条項)から変換したもので、その表示は同ファイルの先頭にある。
