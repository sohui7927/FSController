#!/usr/bin/env python3
"""FreeCADの `.FCStd` の中身を、GUIを開かずにテキストで出す。

`.FCStd` はZIPで、`Document.xml` にフィーチャーツリー・スプレッドシートの値・
式による束縛が入っている。gitの差分が形状を表さないぶん、レビューはこれで行う。

    python dump_model.py lipo_cradle.FCStd
    python dump_model.py --eval lipo_cradle.FCStd

**素の実行にFreeCADのインストールは要らない**(標準ライブラリだけ)。
ただし **計算式のセルは `Document.xml` に式の文字列しか残らない**ので、
値まで見たいときは `--eval` を付ける(freecadcmd を呼んで評価する)。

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

# freecadcmd に渡すスクリプト。結果は stderr へタブ区切りで出す
# (stdout にはFreeCADのバナーや再計算の進捗が混ざるため)
EVAL_SCRIPT = "\n".join([
    "import sys, FreeCAD as App",
    "d = App.openDocument(sys.argv[-1])",
    "for o in d.Objects:",
    "    sys.stderr.write('LABEL\\t%s\\t%s\\n' % (o.Name, o.Label))",
    "    if o.TypeId == 'Spreadsheet::Sheet':",
    "        for cell in o.getUsedCells():",
    "            a = o.getAlias(cell)",
    "            if a:",
    "                sys.stderr.write('ALIAS\\t%s\\t%s\\n' % (a, o.get(a)))",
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
    """freecadcmd で開いて、エイリアスの評価済みの値とラベルを取る。"""
    exe = find_freecadcmd()
    if not exe:
        return None, None
    with tempfile.TemporaryDirectory() as td:
        script = Path(td) / "ev.py"
        script.write_text(EVAL_SCRIPT, encoding="utf-8")
        try:
            r = subprocess.run([exe, str(script), str(Path(path).resolve())],
                               capture_output=True, text=True, timeout=180)
        except (OSError, subprocess.SubprocessError):
            return None, None
    vals, labels = {}, {}
    for line in r.stderr.splitlines():
        f = line.split("\t")
        if len(f) == 3 and f[0] == "ALIAS":
            vals[f[1]] = f[2]
        elif len(f) == 3 and f[0] == "LABEL":
            labels[f[1]] = f[2]
    return vals, labels


def text_of(prop):
    """<Property> の中の値を1つの文字列にする。"""
    for child in prop:
        if child.tag in ("Float", "Integer", "Bool", "String", "Uuid"):
            return child.get("value", "")
        if child.tag == "Quantity":
            return child.get("value", "")
    return None


def dump(path, do_eval=False):
    vals, labels = evaluate(path) if do_eval else (None, None)

    with zipfile.ZipFile(path) as z:
        xml = z.read("Document.xml").decode("utf-8")
        shapes = [n for n in z.namelist() if n.endswith(".brp")]
    root = ET.fromstring(xml)

    print("# " + Path(path).name)
    print("  Document.xml %d bytes / 形状ファイル %d 個" % (len(xml), len(shapes)))
    if do_eval and vals is None:
        print("  ! freecadcmd が見つからず、計算式は評価できていない"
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
        print("  %-24s %s%s" % (n, t, suffix))

    # ObjectData 側に実際の値が入る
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


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("files", nargs="+", help="読む .FCStd")
    ap.add_argument("--eval", action="store_true",
                    help="freecadcmd で開いて、計算式のセルの値も出す")
    args = ap.parse_args()
    for f in args.files:
        if not Path(f).exists():
            sys.exit("見つからない: " + f)
        dump(f, args.eval)
    return 0


if __name__ == "__main__":
    sys.exit(main())
