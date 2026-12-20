# /// script
# requires-python = ">=3.10"
# dependencies = [
#     "pillow",
# ]
# ///
"""test_display.c が描く画面を、PNGに書き出す。実機もMSFSも要らない。

    uv run FSController/tools/lcd_png.py

tools/lcd_out/ に、画面ごとのPNGと、全部を並べた all.png を作る(どちらも追跡しない)。
画面を足すときは、test_display.c で描いたあとに snap("名前") を呼ぶ。
"""
import glob
import os
import subprocess
import sys
import tempfile

from PIL import Image, ImageDraw, ImageOps

from run_host_tests import CFLAGS, TOOLS, find_compiler

OUT = os.path.join(TOOLS, 'lcd_out')
SCALE = 3
COLUMNS = 4
MARGIN = 12
CAPTION = 16
LIT, UNLIT = '#1c2b1c', '#c3d3b0'  # 点灯ドットが暗い、反射型LCD風の色


def load_pbm(path):
    img = Image.open(path).convert('L')  # PBMの1(点灯)は黒になる
    img = img.resize((img.width * SCALE, img.height * SCALE), Image.NEAREST)
    return ImageOps.colorize(img, LIT, UNLIT)


def write_sheet(screens, path):
    """[(名前, 画像)] を1枚に並べる"""
    w, h = screens[0][1].size
    rows = -(-len(screens) // COLUMNS)
    sheet = Image.new('RGB', (COLUMNS * (w + MARGIN) + MARGIN, rows * (h + CAPTION + MARGIN) + MARGIN), 'white')
    draw = ImageDraw.Draw(sheet)
    for i, (name, img) in enumerate(screens):
        x = MARGIN + (i % COLUMNS) * (w + MARGIN)
        y = MARGIN + (i // COLUMNS) * (h + CAPTION + MARGIN)
        draw.text((x, y), name, fill='black')
        sheet.paste(img, (x, y + CAPTION))
    sheet.save(path)


def main():
    cc = find_compiler()
    if cc is None:
        print('no host C compiler found (looked for gcc, cc, clang)')
        return 1
    os.makedirs(OUT, exist_ok=True)
    for old in glob.glob(os.path.join(OUT, '*.png')):
        os.remove(old)

    screens = []
    with tempfile.TemporaryDirectory() as tmp:
        exe = os.path.join(tmp, 'test_display.exe')
        subprocess.run([cc] + CFLAGS + ['-o', exe, os.path.join(TOOLS, 'test_display.c')], check=True)
        result = subprocess.run([exe, tmp], stdout=subprocess.DEVNULL)
        for pbm in sorted(glob.glob(os.path.join(tmp, '*.pbm'))):
            name = os.path.splitext(os.path.basename(pbm))[0]
            img = load_pbm(pbm)
            img.save(os.path.join(OUT, name + '.png'))
            screens.append((name, img))

    write_sheet(screens, os.path.join(OUT, 'all.png'))
    print('wrote {} screens and all.png to {}'.format(len(screens), OUT))
    if result.returncode != 0:
        print('test_display.c has failures: run run_host_tests.py')
    return result.returncode


if __name__ == '__main__':
    sys.exit(main())
