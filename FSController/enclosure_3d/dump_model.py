#!/usr/bin/env python3
"""FreeCADの `.FCStd` の中身を、GUIを開かずにテキストで出す。

`.FCStd` はZIPで、`Document.xml` にフィーチャーツリー・スプレッドシートの値・
式による束縛が入っている。gitの差分が形状を表さないぶん、レビューはこれで行う。

    python dump_model.py lipo_cradle.FCStd

**FreeCADのインストールは要らない**(標準ライブラリのzipfileとxmlだけ)。
形状そのもの(B-rep)は読まない。読むのは「何が、どの寸法で作られているか」まで。
"""

import argparse
import re
import sys
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

# 出力する寸法系プロパティ。全部出すと Placement 等で埋もれる
INTERESTING = re.compile(
    r"^(Length|Width|Height|Radius|Radius1|Radius2|Angle|Thickness|"
    r"Size|Offset|Value)\d*$")


def text_of(prop):
    """<Property> の中の値を1つの文字列にする。"""
    for child in prop:
        if child.tag in ("Float", "Integer", "Bool", "String", "Uuid"):
            return child.get("value", "")
        if child.tag == "Quantity":
            return child.get("value", "")
    return None


def dump(path):
    with zipfile.ZipFile(path) as z:
        xml = z.read("Document.xml").decode("utf-8")
        shapes = [n for n in z.namelist() if n.endswith(".brp")]
    root = ET.fromstring(xml)

    print(f"# {Path(path).name}")
    print(f"  Document.xml {len(xml)} bytes / 形状ファイル {len(shapes)} 個")

    # 型は <Objects> 側の要素にしか無い。<ObjectData> 側には name しか無いので
    # 上書きしないよう type を持つものだけ拾う
    names = {}
    for obj in root.iter("Object"):
        if obj.get("name") and obj.get("type"):
            names[obj.get("name")] = obj.get("type")

    print("\n## オブジェクト")
    for n, t in names.items():
        print(f"  {n:<24} {t}")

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
                        lines.append(f"    [param] {alias:<18} = {content}")
                    elif content and not content.startswith("'"):
                        lines.append(f"    [cell ] {cell.get('address'):<18} = {content}")

            elif pname == "ExpressionEngine":
                for e in p.iter("Expression"):
                    lines.append(f"    [expr ] {e.get('path'):<18} <- {e.get('expression')}")

            elif INTERESTING.match(pname):
                v = text_of(p)
                if v is not None:
                    lines.append(f"    [dim  ] {pname:<18} = {float(v):g}")

        if lines:
            print(f"\n## {name}  ({names.get(name, '')})")
            print("\n".join(lines))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("files", nargs="+", help="読む .FCStd")
    args = ap.parse_args()
    for f in args.files:
        if not Path(f).exists():
            sys.exit(f"見つからない: {f}")
        dump(f)
    return 0


if __name__ == "__main__":
    sys.exit(main())
