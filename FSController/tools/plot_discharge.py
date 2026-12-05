# /// script
# requires-python = ">=3.10"
# dependencies = [
#     "matplotlib",
# ]
# ///
"""放電の記録(battery_log.py のCSV)から、グラフと battery_curve の候補を作る。

    uv run plot_discharge.py ../firmware_design_notes/battery_discharge_20261203.csv --total-hours 31.5

`--total-hours` は「満充電から保護が止める電圧(SHUTDOWN_MV)に届くまでの時間」。
負荷はほぼ定電流(ESP32はLDO経由で、電池の電圧によらず同じ電流を引く)なので、
経過時間の割合をそのまま残量の割合とみなす。記録が SHUTDOWN_MV まで届いていない
ときは、この値を外挿で決めて渡す(届かなかった区間は表に「外挿」と出る)。

CSVと同じ場所に、同じ名前の .svg を書き出し、battery_curve の候補を標準出力に出す。
"""
import argparse
import csv
import statistics
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

SHUTDOWN_MV = 3200  # main/battery_monitor.c の BATT_SHUTDOWN_MV
WARN_MV = 3500  # 同 BATT_WARN_MV
PERCENTS = [100, 90, 80, 70, 60, 50, 40, 30, 20, 10, 5]
WINDOW_H = 5 / 60  # 各点の電圧は、この幅の中央値をとる(10秒ごとの値のばらつきを均す)

# main/inputs.c の暫定値(比較用。実測に置き換える前のもの)
PROVISIONAL = [(4200, 100), (4060, 90), (3980, 80), (3920, 70), (3870, 60), (3820, 50),
               (3790, 40), (3770, 30), (3740, 20), (3680, 10), (3450, 5), (3000, 0)]


def load(path: Path):
    with open(path, newline="", encoding="utf-8") as f:
        rows = [r for r in csv.DictReader(f) if int(r["mv"]) > 0]  # 0は「まだ測っていない」
    t = [int(r["elapsed_s"]) / 3600 for r in rows]
    v = [int(r["mv"]) for r in rows]
    return t, v


def median_at(t, v, center):
    s = [vv for tt, vv in zip(t, v) if abs(tt - center) <= WINDOW_H / 2]
    return round(statistics.median(s)) if s else None


def curve(t, v, total_h):
    """[(mv, percent, measured)]。記録の範囲外は mv=None"""
    out = []
    for p in PERCENTS:
        center = (1 - p / 100) * total_h
        if p == 100:
            center = WINDOW_H / 2  # 先頭は窓の半分だけ内側で取る
        mv = median_at(t, v, center) if center <= t[-1] else None
        out.append((mv, p, mv is not None))
    out.append((SHUTDOWN_MV, 0, False))  # 0% は保護が止める電圧と定義する
    return out


def binned(t, v, width_h):
    xs, ys = [], []
    k = 0
    while k * width_h < t[-1]:
        s = [vv for tt, vv in zip(t, v) if k * width_h <= tt < (k + 1) * width_h]
        if s:
            xs.append((k + 0.5) * width_h)
            ys.append(statistics.median(s))
        k += 1
    return xs, ys


def plot(t, v, total_h, pts, out: Path):
    plt.rcParams.update({
        "font.family": ["Yu Gothic", "Meiryo", "MS Gothic", "sans-serif"],
        "svg.fonttype": "none",  # 文字は文字のまま(小さく、差分も読める)
        "svg.hashsalt": "plot_discharge",  # 毎回同じ出力にする
    })
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(11, 4.2))

    xs, ys = binned(t, v, 1 / 60)  # 1分ごとの中央値(10秒値そのままだとSVGが大きい)
    ax1.plot(xs, ys, color="#2a6fdb", lw=1.4, label="実測(1分ごとの中央値)")
    ax1.plot([t[-1], total_h], [ys[-1], SHUTDOWN_MV], color="#2a6fdb", lw=1.2, ls=":",
             label=f"記録なし(終了 {total_h:g}h と仮定)")
    for mv, label in ((WARN_MV, "警告 3500mV"), (SHUTDOWN_MV, "停止 3200mV")):
        ax1.axhline(mv, color="#999", lw=0.8, ls="--")
        ax1.text(0.3, mv + 12, label, fontsize=8, color="#666")
    ax1.set_xlabel("経過時間 [h]")
    ax1.set_ylabel("電池電圧 [mV](負荷時)")
    ax1.set_xlim(0, total_h + 0.5)
    ax1.set_ylim(3100, 4250)
    ax1.grid(alpha=0.3)
    ax1.legend(fontsize=8, loc="upper right")
    ax1.set_title("放電の推移", fontsize=10)

    pv, pp = zip(*PROVISIONAL)
    ax2.plot(pp, pv, color="#aaa", marker="o", ms=3, lw=1, label="暫定値(一般的なカーブ)")
    meas = [(p, mv) for mv, p, m in pts if mv is not None]
    mp, mv_ = zip(*meas)
    ax2.plot(mp, mv_, color="#d9480f", marker="o", ms=4, lw=1.4, label="実測から作った値")
    for mv, p, m in pts:
        if mv is not None and not m:
            ax2.plot(p, mv, marker="o", ms=6, mfc="white", mec="#d9480f")
    ax2.set_xlabel("残量 [%]")
    ax2.set_ylabel("電池電圧 [mV](負荷時)")
    ax2.set_xlim(102, -2)
    ax2.set_ylim(3100, 4250)
    ax2.grid(alpha=0.3)
    ax2.legend(fontsize=8, loc="upper right")
    ax2.set_title("battery_curve(白抜きは記録が無く定義/外挿)", fontsize=10)

    fig.tight_layout()
    fig.savefig(out, metadata={"Date": None})
    plt.close(fig)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("csv", type=Path)
    ap.add_argument("--total-hours", type=float, required=True,
                    help="満充電から SHUTDOWN_MV までの時間 [h]")
    args = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")  # 候補の行に日本語のコメントが入るため

    t, v = load(args.csv)
    print(f"record: {t[-1]:.2f} h, {v[0]} -> {v[-1]} mV, {len(v)} samples")
    warn_h = next(tt for tt, vv in zip(t, v) if vv <= WARN_MV)
    print(f"reached {WARN_MV} mV at {warn_h:.2f} h "
          f"({(1 - warn_h / args.total_hours) * 100:.1f} % left, "
          f"{args.total_hours - warn_h:.1f} h before shutdown)")

    pts = curve(t, v, args.total_hours)
    # 記録の外の点(5%など)は、記録の終わりと SHUTDOWN_MV の間を時間で線形に埋める
    t_end, v_end = t[-1], median_at(t, v, t[-1] - WINDOW_H / 2)
    filled = []
    for mv, p, measured in pts:
        if mv is None:
            center = (1 - p / 100) * args.total_hours
            frac = (center - t_end) / (args.total_hours - t_end)
            mv = round(v_end + (SHUTDOWN_MV - v_end) * frac)
        filled.append((mv, p, measured))

    print("static const struct battery_curve_point battery_curve[] = {")
    for mv, p, measured in filled:
        note = "" if measured else ("// 定義(保護が止める電圧)" if p == 0 else "// 外挿")
        print(f"    {{{mv}, {p:3d}}},{note}")
    print("};")

    out = args.csv.with_suffix(".svg")
    plot(t, v, args.total_hours, filled, out)
    print(f"wrote {out}")


if __name__ == "__main__":
    main()
