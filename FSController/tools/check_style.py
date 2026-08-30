#!/usr/bin/env python3
"""FSController ファームウェアのコーディング規約チェッカー。

規約そのものは ../../CLAUDE.md 「C言語のコーディング規約」を参照。
ここには**機械判定できる規則だけ**を実装してある。
判断が要る規則(esp_err_t をどこで捨てるか、ログレベルの選び方)は対象外。

使い方:  python FSController/tools/check_style.py
終了コード: 違反があれば 1
"""
import re
import sys
import glob
import os

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'main')
BSL = chr(92)   # バックスラッシュ。ヒアドキュメント経由で壊れるのを避けるため
violations = []


def report(path, line, rule, text):
    violations.append((os.path.basename(path), line, rule, text.strip()[:78]))


def strip_comments(src):
    """コメントを空白へ置き換える。文字列リテラル中の // や /* は保護する。"""
    out = []
    i = 0
    n = len(src)
    while i < n:
        c = src[i]
        if c == '"' or c == "'":
            quote = c
            out.append(c)
            i += 1
            while i < n and src[i] != quote:
                if src[i] == BSL:       # エスケープはそのまま2文字送る
                    out.append(src[i])
                    i += 1
                if i < n:
                    out.append(src[i])
                    i += 1
            if i < n:
                out.append(src[i])
                i += 1
        elif src.startswith('//', i):
            while i < n and src[i] != chr(10):
                out.append(' ')
                i += 1
        elif src.startswith('/*', i):
            j = src.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append(''.join(' ' if ch != chr(10) else chr(10) for ch in src[i:j]))
            i = j
        else:
            out.append(c)
            i += 1
    return ''.join(out)


STRING_RE = re.compile('"(?:[^"' + BSL + chr(10) + ']|' + BSL + BSL + '.)*"')

for path in sorted(glob.glob(os.path.join(ROOT, '*.c')) + glob.glob(os.path.join(ROOT, '*.h'))):
    raw = open(path, encoding='utf-8').read()
    code = strip_comments(raw)
    lines = raw.splitlines()
    codelines = code.splitlines()

    # 1. ログ文字列はASCIIのみ(コメントは日本語でよい)
    for m in STRING_RE.finditer(code):
        if any(ord(ch) > 127 for ch in m.group(0)):
            report(path, code[:m.start()].count(chr(10)) + 1, 'log-ascii',
                   '文字列リテラルに非ASCII: ' + m.group(0))

    # 2. MODLOG_DFLT は使わない。ESP-IDFのポートではタグが "NimBLE" 固定になり、
    #    スタック側のログレベルを下げると自作のログまで消える。
    for i, ln in enumerate(codelines, 1):
        if 'MODLOG_DFLT' in ln:
            report(path, i, 'no-modlog', 'MODLOG_DFLT ではなく ESP_LOGx(TAG, ...) を使う')

    # 2b. ログを使う .c は TAG を定義していること。
    #     #define TAG "..." でも const char *TAG = "..." でもよい。
    if path.endswith('.c') and re.search(r'ESP_LOG[EWIDV]\s*\(', code) \
            and not re.search(r'#define\s+TAG\b|char\s*\*\s*TAG\s*=', raw):
        report(path, 1, 'tag-defined', 'ログを使う .c は #define TAG "..." を持つこと')

    # 3. タブ禁止(インデントは4スペース)
    for i, ln in enumerate(lines, 1):
        if chr(9) in ln:
            report(path, i, 'no-tab', 'タブ文字')

    # 4. 制御構文の括弧とブレースの前に空白を入れない
    for i, ln in enumerate(codelines, 1):
        for kw in ('if', 'for', 'while', 'switch'):
            if re.search(r'(?<![A-Za-z0-9_])' + kw + r'\s+\(', ln):
                report(path, i, 'no-space-paren', kw + ' ( ではなく ' + kw + '(')
        if re.search(r'\)\s+\{\s*$', ln):
            report(path, i, 'no-space-brace', ') { ではなく ){')

    # 5. マクロ名は ALL_UPPER
    for i, ln in enumerate(codelines, 1):
        m = re.match(r'\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)', ln)
        if m and m.group(1) != m.group(1).upper():
            report(path, i, 'macro-upper', 'マクロ名は大文字: ' + m.group(1))

    # 6. 初期化系の esp_err_t は戻り値を見る。
    #    周期処理の中で、呼び出し先がログを出していて打つ手が無いものは捨ててよい。
    #    後始末(deinit_*)は対象外。エラー経路から呼ばれ、既にエラーを返しているため。
    inits = set(re.findall(
        r'^\s*(?:static\s+)?esp_err_t\s+(init_[a-z0-9_]*|[a-z0-9_]*_(?:init|start))\s*\(',
        code, re.M))
    for i, ln in enumerate(codelines, 1):
        s = ln.strip()
        for fn in inits:
            if re.match('^' + re.escape(fn) + r'\s*\(', s) and s.endswith(');'):
                report(path, i, 'init-retval', '初期化の戻り値を捨てている: ' + fn)

if violations:
    print(str(len(violations)) + ' 件の違反:')
    for f, l, rule, t in violations:
        print('  ' + f + ':' + str(l) + '  [' + rule + '] ' + t)
    sys.exit(1)
print('コーディング規約: 違反なし')
