"""機体ごとに、PC側クライアントが送るSimVarがどう振る舞うかを記録する。

使い方(MSFSでフリーフライトを始め、地上で操作できる状態にしてから):
  uv run --no-project python survey.py list                       機体の一覧を out/aircraft.json へ
  uv run --no-project python survey.py record "C172SP Classic Passengers" "A320neo V2"
  uv run --no-project python survey.py summarize                  results/ の要約から一覧表を作る
  uv run --no-project python survey.py watch                      トリムとレバーのKey Eventを表示する

record は機体ごとに、地上(何も触らない → フラップ → トリム)と空中(何も触らない)を記録する。
機体の切り替えと「Ready to fly」は自動。Ready to fly を押す瞬間だけMSFSが前面に出る(1秒ほど)。
生のログは out/<機体>/ (追跡しない)、要約は results/<機体>.json (追跡する)、
再生用に縮めたログは recordings/ (追跡する。tools/replay が使う)。
"""
import argparse
import gzip
import json
import math
import os
import re
import sys
import time

import msfs
from simconnect import (DT_FLOAT64, DT_INT32, DT_INT64, DT_STRING256, FLAG_CHANGED,
                        PERIOD_NEVER, PERIOD_SIM_FRAME, SimConnect)

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'out')
RESULTS = os.path.join(HERE, 'results')
RECORDINGS = os.path.join(HERE, 'recordings')

# PC側クライアント(RequestSimVar.cpp)が要求しているSimVar。グループ分けも同じ。
# 単位はクライアントと違い、人が読める単位にしてある(周波数のBCD等ではなく MHz)。
GROUPS = {
    1: ('freq', [(n % i, u, DT_INT32 if u == 'Bool' else DT_FLOAT64)
                 for i in (1, 2)
                 for n, u in (('COM ACTIVE FREQUENCY:%d', 'MHz'), ('COM STANDBY FREQUENCY:%d', 'MHz'),
                              ('NAV ACTIVE FREQUENCY:%d', 'MHz'), ('NAV STANDBY FREQUENCY:%d', 'MHz'),
                              ('ADF ACTIVE FREQUENCY:%d', 'KHz'), ('ADF STANDBY FREQUENCY:%d', 'KHz'),
                              ('ADF AVAILABLE:%d', 'Bool'), ('ADF STANDBY AVAILABLE:%d', 'Bool'))]),
    2: ('prop_mix', [('GENERAL ENG PROPELLER LEVER POSITION:1', 'percent', DT_FLOAT64),
                     ('GENERAL ENG MIXTURE LEVER POSITION:1', 'percent', DT_FLOAT64)]),
    3: ('wing_const', [('FLAPS NUM HANDLE POSITIONS', 'number', DT_INT32),
                       ('AILERON TRIM MAX', 'degree', DT_FLOAT64), ('AILERON TRIM MIN', 'degree', DT_FLOAT64),
                       ('ELEVATOR TRIM MAX', 'degree', DT_FLOAT64), ('ELEVATOR TRIM MIN', 'degree', DT_FLOAT64),
                       ('RUDDER TRIM MAX', 'degree', DT_FLOAT64), ('RUDDER TRIM MIN', 'degree', DT_FLOAT64)]),
    4: ('wing_var', [('FLAPS HANDLE INDEX', 'number', DT_INT32),
                     ('TRAILING EDGE FLAPS LEFT ANGLE', 'degree', DT_FLOAT64),
                     ('SPOILERS HANDLE POSITION', 'percent', DT_FLOAT64),
                     ('AILERON TRIM', 'degree', DT_FLOAT64),
                     ('ELEVATOR TRIM POSITION', 'degree', DT_FLOAT64),
                     ('RUDDER TRIM', 'degree', DT_FLOAT64)]),
    5: ('ap_mode', [(n, 'Bool', DT_INT32) for n in (
        'AUTOPILOT MASTER', 'AUTOPILOT ALTITUDE LOCK', 'AUTOPILOT VERTICAL HOLD', 'AUTOPILOT BANK HOLD',
        'AUTOPILOT HEADING LOCK', 'AUTOPILOT NAV1 LOCK', 'AUTOPILOT FLIGHT LEVEL CHANGE',
        'AUTOPILOT PITCH HOLD', 'AUTOPILOT RPM HOLD', 'AUTOPILOT AIRSPEED HOLD',
        'AUTOPILOT APPROACH HOLD', 'AUTOPILOT BACKCOURSE HOLD', 'AUTOPILOT GLIDESLOPE HOLD')]),
    6: ('ap_var', [('AUTOPILOT ALTITUDE LOCK VAR', 'feet', DT_INT32),
                   ('AUTOPILOT VERTICAL HOLD VAR', 'feet per minute', DT_INT64),
                   ('AUTOPILOT HEADING LOCK DIR', 'degrees', DT_FLOAT64),
                   ('AUTOPILOT NAV SELECTED', 'number', DT_INT32),
                   ('AUTOPILOT AIRSPEED HOLD VAR', 'knots', DT_INT32)]),
    # クライアントは送らないが、記録の解釈に要るもの
    7: ('flight', [('SIM ON GROUND', 'Bool', DT_INT32), ('PLANE ALTITUDE', 'feet', DT_FLOAT64),
                   ('AIRSPEED INDICATED', 'knots', DT_FLOAT64), ('GENERAL ENG COMBUSTION:1', 'Bool', DT_INT32)]),
}
DEF_INFO = 8
INFO = [('TITLE', None, DT_STRING256), ('ATC MODEL', None, DT_STRING256), ('ATC TYPE', None, DT_STRING256),
        ('CATEGORY', None, DT_STRING256), ('ENGINE TYPE', 'Enum', DT_INT32), ('NUMBER OF ENGINES', 'number', DT_INT32),
        ('DESIGN SPEED VC', 'knots', DT_FLOAT64), ('DESIGN CRUISE ALT', 'feet', DT_FLOAT64),
        ('GROUND ALTITUDE', 'feet', DT_FLOAT64), ('AUTOPILOT AVAILABLE', 'Bool', DT_INT32),
        ('IS GEAR RETRACTABLE', 'Bool', DT_INT32)]

EV_FLAPS_INCR, EV_FLAPS_DECR = 100, 101
TRIM_EVENTS = {  # 名前 -> (イベントID, Key Event名)。値はどれも ±16383
    'elevator': (102, 'ELEVATOR_TRIM_SET'),
    'aileron': (103, 'AILERON_TRIM_SET_EX1'),
    'rudder': (104, 'RUDDER_TRIM_SET_EX1'),
}

# パイロットがトリムを操作したときに出るKey Event。APやフライバイワイヤが動かすときにも出るかを見る。
# MSFSに無い名前は EXCEPTION になり、記録の unknown_events に残る
GROUP_WATCH = 200
WATCH_EVENTS = ['ELEV_TRIM_UP', 'ELEV_TRIM_DN', 'ELEVATOR_TRIM_SET', 'AXIS_ELEV_TRIM_SET',
                'AILERON_TRIM_LEFT', 'AILERON_TRIM_RIGHT', 'AILERON_TRIM_SET', 'AILERON_TRIM_SET_EX1',
                'RUDDER_TRIM_LEFT', 'RUDDER_TRIM_RIGHT', 'RUDDER_TRIM_SET', 'RUDDER_TRIM_SET_EX1']
# ミクスチャとプロペラのレバーを操作したときに出るKey Event(SDKの資料にある全部。番号付きは1番エンジン)
LEVER_EVENTS = ['AXIS_MIXTURE%s_SET' % n for n in ('', 1)] + ['MIXTURE%s_%s' % (n, x) for n in ('', 1) for x in (
    'SET', 'INCR', 'DECR', 'INCR_SMALL', 'DECR_SMALL', 'RICH', 'LEAN')] + ['MIXTURE_SET_BEST'] + \
    ['AXIS_PROPELLER%s_SET' % n for n in ('', 1)] + ['PROP_PITCH%s_%s' % (n, x) for n in ('', 1) for x in (
        'SET', 'INCR', 'DECR', 'INCR_SMALL', 'DECR_SMALL', 'HI', 'LO', 'AXIS_SET_EX1', 'INCREASE_EX1', 'DECREASE_EX1',
        'INCREASE_SMALL_EX1', 'DECREASE_SMALL_EX1', 'HI_EX1', 'LO_EX1')]
WATCH_IDS = {}  # イベントID -> 名前。map_events が埋める

GROUND_IDLE_S = 30
AIR_IDLE_S = 60
STEP_S = 3.0
AIR_AGL_FT = 3000  # 空中に置く高さ(地面から)


def slug(title):
    return re.sub(r'[^0-9A-Za-z._-]+', '_', title).strip('_')


def log(msg):
    print(msg, flush=True)


# ---------------------------------------------------------------- 記録
class Recorder:
    """GROUPS を毎フレーム(変化したときだけ)受け取り、jsonl に書く。"""

    def __init__(self, sc, path):
        self.sc = sc
        self.f = open(path, 'w', encoding='utf-8')
        self.t0 = time.time()
        self.phase = 'start'
        for gid, (_name, vars_) in GROUPS.items():
            for v, u, dt in vars_:
                sc.add_def(gid, v, u, dt)

    def start(self):
        for gid in GROUPS:
            self.sc.request(gid, gid, PERIOD_SIM_FRAME, FLAG_CHANGED)

    def stop(self):
        for gid in GROUPS:
            self.sc.request(gid, gid, PERIOD_NEVER)
        self.pump(0.5)
        self.f.close()
        for gid in GROUPS:
            self.sc.clear_def(gid)

    def mark(self, phase):
        self.phase = phase
        self._write({'t': self.now(), 'phase': phase, 'mark': True})
        log('    %6.1fs %s' % (self.now(), phase))

    def pump(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            for k, d in self.sc.poll():
                self.handle(k, d)
            time.sleep(0.005)

    def handle(self, k, d):
        if k == 'SIMOBJECT_DATA' and d['define'] in GROUPS:
            self._write({'t': self.now(), 'phase': self.phase, 'def': GROUPS[d['define']][0], 'v': d['values']})
        elif k in ('EVENT', 'EVENT_EX1') and d['group'] == GROUP_WATCH:
            self._write({'t': self.now(), 'phase': self.phase, 'event': WATCH_IDS.get(d['event'], d['event']),
                         'data': d['data']})
        elif k == 'EXCEPTION':
            self._write({'t': self.now(), 'phase': self.phase, 'exception': d})

    def now(self):
        return round(time.time() - self.t0, 3)

    def _write(self, obj):
        self.f.write(json.dumps(obj, ensure_ascii=False) + '\n')


def map_events(sc, extra=()):
    sc.map_event(EV_FLAPS_INCR, 'FLAPS_INCR')
    sc.map_event(EV_FLAPS_DECR, 'FLAPS_DECR')
    for eid, name in TRIM_EVENTS.values():
        sc.map_event(eid, name)
    sent = {name: eid for eid, name in TRIM_EVENTS.values()}  # 同じ名前を2つのIDにマップしない
    packets = {}
    for i, name in enumerate(WATCH_EVENTS + list(extra)):
        eid = sent.get(name, 300 + i)
        if name not in sent:
            sc.map_event(eid, name)
            packets[sc.last_packet_id()] = name
        sc.observe(GROUP_WATCH, eid)
        WATCH_IDS[eid] = name
    got, _ = sc.wait(lambda k, d: False, 1.0)
    unknown = [packets[d['send_id']] for k, d in got if k == 'EXCEPTION' and d['send_id'] in packets]
    if unknown:
        log('unknown events: %s' % unknown)
    return unknown


def record_ground(sc, path, flaps_positions):
    r = Recorder(sc, path)
    r.start()
    r.pump(2)
    r.mark('idle')
    r.pump(GROUND_IDLE_S)
    r.mark('flaps')
    for ev in [EV_FLAPS_INCR] * (flaps_positions + 1) + [EV_FLAPS_DECR] * (flaps_positions + 1):
        sc.send_event(ev)
        r.pump(STEP_S)
    for name, (eid, _ev) in TRIM_EVENTS.items():
        r.mark('trim_' + name)
        for x in (-1, 0, 1, 0):
            sc.send_event(eid, int(x * 16383))
            r.pump(STEP_S)
    r.mark('end')
    r.stop()


def record_air(sc, path):
    r = Recorder(sc, path)
    r.start()
    r.pump(2)
    r.mark('idle')
    r.pump(AIR_IDLE_S)
    r.mark('end')
    r.stop()


def record_aircraft(sc, base, title, unknown_events=()):
    d = os.path.join(OUT, slug(title))
    os.makedirs(d, exist_ok=True)
    if DEF_INFO not in sc.defs:
        for v in INFO:
            sc.add_def(DEF_INFO, *v)

    log('[%s] ground' % title)
    ground_flt = os.path.join(d, 'ground.FLT')
    msfs.flt_write(ground_flt, msfs.flt_for_aircraft(base, title))
    msfs.load_and_start(sc, ground_flt, title, log=log)
    time.sleep(5)  # 開始直後の落ち着き
    info = sc.read_once(DEF_INFO)
    log('  %s' % {k: info[k] for k in ('CATEGORY', 'ENGINE TYPE', 'DESIGN SPEED VC', 'GROUND ALTITUDE')})
    record_ground(sc, os.path.join(d, 'ground.jsonl'), _flap_positions(sc))

    log('[%s] air' % title)
    speed = info['DESIGN SPEED VC'] if 40 < info['DESIGN SPEED VC'] < 400 else 120
    alt = info['GROUND ALTITUDE'] + AIR_AGL_FT
    air_flt = os.path.join(d, 'air.FLT')
    msfs.flt_write(air_flt, msfs.flt_airborne(msfs.flt_for_aircraft(base, title), alt, speed))
    msfs.load_and_start(sc, air_flt, title, log=log)
    time.sleep(3)
    record_air(sc, os.path.join(d, 'air.jsonl'))
    pause(sc)  # 次の読み込みまでに墜落しないように

    summary = summarize_aircraft(d, info, air_setup={'altitude_ft': round(alt), 'speed_kt': round(speed)})
    summary['unknown_events'] = list(unknown_events)
    write_result(summary)
    return summary


def _flap_positions(sc):
    DEF_TMP = 8100
    if DEF_TMP not in sc.defs:
        sc.add_def(DEF_TMP, 'FLAPS NUM HANDLE POSITIONS', 'number', DT_INT32)
    v = sc.read_once(DEF_TMP)
    return int(v['FLAPS NUM HANDLE POSITIONS']) if v else 4


def pause(sc):
    if 8200 not in getattr(sc, '_mapped', set()):
        sc.map_event(8200, 'PAUSE_ON')
        sc._mapped = getattr(sc, '_mapped', set()) | {8200}
    sc.send_event(8200)


# ---------------------------------------------------------------- 要約
def _stats(rows, var):
    vals = [r['v'][var] for r in rows if var in r['v']]
    if not vals or isinstance(vals[0], str):
        return None
    deltas = [abs(b - a) for a, b in zip(vals, vals[1:]) if b != a]
    return {
        'n': len(vals),
        'changes': len(deltas),
        'min': _r(min(vals)), 'max': _r(max(vals)),
        'first': _r(vals[0]), 'last': _r(vals[-1]),
        'distinct': len(set(vals)),
        'min_step': _r(min(deltas)) if deltas else None,
    }


def _r(x):
    if isinstance(x, float):
        return float('%.6g' % x) if math.isfinite(x) else str(x)
    return x


def summarize_log(path):
    """{phase: {group: {'updates': n, 'seconds': s, 'vars': {var: stats}}}}"""
    rows, marks = [], [(0.0, 'start')]  # 最初の区切りまでは start(定数が1回だけ届く)
    for line in open(path, encoding='utf-8'):
        o = json.loads(line)
        if o.get('mark'):
            marks.append((o['t'], o['phase']))
        elif 'def' in o or 'event' in o:
            rows.append(o)
    spans = {p: (t, marks[i + 1][0] if i + 1 < len(marks) else t) for i, (t, p) in enumerate(marks)}
    out = {}
    for phase in [p for _, p in marks if p not in ('end',)]:
        out[phase] = {}
        for _gid, (g, vars_) in GROUPS.items():
            rs = [r for r in rows if r['phase'] == phase and r.get('def') == g]
            if not rs:
                continue
            out[phase][g] = {
                'updates': len(rs),
                'seconds': round(spans[phase][1] - spans[phase][0], 1),
                'vars': {v: _stats(rs, v) for v, _u, _dt in vars_},
            }
        ev = {}
        for r in rows:
            if r['phase'] == phase and 'event' in r:
                ev[r['event']] = ev.get(r['event'], 0) + 1
        if ev:
            out[phase]['trim_events'] = ev  # 起きた回数。0回のイベントは載せない
    return out


def pack_recordings(d, title, scenes=('ground', 'air')):
    """生のログから、クライアントが見ないグループと変わらなかった値を除き、圧縮して recordings/ に置く"""
    os.makedirs(RECORDINGS, exist_ok=True)
    for name in scenes:
        src = os.path.join(d, name + '.jsonl')
        if not os.path.exists(src):
            continue
        last, lines = {}, []
        for line in open(src, encoding='utf-8'):
            o = json.loads(line)
            if o.get('def') == 'flight':
                continue
            if 'def' in o:
                o['v'] = {k: v for k, v in o['v'].items() if last.get(k) != v}
                if not o['v']:
                    continue
                last.update(o['v'])
            lines.append(json.dumps(o, ensure_ascii=False) + '\n')
        with open(os.path.join(RECORDINGS, '%s_%s.jsonl.gz' % (slug(title), name)), 'wb') as f:
            f.write(gzip.compress(''.join(lines).encode('utf-8'), mtime=0))  # 中身が同じなら同じファイルになる


def summarize_aircraft(d, info, air_setup):
    pack_recordings(d, info['TITLE'])
    s = {'info': info, 'air_setup': air_setup}
    for name in ('ground', 'air'):
        p = os.path.join(d, name + '.jsonl')
        if os.path.exists(p):
            s[name] = summarize_log(p)
    return s


# ---------------------------------------------------------------- コマンド
def cmd_list(_args):
    with SimConnect() as sc:
        items = sc.enumerate_aircraft()
    os.makedirs(OUT, exist_ok=True)
    titles = sorted(set(t for t, _l in items))
    with open(os.path.join(OUT, 'aircraft.json'), 'w', encoding='utf-8') as f:
        json.dump(items, f, ensure_ascii=False, indent=1)
    flyable = [t for t in titles if 'Passive' not in t]
    log('%d liveries, %d titles, %d without "Passive" -> out/aircraft.json' % (len(items), len(titles), len(flyable)))


def load_base(sc, reuse):
    """今の(地上の)フライトを、全機体の出発点にする"""
    os.makedirs(OUT, exist_ok=True)
    base_path = os.path.join(OUT, 'base')
    if not reuse or not os.path.exists(base_path + '.FLT'):
        sc.flight_save(base_path)
        time.sleep(3)
    base = msfs.flt_read(base_path + '.FLT')
    log('base: %s at %s' % (msfs.flt_get(base, 'Sim.0', 'Sim'), msfs.flt_get(base, 'Departure', 'ICAO')))
    return base


def cmd_record(args):
    with SimConnect() as sc:
        unknown = map_events(sc)
        base = load_base(sc, args.reuse_base)
        failed = []
        for title in args.titles:
            if not args.force and os.path.exists(os.path.join(RESULTS, slug(title) + '.json')):
                log('[%s] already recorded, skipped' % title)
                continue
            try:
                record_aircraft(sc, base, title, unknown)
            except Exception as e:  # 1機の失敗で全体を止めない
                log('[%s] FAILED: %s' % (title, e))
                failed.append(title)
                if msfs.is_hung():  # 続けても全部失敗する
                    log('MSFS is not responding, stopped. Restart it and run the same command again.')
                    break
        if failed:
            log('failed: %s' % failed)
            return 1
    return 0


def cmd_watch(args):
    """トリムとレバーのKey Eventと、レバーの位置を表示し続ける。実際の操作で何が出るかを見る"""
    with SimConnect() as sc:
        map_events(sc, LEVER_EVENTS)
        for v, u, dt in GROUPS[2][1]:
            sc.add_def(2, v, u, dt)
        sc.request(2, 2, PERIOD_SIM_FRAME, FLAG_CHANGED)
        t0 = time.time()
        while time.time() - t0 < args.seconds:
            for k, d in sc.poll():
                t = time.time() - t0
                if k in ('EVENT', 'EVENT_EX1') and d['group'] == GROUP_WATCH:
                    log('%7.2f %s %s' % (t, WATCH_IDS.get(d['event']), d['data']))
                elif k == 'SIMOBJECT_DATA' and d['define'] == 2:
                    log('%7.2f propeller %.2f mixture %.2f' % ((t,) + tuple(d['values'].values())))
            time.sleep(0.005)


def write_result(s):
    os.makedirs(RESULTS, exist_ok=True)
    text = json.dumps(s, ensure_ascii=False, indent=1)
    # 入れ子の無い {...}(SimVar 1つの統計など)は1行にまとめる。1機で数百行に収まる
    text = re.sub(r'\{[^{}\[\]]*\}', lambda m: re.sub(r'\s*\n\s*', ' ', m.group(0)), text)
    with open(os.path.join(RESULTS, slug(s['info']['TITLE']) + '.json'), 'w', encoding='utf-8', newline='\r\n') as f:
        f.write(text + '\n')


def cmd_summarize(_args):
    rows = []
    for fn in sorted(os.listdir(RESULTS)):
        if not fn.endswith('.json'):
            continue
        s = json.load(open(os.path.join(RESULTS, fn), encoding='utf-8'))
        d = os.path.join(OUT, fn[:-5])
        if os.path.isdir(d):  # 生ログが手元にあれば、要約を作り直す(要約の形を変えたとき用)
            s = dict(s, **summarize_aircraft(d, s['info'], s['air_setup']))
            write_result(s)
        rows.append(s)
    lines = ['| 機体 | 種別 | フラップ段数 | エレベータートリム範囲 | 地上: フラップ角の変化/秒 | 空中: AP | 空中: フラップ角の変化/秒 | 空中: エレベータートリムの変化/秒 | 空中: トリム操作のKey Event |',
             '|---|---|---|---|---|---|---|---|---|']
    for s in rows:
        i = s['info']
        # 定数は記録の最初(start)に1回だけ届く
        wc = s.get('ground', {}).get('start', {}).get('wing_const', {}).get('vars', {})

        def rate(where, var):
            idle = s.get(where, {}).get('idle')
            if idle is None:
                return '-'  # その場面を記録していない
            g = idle.get('wing_var')
            if not g or not g['vars'].get(var) or g['vars'][var]['changes'] == 0:
                return '0'  # 届かなかった、または届いても変わらなかった
            return '%.1f' % (g['vars'][var]['changes'] / max(g['seconds'], 1))

        def air_ap():
            # 空中に置いたときのAP(FLIGHT_CRUISE で入ることがある)。トリムが動く理由になる
            a = s.get('air', {})
            m = (a.get('start', {}).get('ap_mode') or a.get('idle', {}).get('ap_mode') or {}).get('vars', {})
            on = [k.replace('AUTOPILOT ', '') for k, v in m.items() if v and v['max']]
            return ', '.join(on) if on else '切'

        def air_events():
            a = s.get('air')
            if a is None or 'unknown_events' not in s:
                return '-'  # イベントを見ていなかった頃の記録
            ev = a.get('idle', {}).get('trim_events', {})
            return ', '.join('%s %d' % kv for kv in ev.items()) if ev else '0'
        rng = '%s〜%s' % (wc.get('ELEVATOR TRIM MIN', {}).get('min'), wc.get('ELEVATOR TRIM MAX', {}).get('max')) if wc else '-'
        nflaps = wc.get('FLAPS NUM HANDLE POSITIONS', {}).get('max', '-') if wc else '-'
        lines.append('| %s | %s | %s | %s | %s | %s | %s | %s | %s |' % (
            i['TITLE'], i['CATEGORY'], nflaps, rng,
            rate('ground', 'TRAILING EDGE FLAPS LEFT ANGLE'), air_ap(), rate('air', 'TRAILING EDGE FLAPS LEFT ANGLE'),
            rate('air', 'ELEVATOR TRIM POSITION'), air_events()))
    path = os.path.join(RESULTS, 'README.md')
    with open(path, 'w', encoding='utf-8', newline='\r\n') as f:
        f.write('# 機体ごとの記録の一覧\n\n`survey.py summarize` が生成する。手で編集しない。\n'
                '「変化/秒」は何も触らない間に値が変わった回数。0なら止まっている。\n\n')
        f.write('\n'.join(lines) + '\n')
    log('wrote %s (%d aircraft)' % (path, len(rows)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('list').set_defaults(func=cmd_list)
    p = sub.add_parser('record')
    p.add_argument('titles', nargs='+', help='機体名(list の出力の TITLE)')
    p.add_argument('--reuse-base', action='store_true', help='out/base.FLT を作り直さずに使う')
    p.add_argument('--force', action='store_true', help='記録済みの機体も取り直す')
    p.set_defaults(func=cmd_record)
    p = sub.add_parser('watch')
    p.add_argument('--seconds', type=float, default=60)
    p.set_defaults(func=cmd_watch)
    sub.add_parser('summarize').set_defaults(func=cmd_summarize)
    args = ap.parse_args()
    return args.func(args) or 0


if __name__ == '__main__':
    sys.exit(main())
