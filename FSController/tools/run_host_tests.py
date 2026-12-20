#!/usr/bin/env python3
"""FSController ファームウェアのホストテストをビルドして実行する。

実機もESP-IDFも要らない。ダイヤルのパルス生成(encoder_bank.c)と、LCDの画面
(display_sim_data.c。lcd_emu.h で動かす)を、ホストのCコンパイラで直接ビルドして走らせる。
ESP-IDFのヘッダは host_stub/ の最小限のスタブで置き換える。

使い方:  python FSController/tools/run_host_tests.py
終了コード: ビルドか判定に失敗があれば1

新しいテストを足すときは test_*.c を置くだけでよい(ここが拾う)。
"""
import os
import shutil
import subprocess
import sys
import tempfile
import glob

TOOLS = os.path.dirname(os.path.abspath(__file__))
STUB = os.path.join(TOOLS, 'host_stub')

CFLAGS = ['-std=gnu17', '-Wall', '-Wextra', '-Wno-unused-parameter', '-I', STUB]


def find_compiler():
    for name in ('gcc', 'cc', 'clang'):
        path = shutil.which(name)
        if path:
            return path
    return None


def main():
    cc = find_compiler()
    if cc is None:
        print('no host C compiler found (looked for gcc, cc, clang)')
        print('these tests need one; the ESP-IDF toolchain is not used here')
        return 1

    sources = sorted(glob.glob(os.path.join(TOOLS, 'test_*.c')))
    if not sources:
        print('no test_*.c in ' + TOOLS)
        return 1

    failed = 0
    with tempfile.TemporaryDirectory() as tmp:
        for src in sources:
            name = os.path.splitext(os.path.basename(src))[0]
            exe = os.path.join(tmp, name + ('.exe' if os.name == 'nt' else ''))
            print('=== {} ==='.format(name))
            build = subprocess.run([cc] + CFLAGS + ['-o', exe, src],
                                   capture_output=True, text=True)
            if build.returncode != 0:
                print(build.stdout + build.stderr)
                print('build failed')
                failed += 1
                continue
            if build.stderr.strip():# 警告はビルドを止めないが見えるようにする
                print(build.stderr.rstrip())
            run = subprocess.run([exe], capture_output=True, text=True)
            print(run.stdout.rstrip())
            if run.stderr.strip():# テスト対象が出したログ
                print('--- log ---')
                print(run.stderr.rstrip())
            if run.returncode != 0:
                failed += 1

    print()
    print('ホストテスト: 失敗なし' if failed == 0 else 'ホストテスト: {}件が失敗'.format(failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
