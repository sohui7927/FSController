# aircraft_survey — 機体ごとのSimVarの記録

LCDの表示仕様はC172で取れるデータを前提に作ってある。機体によって値の範囲や変わり方が
違うので、PC側クライアント(`RequestSimVar.cpp`)が送るSimVarを機体ごとに記録する。

PC側クライアントとは独立したPythonスクリプトで、MSFS 2024 SDKの `SimConnect.dll` を
ctypesで直接呼ぶ(ビルド不要)。DLLの場所は環境変数 `MSFS2024_SDK` から引く。

## 使い方

1. MSFSでフリーフライトを始め、**地上で操作できる状態**にする(Ready to flyを押した後)。
   ここが全機体の出発点になる(`out/base.FLT` に保存される)。
2. 記録する。機体名は `list` が出す一覧(`out/aircraft.json`)のタイトル。

```powershell
uv run --no-project python survey.py list
uv run --no-project python survey.py record "C172SP Classic Passengers" "A320neo V2"
uv run --no-project python survey.py summarize
```

**記録中はMSFSに触らない。** 「Ready to fly」を押す瞬間だけ、MSFSが1秒ほど前面に出る
(機体1つにつき2回。地上と空中)。入力中の文字がMSFSに入ることがあるので、
長く回すのは席を外している間にする。

記録済みの機体は飛ばすので、途中で止まったら同じコマンドで続きから始められる(取り直すときは `--force`)。

1機あたり4〜5分かかる。終わるとシミュレーターはポーズした状態で残る。

### 飛行の記録

```powershell
uv run --no-project python fly.py "Cirrus SR22T"
```

滑走路からの離陸、上昇、旋回、巡航、降下を自動で操縦し(1機10分ほど)、フラップ、トリム、無線、APの設定、
ミクスチャとプロペラの操作を交ぜて記録する。`idle_*` は何も触らない区間。着陸はしない。
飛ばせるのは `fly.py` の `PROFILES` に離陸速度などを書いた機体だけ。出発点は滑走路上であること。
姿勢が崩れたり高度が下がりすぎたりしたら中止し、その記録は残さない。

### 操作のKey Eventを見る

```powershell
uv run --no-project python survey.py watch --seconds 60
```

トリムとレバーを動かしたときに、どのKey Eventが出るかを表示する。

## 記録する内容

| 場面 | 内容 |
|---|---|
| 地上 | 何も触らない30秒 → フラップを全段まで出して戻す → エレベーター・エルロン・ラダーのトリムを -1, 0, 1, 0 に |
| 空中 | 地上から3000ft、`DESIGN SPEED VC` の速度に置き、何も触らない60秒 |

SimVarは毎フレーム、値が変わったグループだけ届く(クライアントと同じ `SIM_FRAME` + `CHANGED`)。
あわせて、トリム操作のKey Event(`ELEV_TRIM_UP` 等。`survey.py` の `WATCH_EVENTS`)が
起きた回数を記録する。誰が出したものでも届くので、APやフライバイワイヤが出しているかが分かる。

| 置き場所 | 中身 | 追跡 |
|---|---|---|
| `out/<機体>/ground.jsonl`, `air.jsonl` | 生のログ(1機・1分で約1.5MB) | しない |
| `recordings/<機体>_<場面>.jsonl.gz` | 生のログから変化だけを残して圧縮したもの(1機約60KB、飛行は約400KB)。[replay](../replay/README.md) が使う | する |
| `results/<機体>.json` | 場面ごと・SimVarごとの要約(更新回数、変化回数、最小・最大、刻み) | する |
| `results/README.md` | 一覧表(`summarize` が生成) | する |

## MSFS 2024の癖(2026-12-13に確認)

- **機体の切り替え:** 今のフライトを `FlightSave` したFLTの `[Sim.0] Sim=` だけを書き換えて
  `FlightLoad` する。**節を削って小さくしたFLTは、同じ機体でも読み込まれない。**
- **Ready to fly:** `FlightLoad` の後は開始前の待機になる。**待機中は物理演算が止まっていて、
  その間のデータは使えない**(高度が一定になる)。待機中は `CAMERA STATE` が16、
  開始後はコックピットの2。`Pause_EX1` は待機中でも0のことがあり、判定に使えない。
- **Ready to flyの押し方:** PostMessageで送ったキーは無視される(MSFSは実際の入力しか読まない)。
  MSFSを一瞬前面に出し、`SendInput` で A → スペースを送ってから元のウィンドウに戻す。
- **空中に置く:** `[SimVars.0]` の高度・速度・`SimOnGround=False` に加えて、
  `[FreeFlight] FirstFlightState=FLIGHT_CRUISE` が要る。`PREFLIGHT_HOLDSHORT` のままだと、
  MSFSが地上に置き直す。
- **機体の一覧:** `EnumerateSimObjectsAndLiveries` の応答のIDは38。`SimConnect.h` の
  `SIMCONNECT_RECV_ID_PICK` は `#ifdef` で外れているので、数えると1ずれる。
- 読み込みが終わらないままMSFSが固まることがある(失敗した読み込みを何度も重ねた後と、
  続けて6機ほど記録した後の2回)。MSFSを再起動するしかない。
- 「ESC Back」と読み込み中の丸が出たまま、待機にならなくなったことがある(待機中に、次のFLTを
  読み込んだ後)。`CAMERA STATE` は2になる。読み込み直しても戻らなかった。
