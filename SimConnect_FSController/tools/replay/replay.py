# /// script
# requires-python = ">=3.10"
# dependencies = [
#     "pillow",
# ]
# ///
"""記録したSimVarを、PC側クライアントとファームウェアの表示に流し、LCDの画面を確かめる。MSFSも実機も要らない。

    uv run SimConnect_FSController/tools/replay/replay.py             全部の記録を再生する
    uv run SimConnect_FSController/tools/replay/replay.py A320neo     名前に A320neo を含む記録だけ

記録(../aircraft_survey/recordings/) → RequestSimVar.cpp(実物) → display_sim_data.c(実物) → 画面、
の順に流れる。クライアントはDebugとRelease(NDEBUG)の両方でビルドし、結果が同じことも見る。

画面は out/<記録の名前>.png に、落ち着いた画面ごとに並べて書き出す(追跡しない)。
終了コード: 失敗があれば1
"""
import glob
import gzip
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
SURVEY = os.path.join(HERE, '..', 'aircraft_survey')
CLIENT = os.path.join(HERE, '..', '..', 'SimConnect_FSController', 'RequestSimVar.cpp')
FW_TOOLS = os.path.join(ROOT, 'FSController', 'tools')
OUT = os.path.join(HERE, 'out')
# 分かっている挙動。直したら減らす(TODO.md「機体ごとのデータ収集と、ホストでの検証環境」の2)
KNOWN_IDLE_CHANGES = {'A320neo_V2_air': 3,       # 機体が自分でNAVの周波数とAPのVSを変える
                      'A330-300_RR_air': 2,      # 機体が自分でNAVの周波数を変える
                      'A330-300_RR_ground': 39,  # フラップ角が7.6〜8.0度で揺れ続ける
                      'Cirrus_SR22T_air': 181}   # ミクスチャが92.2%付近で揺れ続ける
sys.path[:0] = [SURVEY, FW_TOOLS]

from lcd_png import load_pbm, write_sheet
from run_host_tests import CFLAGS
from survey import GROUPS


def build(tmp):
    """{'debug': exe, 'release': exe}"""
    sdk = os.environ.get('MSFS2024_SDK')
    if not sdk:
        sys.exit('MSFS2024_SDK is not set (SimConnect.h of the MSFS 2024 SDK is needed)')
    cxx = ['g++', '-std=c++17', '-O1', '-isystem', os.path.join(sdk, 'SimConnect SDK', 'include')]

    def obj(name, cmd):
        path = os.path.join(tmp, name + '.o')
        subprocess.run(cmd + ['-o', path], check=True)
        return path
    common = [obj('lcd', ['gcc', '-O1'] + CFLAGS + ['-c', os.path.join(HERE, 'lcd.c')]),
              obj('fake', cxx + ['-Wall', '-Wextra', '-c', os.path.join(HERE, 'fake_simconnect.cpp')])]
    exes = {}
    for config, flags in (('debug', []), ('release', ['-DNDEBUG'])):
        client = obj(config, cxx + flags + ['-finput-charset=cp932', '-include', os.path.join(HERE, 'fake_win.h'),
                                            '-c', CLIENT])
        exes[config] = os.path.join(tmp, config + '.exe')
        subprocess.run(['g++', '-static', '-o', exes[config], client] + common, check=True)
    return exes


def to_input(recording, path):
    """記録を fake_simconnect.cpp の入力にする"""
    with gzip.open(recording, 'rt', encoding='utf-8') as f, open(path, 'w', encoding='utf-8', newline='\n') as out:
        for _name, vars_ in GROUPS.values():
            for v, unit, _dt in vars_:
                out.write('U\t%s\t%s\n' % (v, unit))
        for line in f:
            o = json.loads(line)
            t = round(o['t'] * 1000)
            if o.get('mark'):
                out.write('P\t%d\t%s\n' % (t, o['phase']))
            elif 'event' in o:
                out.write('E\t%d\t%s\n' % (t, o['event']))
            elif 'def' in o:
                out.write('S\t%d\t%s\n' % (t, '\t'.join('%s\t%r' % kv for kv in o['v'].items())))


def replay(exe, data, out_dir):
    """(出力の行をタブで分けたもの, {画面の名前: PBMの中身}, ファームウェアのログ)"""
    os.makedirs(out_dir)
    r = subprocess.run([exe, data, out_dir], capture_output=True, text=True, check=True)
    screens = {}
    for p in sorted(glob.glob(os.path.join(out_dir, '*.pbm'))):
        with open(p, 'rb') as f:
            screens[p] = f.read()
    return [line.split('\t') for line in r.stdout.splitlines()], screens, r.stderr.splitlines()


def check(name, rows):
    """失敗の説明のリスト"""
    bad = []
    got = {r[0]: r[1] for r in rows if r[0] in ('writes', 'errors')}
    if int(got['writes']) == 0:
        bad.append('nothing was sent to the controller')
    if int(got['errors']) != 0:
        bad.append('%s ESP_LOGE from the firmware' % got['errors'])
    for _k, phase, _sec, main_n, ap_n in (r for r in rows if r[0] == 'phase'):
        if phase == 'idle' and int(main_n) + int(ap_n) != KNOWN_IDLE_CHANGES.get(name, 0):
            bad.append('the screen changed %d times while idle, expected %d'
                       % (int(main_n) + int(ap_n), KNOWN_IDLE_CHANGES.get(name, 0)))
    return bad


def main():
    recordings = sorted(glob.glob(os.path.join(SURVEY, 'recordings', '*.jsonl.gz')))
    recordings = [r for r in recordings if all(a.lower() in os.path.basename(r).lower() for a in sys.argv[1:])]
    if not recordings:
        print('no recording matches')
        return 1
    os.makedirs(OUT, exist_ok=True)
    failed = 0
    missing = set()
    with tempfile.TemporaryDirectory() as tmp:
        exes = build(tmp)
        for path in recordings:
            name = os.path.basename(path)[:-len('.jsonl.gz')]
            data = os.path.join(tmp, name + '.txt')
            to_input(path, data)
            rows, screens, logs = replay(exes['debug'], data, os.path.join(tmp, name))
            release_rows, release_screens, _logs = replay(exes['release'], data, os.path.join(tmp, name + '_release'))
            bad = check(name, rows)
            if rows != release_rows or list(screens.values()) != list(release_screens.values()):
                bad.append('Release differs from Debug: ' + '; '.join(check(name, release_rows) or ['see the screens']))
            missing |= {r[1] for r in rows if r[0] == 'missing'}

            print(name)
            for _k, phase, sec, main_n, ap_n in (r for r in rows if r[0] == 'phase'):
                print('  %-14s %5ss  left changed %4s  right changed %3s' % (phase, sec, main_n, ap_n))
            for line in logs:
                print('  log  ' + line)
            for b in bad:
                print('  FAIL ' + b)
            failed += bool(bad)
            if screens:
                write_sheet([(os.path.basename(p)[4:-4], load_pbm(p)) for p in screens], os.path.join(OUT, name + '.png'))
    if missing:
        print('\nnot in the recordings, sent as 0: ' + ', '.join(sorted(missing)))
    print('\nscreens: ' + OUT)
    print('replay: no failure' if not failed else 'replay: %d of %d recordings failed' % (failed, len(recordings)))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
