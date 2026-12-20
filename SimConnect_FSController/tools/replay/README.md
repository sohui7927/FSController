# replay — 記録したSimVarを、LCDの画面まで再生する

`aircraft_survey` の記録を、実物の `RequestSimVar.cpp` と実物の `display_sim_data.c` に流し、
LCDに出る画面を確かめる。MSFSも実機も要らない(`SimConnect.h` のためMSFS 2024 SDKは要る)。

```powershell
uv run SimConnect_FSController/tools/replay/replay.py
```

名前の一部を渡すと、その記録だけを再生する(例: `A320neo ground`)。画面は `out/<記録>.png` に出る。

```
recordings/*.jsonl.gz → fake_simconnect.cpp → RequestSimVar.cpp → lcd.c(lcd_emu.h) → PNG
```

## 見るもの

- 何も触っていない間(`idle`)と、推力だけを動かす間(`takeoff`、`power`)に、左側の画面が変わらないこと。
  COM1の画面を出してから始める。機体やAPが動かす値に画面を奪われていないかを見る。
- ファームウェアが `ESP_LOGE` を出さないこと(描けない値が無いこと)。
- クライアントのDebugとReleaseで、結果が同じこと。

分かっている例外は、`replay.py` の `KNOWN_IDLE_CHANGES` に回数で書いてある。

## 本物と違うところ

- 偽物なのは、SimConnectの関数の中身、`GetTickCount64`、`WaitForSingleObject` だけ。
  時刻は記録のとおりに進む。BLEの遅れは無い(書き込みはすぐESP32側に届く)。
- 周波数は、記録(MHz / KHz)をクライアントが求めるBCD32に直して渡す。
- 記録に無いSimVar(COMとNAVの3・4番)は0として渡す。
- **クライアントにSimVarを足したら、`aircraft_survey/survey.py` の `GROUPS` にも足して記録し直す。**
