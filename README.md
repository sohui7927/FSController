# FSController

MSFS2024向けの自作BLEコントローラー。ESP32-SOLO-1のファームウェアと、
Windows上で動くSimConnectクライアントの2つからなる。

**設計の詳細・作業の進め方・コーディング規約は [CLAUDE.md](CLAUDE.md) を参照。**
本書は**クローン直後に一度だけ行う環境の準備**だけを扱う。

## 1. gitフックを有効にする

コミットメッセージの接頭辞が、変更したファイルの領域と対応しているかを見るフックがある。

```
git config core.hooksPath tools/git-hooks
```

`.git/` はクローンで運ばれないため、**リポジトリごとに一度実行する必要がある**
(フックが自動で入るとクローンしただけで任意のコードが動いてしまうので、gitが意図的に防いでいる)。

警告を出すだけでコミットは止めない。規約そのものは CLAUDE.md にある。

## 2. ESP-IDF (v5.4)

`IDF_PATH` を設定して `export.ps1` を実行する。VS Code経由のビルドでは環境が整った
状態から始まるので、通常は意識しなくてよい。

### ★ `export.ps1` が「ESP-IDF Python virtual environment not found」で失敗する場合

`export.ps1` は素の `python` で `tools/activate.py` を呼ぶが、`activate.py` は
**実行中のインタプリタのバージョンからvenv名を組み立てる**。
開発機ではPATH上の `python` が 3.12 で、venvは `~/.espressif/python_env/idf5.4_py3.11_env`
のため、存在しない `idf5.4_py3.12_env` を探しに行って失敗する。

**venv側のpythonを明示すればよい:**

```powershell
$env:IDF_PATH="C:\Users\Sohui\esp\v5.4\esp-idf"
$py="C:\Users\Sohui\.espressif\python_env\idf5.4_py3.11_env\Scripts\python.exe"
$exports = & $py "$env:IDF_PATH\tools\activate.py" --export 2>$null
Invoke-Expression ($exports -join "`n")
```

## 3. PC側クライアント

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
| `SimConnect_FSController/tools/` | 機体ごとのSimVarの記録と、LCDまでの再生 |

## ライセンス

MIT([LICENSE](LICENSE))。LCDのフォント(`FSController/main/font.c`)は
[Spleen](https://github.com/fcambus/spleen)(BSD 2条項)から変換したもので、その表示は同ファイルの先頭にある。
