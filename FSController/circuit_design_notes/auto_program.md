# 検討ログ: 自動書き込み回路(DTR/RTS→EN/IO0)

[../circuit_design.md](../circuit_design.md) 「1. 電源部」の結論(2SC1815-GR ×2、差動クロス結線)の根拠。

## 要件

`idf.py flash`/`idf.py monitor`の自動リセットはDTRとRTSの両ラインを使って行われる
(ESP-IDF公式ドキュメント`idf-monitor.rst`。[usb_uart_ic.md](usb_uart_ic.md)で確認済み)。
片方だけでは自動書き込み回路が組めない。

## DTR/RTSとEN/IO0の対応関係 — 訂正の顛末

**結論: DTRがENを、RTSがIO0を駆動する。**

この結論に至るまでに2回誤った(訂正の訂正)。経緯を残しておく。

### 誤り1(当初案): DTR→EN, RTS→IO0 と判断 → 実は正しかった

Espressif公式のリファレンス回路図([ESP32-DevKitJ-v1](https://dl.espressif.com/dl/schematics/ESP32-DevKitJ-v1_sch.pdf))
のpdfから抽出した"Auto program"の真理値表をそのまま採用した。

```
DTR RTS --> EN IO0
 1   1       1   1
 0   0       1   1
 1   0       0   1
 0   1       1   0
```

見出しの並び順どおり「DTR列がEN列に、RTS列がIO0列に対応する」と素直に読み、
差動クロス結線(Q_EN: ベース=DTR,エミッタ=RTS,コレクタ=EN / Q_IO0: ベース=RTS,
エミッタ=DTR,コレクタ=IO0)として設計した。

### 誤り2(前回の訂正、実際には誤り): DTR→IO0, RTS→EN に訂正 → この訂正が誤りだった

esptoolのリセット実装にある `# IO0=HIGH` 等のコメントを見て、
`setDTR()`の引数(True/False)がそのままIO0の物理電圧(High/Low)に対応し、
`setRTS()`の引数がそのままENの物理電圧に対応する、と早合点した。これが誤りだった。
**`setDTR(True)`は「DTRをHIGHにする」という意味ではなく「DTRをアサートする」という
意味であり、アサート時の物理電圧がHIGHとは限らない。** この区別を確認せずに
「引数True=物理的High」と決めつけたのが根本的な誤りで、結果的にEN/IO0を取り違えた
回路を設計してしまった。

### 訂正: DTR/RTSはActive-Low(引数True = 物理LOW)

**根拠となる一次情報の所在に注意。** esptoolはリファクタリングされており、
[`esptool/reset.py`](https://github.com/espressif/esptool/blob/master/esptool/reset.py)
の `ClassicReset` クラスは処理を別パッケージへ委譲しているだけで、DTR/RTSを操作する
コード自体はここには無い。

```python
class ClassicReset(ResetStrategy):
    """Portable bootloader reset (sequential DTR/RTS writes)."""

    def reset(self) -> None:
        classic_bootloader_reset(
            self.port,
            enter_boot_delay=0.1,
            reset_delay=self.reset_delay,
            flow_control=self.flow_control,
        )
```

実体は **esp-pylib の
[`esp_pylib/serial_reset.py`](https://github.com/espressif/esp-pylib/blob/master/esp_pylib/serial_reset.py)**
にある。

```python
def classic_bootloader_reset(port, enter_boot_delay=0.1, ...):
    set_dtr(port, PIN_HIGH)  # IO0=HIGH
    set_rts(port, PIN_LOW)   # EN=LOW, chip in reset
    time.sleep(enter_boot_delay)
    set_dtr(port, PIN_LOW)   # IO0=LOW
    set_rts(port, PIN_HIGH)  # EN=HIGH, chip out of reset
    time.sleep(reset_delay)
    if not flow_control:
        set_dtr(port, PIN_HIGH)  # IO0=HIGH, done
```

**そして極性は同ファイル内で定数として明示されている。**

```python
PIN_LOW = True
PIN_HIGH = False
```

モジュールのdocstringにも
"The chip-side circuit is active-low (DTR/RTS asserted drives the pin LOW),
so the boolean values used here mirror pyserial's convention rather than the
physical pin level."(チップ側の回路はActive-Lowで、DTR/RTSのアサートはピンをLOWに
駆動する。ここで使うbool値は物理的なピンレベルではなくpyserialの慣習に従う)
と書かれている。カスタムリセットシーケンスの記法(`D0|R1|W0.1|...`)の説明にも
"The 0/1 digits correspond to the boolean argument passed to pyserial —
they are *not* physical pin levels." と明記されている。

つまり `set_dtr(port, PIN_HIGH)` は `port.setDTR(False)` を呼び、その結果
**ピンは物理的にHIGH**になる。コメントの `# IO0=HIGH` / `# EN=LOW` は、
**その操作の結果ESP32側のピンがどうなるかという「期待される結果」**を書いたもので、
引数の値そのものではない。ここを取り違えたのが「誤り2」の原因だった。

この極性を反映して物理電圧で読み直すと:

| ステップ | 引数(定数) | 実際のsetDTR/setRTS引数 | 物理DTR | 物理RTS | コメントのEN/IO0 |
|---|---|---|---|---|---|
| 1 | DTR=PIN_HIGH, RTS=PIN_LOW | DTR=False, RTS=True | **HIGH** | **LOW** | IO0=HIGH, EN=LOW(リセット) |
| 2 | DTR=PIN_LOW, RTS=PIN_HIGH | DTR=True, RTS=False | **LOW** | **HIGH** | IO0=LOW, EN=HIGH(リセット解除) |

これを最初の真理値表(DTR, RTS → EN, IO0、物理電圧表記)と照合する。

- ステップ1: 物理(DTR=1,RTS=0) → 真理値表の行「1 0 → 0 1」と一致(EN=0,IO0=1)。
- ステップ2: 物理(DTR=0,RTS=1) → 真理値表の行「0 1 → 1 0」と一致(EN=1,IO0=0)。

**両ステップとも完全に一致した。** つまり、真理値表を素直に読んだ「誤り1」(=当初案、
DTR→EN・RTS→IO0)が実際には正しく、コメントの `# IO0=HIGH` 等を物理電圧の対応と
取り違えたことで発生した「誤り2」の訂正が誤りだった。

### 補強根拠: Espressif公式ドキュメントの明記

esptool公式ドキュメントの
[Boot Mode Selection](https://docs.espressif.com/projects/esptool/en/latest/esp32/advanced-topics/boot-mode-selection.html)
にも、"esptool resets ESP32 automatically by asserting DTR and RTS control lines
of the USB to serial converter chip, i.e., FTDI, CP210x, or CH340x."
と**DTR/RTSの両ラインを使うこと**が明記されている。

同ページには**直結の場合**の対応表として **EN ↔ RTS、GPIO0 ↔ DTR** も示されている。
本機の2トランジスタ回路の説明(「DTRがQ_ENのベースを、RTSがQ_IO0のベースを駆動する」)
とは対応が逆に見えるが、**矛盾ではない**。両者は見ている層が違う。

| | 直結回路(トランジスタ無し) | 本機の2トランジスタ回路 |
|---|---|---|
| EN を Low にする条件 | RTSをアサート(=RTSが物理LOW) | DTRが物理HIGH **かつ** RTSが物理LOW(Q_ENが導通) |
| IO0 を Low にする条件 | DTRをアサート(=DTRが物理LOW) | RTSが物理HIGH **かつ** DTRが物理LOW(Q_IO0が導通) |

差動回路では出力が**両方のラインの差**で決まるため「どちらがどちらを駆動するか」は
一意に言えない。ただし**esptoolが実際に使う3つの状態((1,0)/(0,1)/(1,1))では、
両回路の出力は完全に一致する**。異なるのは (DTR,RTS)=(0,0) の行だけで、直結回路では
EN・IO0とも Low になってしまうのに対し、2トランジスタ回路では両方 High のままになる
(=意図しないリセットを防ぐ)。これがトランジスタを入れる目的そのものである。

### 補強根拠: ESP32_DEVKITS(CP2102版)でも同一の真理値表

`Hardware_Datasheets/マイコン関連/ESP32_DEVKITS_20190621.pdf`(ESP32-DevKitS、
CP2102-GM使用)の回路図にも、DevKitJと**完全に同一の真理値表**
(`DTR RTS-->EN IO0`: `1 1→1 1`, `0 0→1 1`, `1 0→0 1`, `0 1→1 0`)と、
同じ2トランジスタ(SS8050-G ×2)構成が確認できた。Espressifの複数の公式リファレンス
ボードで同じ真理値表・同じDTR/RTS対応が使われていることから、この対応関係の
信頼性は高いと判断する。

## 真理値表(確定)

| DTR | RTS | → | EN | IO0 |
|---|---|---|---|---|
| 0 | 0 | | 1 | 1 |
| 1 | 0 | | 0 | 1 |
| 0 | 1 | | 1 | 0 |
| 1 | 1 | | 1 | 1 |

**★重要: DTR/RTSが同時にHighのとき(最終行)、EN/IO0は両方Highのまま(リセットされない)。**
これは、ターミナルソフトがシリアルポートを開閉する際にDTR/RTSを同時にアサートする
ことがあり、素朴な(独立プルダウンの)回路だと意図しないリセットが起きるのを
避けるための設計。

## 回路トポロジー(差動クロス結線) — 抵抗の位置を訂正

NPNトランジスタ2個(Q_EN, Q_IO0)を使い、**各トランジスタのベースとエミッタに
別々の制御線を割り当てる**。ここで**抵抗はベース側にのみ入れ、エミッタは相手側の
信号線に直結する**(抵抗を分岐点より手前=両方の経路で共有する結線にすると、
後述の通りENが十分にLowまで下がらず正しく動作しない)。

```
DTR ──┬───────────────────────── Q_IO0 エミッタ (直結、抵抗無し)
       └──[ R_DTR 10kΩ ]── Q_EN  ベース

RTS ──┬───────────────────────── Q_EN  エミッタ (直結、抵抗無し)
       └──[ R_RTS 10kΩ ]── Q_IO0 ベース

+3V3 ──[10kΩ]── EN  ── Q_EN  コレクタ  (EN用10kΩプルアップは既存設計のものを流用)
              IO0 ── Q_IO0 コレクタ  (IO0は内部プルアップのみ。外部抵抗無し)
```

### なぜ「抵抗を分岐点より手前に置く」結線ではダメか(検証の経緯)

当初、DTR/RTSの各ラインに1本ずつ抵抗(R_DTR, R_RTS)を入れ、その**先で**ベースと
相手トランジスタのエミッタに分岐させる結線(抵抗が分岐点より手前)で設計していた。
これに対し「エミッタが接続されるのは抵抗とUSB-UART変換モジュールの間(つまり
抵抗を経由しない、モジュール側の生の信号線)ではないか」との指摘を受け、
定量的に検算した。

**分岐点より手前に抵抗を置く結線(誤り)** で DTR=1, RTS=0(Q_ENが導通してEN低下、
Q_IO0は非導通)の場合を計算すると、Q_ENのコレクタ電流とベース電流の両方が
**同じR_RTS(10kΩ)を通ってRTS側へ抜ける**ため、RTS側のノード電圧がV_R≒1.9Vまで
持ち上がってしまう(自己無撞着に解くと V_R = (2.6−V_R) + (3.3−V_R−0.15) より
V_R≒1.92V)。このときEN電圧 ≒ V_R + V_CEsat ≒ 2.07V となり、ESP32のリセット
しきい値(データシートTable 4: `VIL_nRST` = EN低レベルの上限 **0.6V**)を大きく
超えてしまい、**リセットがかからない**。

**エミッタを相手側の生の信号線に直結する結線(訂正後)** では、Q_ENのエミッタは
RTSピンに直結されているため、電流の大小によらずエミッタ電圧はRTSピンの出力電圧
(≒0V、UART変換ICの出力段が低インピーダンスでアクティブに引いているため)に
固定される。この場合:
- ベース電流 I_B = (V_DTR − V_BE)/R_DTR = (3.3 − 0.7)/10k ≒ 260µA
- コレクタ電流 I_C = (3.3 − V_CEsat)/10k(EN側プルアップ) ≒ 315µA
- EN電圧 ≒ V_CEsat ≒ 0.15V → **0.6Vのしきい値を十分に下回り、正しくリセットされる**
- エミッタ電流(I_B+I_C ≒ 575µA)はRTSピンへ直接流れ込むが、UART変換ICの出力段は
  通常数mA程度は問題無く吸い込めるため、この程度の電流で問題になることは無い

この検算により、**訂正後の結線(ベースのみ抵抗、エミッタは相手側ラインに直結)が
正しい**ことを確認した。ESP32_DEVKITS/DevKitJの回路図(pdfのテキスト抽出)からは
抵抗とトランジスタ端子の正確な接続順(どちらが分岐点の手前か)までは読み取れて
いないが、上記の検算により訂正後の結線でなければ動作しないことは電気的に明らか。

### 動作の検算(BJT: V_BE > 約0.6Vで導通、電圧はすべて物理値)

- **DTR=1, RTS=0**: Q_ENのV_BE = DTR − RTS = 3.3V > 0.6V → **導通**。EN ≒ V_CEsat
  ≒ 0.15V まで下がる(リセット、VIL_nRST=0.6V以下を満たす)。Q_IO0のV_BE =
  RTS − DTR = −3.3V → 非導通、IO0はHighのまま。→ `EN=0, IO0=1`。
- **DTR=0, RTS=1**: 対称にQ_IO0が導通、Q_ENは非導通。→ `EN=1, IO0=0`。
- **DTR=RTS(同じ値)**: どちらのV_BEも0V付近で両方非導通。EN/IO0とも既存のプルアップ
  (EN)・内部プルアップ(IO0)でHighのまま。

## 部品選定

| 部品 | 選定 | 理由 |
|---|---|---|
| Q_EN, Q_IO0 | **2SC1815-GR**(TO-92、50V/150mA、hFE 200〜400、手持ち品) | リファレンス回路はS8050(SOT-23)を使用しているが、本機は秋月で入手容易かつ手はんだが最も簡単なTHT品を優先。要求電流はEN/IO0のプルアップ電流(0.3mA程度)のみで、hFE・Ic・Vceoいずれも大幅に余裕がある。**手持ち品はTOSHIBA純正ではなくUTC(Unisonic Technologies)製のセカンドソース品**(データシート: `Hardware_Datasheets/トランジスタ/2SC1815_unisonic.pdf`)。VCEO=50V、IC=150mA、hFE(GR)=200〜400と、電気的特性はTOSHIBA純正の2SC1815-GRと同一(業界標準のセカンドソース品で、回路上の判定に影響する差は無い) |
| R_DTR, R_RTS | **10kΩ**(既存の他の抵抗と統一) | ベースにのみ直列に入る(エミッタは相手側ラインに直結、抵抗を通らない)。ベース電流 ≈ (3.3−0.7)/10k ≒ 260µA に対し、必要コレクタ電流(0.3mA程度)はhFE比で十分すぎるほど余裕がある(2SC1815-GRの最低hFE 200でも十分。詳細な検算は下記「回路トポロジー」参照) |

## EN側コンデンサの役割と、0.1µF→1µFへの増量(LTspice検証の結果)

EN用のコンデンサ(GND間、当初はパワーオンリセット遅延として0.1µFを決定していた)は、
自動書き込み時のタイミング確保にも重要な役割を果たす。

ESP32がダウンロードモードで起動するには、**ENがLow→Highに遷移する瞬間にIO0がLow
である**必要がある(ストラッピングピンはリセット解除の瞬間にサンプリングされるため)。
EN用の10kΩプルアップとこのコンデンサのRCがENの立ち上がりを遅らせることで、
IO0が確実にLowへ引かれた後にENがしきい値を超えるよう猶予を作っている。

### なぜ0.1µFでは足りないか

esptoolは `setDTR()` と `setRTS()` を**別々に**呼ぶため、その間に
**DTR=LOW かつ RTS=LOW**(真理値表の「0 0 → EN=1, IO0=1」の行)という状態が
一瞬生じる。この間は両方のトランジスタがOFFで、**IO0はまだHighのままENだけが
立ち上がり始める**。各呼び出しは独立したUSB制御転送になるため、実機では
1フレーム(約1ms)程度の間隔が空く。

**この過渡状態の存在はEspressif自身が認めている。** `classic_bootloader_reset()`
のdocstringに次の記載がある。

> ``DTR`` and ``RTS`` are written one at a time (no atomic transition) which
> works on every platform but **can briefly glitch through invalid (DTR, RTS) pairs**.
> Use `unix_tight_bootloader_reset` instead when atomic transitions matter

(DTRとRTSは1つずつ書かれる(アトミックな遷移ではない)ため、あらゆる環境で動作する
代わりに、無効な(DTR, RTS)の組み合わせを一瞬通過することがある)

なお、Windowsの `set_rts()` にはドライバ対策として直後にDTRを書き直す処理
(`port.setDTR(port.dtr)`)が入っており、USB制御転送はさらに1回増える。

この間隔が「ENがVIH(0.75×VDD = 2.475V)に達するまでの時間」を超えると、
IO0がLowになる前にリセットが解除され、**通常起動してしまいダウンロードモードに
入れない**。許容時間は τ·ln(VDD/(VDD−VIH)) = τ·ln(4) で決まる。

| C_EN | 時定数 τ = 10kΩ×C_EN | 許容できる setDTR/setRTS 間隔 |
|---|---|---|
| 0.1µF(当初案) | 1ms | **約1.37ms** — 実際に起こり得る約1msに対し余裕が無い |
| **1µF(採用)** | 10ms | 約13.7ms — 十分な余裕 |

LTspiceでの過渡解析により、0.1µFでは間隔1.5ms以上でダウンロードモードに入れない
ことを実際に確認した(1.3msまでは成功、1.5ms以上で失敗)。1µFなら5msでも成功する。
**この結果を受けて1µFを採用する。** 副作用はパワーオンリセット遅延が1ms→10msに
延びることだが、実用上の問題は無い。

検証の詳細(波形・測定値・スイープ結果)は
[../../LTspice/auto_program/README.md](../../LTspice/auto_program/README.md) を参照。

### ★ Espressif公式ドキュメントも1µF以上を要求していた

上記のLTspice検証の後、esptool公式ドキュメントの
[Boot Mode Selection](https://docs.espressif.com/projects/esptool/en/latest/esp32/advanced-topics/boot-mode-selection.html)
に次の記載があることを確認した。

> adding a capacitor between the EN pin and GND (**in the 1uF-10uF range**) is
> necessary for the reset circuitry to work reliably

さらに、サードパーティ製ボードがこのコンデンサを省略した結果
**特にWindowsでリセットが不安定になる**ことがある、とも書かれている。

**公式の推奨範囲は1〜10µFであり、当初案の0.1µFはそもそも範囲外だった。**
LTspiceで独立に導いた結論(0.1µFでは不足、1µFで十分)と完全に一致する。
参考記事([ESP32の自動書き込み回路の仕組み - Qiita](https://qiita.com/nak435/items/f941d929f24e902447ef))
が「より確実にするなら1〜10µF」と述べているのも、この公式記述に沿ったもの。

## IO0の外部プルアップを省略する根拠

`Hardware_Datasheets/マイコン関連/esp32-solo-1_datasheet_en.pdf` Table 3
(Strapping Pins)より、GPIO0はデフォルトで内部プルアップが有効
("GPIO0 | Pull-up | 1(SPI Boot) | 0(Download Boot)")。EN(Table 2)には内部プルアップの
記載が無く、Figure 6 (Reset Circuit)でも外部の電源電圧監視IC+抵抗によるプルアップが
示されている。すなわち**ENは外部プルアップが必須、IO0は内部プルアップで足りる**、
という非対称な扱いがデータシート自体から読み取れる。

本書のChapter 7 (Peripheral Schematics)にはリセット回路とVDD33放電回路の2つの
図しか無く、IO0用の外部回路例は示されていない。これも外部プルアップが必須では
ないことの傍証。

内部プルアップの抵抗値はTable 6 (DC Characteristics)の `RPU` = 45kΩ(typ)で、
外部10kΩより弱いが、Q_IO0がONのとき(Lowに引く動作)は抵抗値の大小に関係なく
確実にLowへ引ける。Highへの復帰速度が多少遅くなるだけで、本回路のような
低速な制御信号(ms単位のタイミング)では問題にならない。

## USB非接続時(電池単体動作時)の挙動 — 実機で確認済み

AE-CH9102F-TYPEC-BOモジュールはUSBバスパワー(VBUS)で動作するため、USBケーブルが
外れているとモジュール自体が無給電になり、DTR/RTSは能動的に駆動されなくなる
(Hi-Z、もしくはチップ内部のESD保護構造経由でGND付近に落ち着くと考えられる)。

差動クロス結線の回路は、DTR・RTSが「同じ値」であればEN/IO0とも安全側(High)になる
設計のため、両ラインが不定でもほぼ同じ電位に落ち着く限りは問題にならないはずだが、
**実機での確認はしていない**。市販のESP32開発ボードの多くが同じ回路でUSB非接続の
単体動作(バッテリー駆動等)を問題なく行っているため、原理的には問題ないと考えられる。
基板完成後、USBを接続しない状態でENが正常にHighに戻り起動することを確認すること
(TODO.md参照)。

**→ 確認済み(2026-11-07)。** USBを繋がずに電池だけで電源を入れ、起動してBLEでPCに
接続した([KiCad/bringup_log.md](../../KiCad/bringup_log.md))。
