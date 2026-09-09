#!/usr/bin/env python3
"""FreeCADの `.FCStd` の中身を、GUIを開かずにテキストで出す。

`.FCStd` はZIPで、`Document.xml` にフィーチャーツリー・スプレッドシートの値・
式による束縛が入っている。gitの差分が形状を表さないぶん、レビューはこれで行う。

    python dump_model.py lipo_cradle.FCStd
    python dump_model.py --eval lipo_cradle.FCStd

**素の実行にFreeCADのインストールは要らない**(標準ライブラリだけ)。
`--eval` を付けると freecadcmd を呼んで、

- **計算式のセルの値**(`Document.xml` には式の文字列しか残らないため)
- **スプレッドシートに束縛されていない寸法**(数値の直書き)

まで出す。**直書きの検出が `--eval` の主目的**で、寸法をスプレッドシートに
集約するという規約([README.md](README.md))が守られているかを機械で見る。

形状そのもの(B-rep)は読まない。読むのは「何が、どの寸法で作られているか」まで。
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

# --eval で使う freecadcmd。環境変数 FREECADCMD で上書きできる
FREECADCMD_CANDIDATES = [
    os.environ.get("FREECADCMD", ""),
    "D:/ProgramFiles/FreeCAD 1.1/bin/freecadcmd.exe",
    "C:/Program Files/FreeCAD 1.1/bin/freecadcmd.exe",
]

# 寸法を与える拘束。これらが式で束縛されていなければ直書き
DATUM_TYPES = ("Distance", "DistanceX", "DistanceY", "Radius", "Diameter", "Angle")

# freecadcmd に渡すスクリプト。結果は stderr へタブ区切りで出す
# (stdout にはFreeCADのバナーや再計算の進捗が混ざるため)
EVAL_SCRIPT = "\n".join([
    "import sys, FreeCAD as App",
    "w = sys.stderr.write",
    "d = App.openDocument(sys.argv[-1])",
    "DT = " + repr(DATUM_TYPES),
    "for o in d.Objects:",
    "    w('LABEL\\t%s\\t%s\\n' % (o.Name, o.Label))",
    "    if o.TypeId == 'Spreadsheet::Sheet':",
    "        for cell in o.getUsedCells():",
    "            a = o.getAlias(cell)",
    "            if a:",
    "                w('ALIAS\\t%s\\t%s\\n' % (a, o.get(a)))",
    "    if o.TypeId == 'Sketcher::SketchObject':",
    "        w('FULLY\\t%s\\t%s\\n' % (o.Name, o.FullyConstrained))",
    "        for i, c in enumerate(o.Constraints):",
    "            if c.Type in DT:",
    "                w('DATUM\\t%s\\t%d\\t%s\\t%s\\t%s\\n'",
    "                  % (o.Name, i, c.Type, c.Name or '', c.Value))",
    "    if o.TypeId in ('PartDesign::Pad', 'PartDesign::Pocket'):",
    "        w('FEAT\\t%s\\t%s\\t%s\\n' % (o.Name, o.Type, o.Length.Value))",
    "",
])

# 出力する寸法系プロパティ。全部出すと Placement 等で埋もれる
INTERESTING = re.compile(
    r"^(Length|Width|Height|Radius|Radius1|Radius2|Angle|Thickness|"
    r"Size|Offset|Value)\d*$")


def find_freecadcmd():
    for c in FREECADCMD_CANDIDATES:
        if c and Path(c).exists():
            return c
    return None


def evaluate(path):
    """freecadcmd で開いて、値・ラベル・拘束の一覧を取る。"""
    exe = find_freecadcmd()
    if not exe:
        return None
    with tempfile.TemporaryDirectory() as td:
        script = Path(td) / "ev.py"
        script.write_text(EVAL_SCRIPT, encoding="utf-8")
        try:
            r = subprocess.run([exe, str(script), str(Path(path).resolve())],
                               capture_output=True, text=True, timeout=180)
        except (OSError, subprocess.SubprocessError):
            return None
    out = {"vals": {}, "labels": {}, "datums": [], "feats": [], "fully": {}}
    for line in r.stderr.splitlines():
        f = line.split("\t")
        if f[0] == "ALIAS" and len(f) == 3:
            out["vals"][f[1]] = f[2]
        elif f[0] == "LABEL" and len(f) == 3:
            out["labels"][f[1]] = f[2]
        elif f[0] == "FULLY" and len(f) == 3:
            out["fully"][f[1]] = f[2] == "True"
        elif f[0] == "DATUM" and len(f) == 6:
            out["datums"].append(dict(sketch=f[1], index=int(f[2]),
                                      type=f[3], name=f[4], value=f[5]))
        elif f[0] == "FEAT" and len(f) == 4:
            out["feats"].append(dict(name=f[1], type=f[2], length=f[3]))
    return out


def expression_paths(root):
    """オブジェクト名 -> 式が張られているプロパティのパスの集合。"""
    paths = {}
    for obj in root.iter("Object"):
        props = obj.find("Properties")
        if props is None:
            continue
        s = set()
        for p in props.findall("Property"):
            if p.get("name") == "ExpressionEngine":
                for e in p.iter("Expression"):
                    s.add(e.get("path", ""))
        if s:
            paths[obj.get("name")] = s
    return paths


def hardcoded(ev, paths):
    """スプレッドシートに束縛されていない寸法を挙げる。"""
    bad = []
    for d in ev["datums"]:
        bound = paths.get(d["sketch"], set())
        cands = {"Constraints[%d]" % d["index"], ".Constraints[%d]" % d["index"]}
        if d["name"]:
            cands |= {"Constraints." + d["name"], ".Constraints." + d["name"]}
        if not (cands & bound):
            bad.append("%s の拘束[%d] %s = %s"
                       % (d["sketch"], d["index"], d["type"], d["value"]))
    for f in ev["feats"]:
        # 深さを長さで与えている場合だけ。ThroughAll 等は寸法を持たない
        if f["type"] == "Length" and "Length" not in paths.get(f["name"], set()):
            bad.append("%s の Length = %s" % (f["name"], f["length"]))
    return bad


def text_of(prop):
    """<Property> の中の値を1つの文字列にする。"""
    for child in prop:
        if child.tag in ("Float", "Integer", "Bool", "String", "Uuid"):
            return child.get("value", "")
        if child.tag == "Quantity":
            return child.get("value", "")
    return None


def dump(path, do_eval=False):
    ev = evaluate(path) if do_eval else None
    vals = ev["vals"] if ev else None
    labels = ev["labels"] if ev else None

    with zipfile.ZipFile(path) as z:
        xml = z.read("Document.xml").decode("utf-8")
        shapes = [n for n in z.namelist() if n.endswith(".brp")]
    root = ET.fromstring(xml)
    paths = expression_paths(root)

    print("# " + Path(path).name)
    print("  Document.xml %d bytes / 形状ファイル %d 個" % (len(xml), len(shapes)))
    if do_eval and ev is None:
        print("  ! freecadcmd が見つからず、評価できていない"
              "(FREECADCMD 環境変数で指定できる)")

    # 型は <Objects> 側の要素にしか無い。<ObjectData> 側には name しか無いので
    # 上書きしないよう type を持つものだけ拾う
    names = {}
    for obj in root.iter("Object"):
        if obj.get("name") and obj.get("type"):
            names[obj.get("name")] = obj.get("type")

    print("\n## オブジェクト")
    for n, t in names.items():
        label = labels.get(n) if labels else None
        suffix = "  [%s]" % label if label and label != n else ""
        if ev and n in ev["fully"] and not ev["fully"][n]:
            suffix += "  ← 完全拘束でない"
        print("  %-24s %s%s" % (n, t, suffix))

    for obj in root.iter("Object"):
        props = obj.find("Properties")
        if props is None:
            continue
        name = obj.get("name")
        lines = []

        for p in props.findall("Property"):
            pname = p.get("name", "")

            if pname == "cells":
                for cell in p.iter("Cell"):
                    alias = cell.get("alias")
                    content = cell.get("content", "")
                    if alias:
                        shown = content
                        if content.startswith("="):
                            if vals and alias in vals:
                                shown = "%-8s (%s)" % (vals[alias], content)
                            elif not vals:
                                shown = "?  (%s)  <- --eval で値が出る" % content
                        lines.append("    [param] %-18s = %s" % (alias, shown))
                    elif content and not content.startswith("'"):
                        lines.append("    [cell ] %-18s = %s"
                                     % (cell.get("address"), content))

            elif pname == "ExpressionEngine":
                for e in p.iter("Expression"):
                    lines.append("    [expr ] %-18s <- %s"
                                 % (e.get("path"), e.get("expression")))

            elif INTERESTING.match(pname):
                v = text_of(p)
                if v is not None:
                    lines.append("    [dim  ] %-18s = %g" % (pname, float(v)))

        if lines:
            print("\n## %s  (%s)" % (name, names.get(name, "")))
            print("\n".join(lines))

    if ev:
        bad = hardcoded(ev, paths)
        print("\n## 直書きの検査")
        if not bad:
            print("  寸法はすべてスプレッドシートに束縛されている")
        else:
            print("  ! %d 件、式で束縛されていない寸法がある:" % len(bad))
            for b in bad:
                print("      " + b)
            print("  (意図的に固定した値なら問題ない。判断は人がする)")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("files", nargs="+", help="読む .FCStd")
    ap.add_argument("--eval", action="store_true",
                    help="freecadcmd で開いて、式の値と直書きの検査も行う")
    args = ap.parse_args()
    for f in args.files:
        if not Path(f).exists():
            sys.exit("見つからない: " + f)
        dump(f, args.eval)
    return 0


if __name__ == "__main__":
    sys.exit(main())
