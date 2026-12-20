"""滑走路から離陸し、上昇・巡航・降下までを操縦しながら、survey.py と同じ記録を取る。

使い方(survey.py record と同じく、MSFSを地上で操作できる状態にしてから):
  uv run --no-project python fly.py "Cirrus SR22T"
  uv run --no-project python fly.py --reuse-base "Cirrus SR22T" "C172SP G1000 Passengers"

操縦はSimConnectのイベントで行う。Ready to fly を押す瞬間だけMSFSが前面に出る。
記録は recordings/<機体>_flight.jsonl.gz。操縦の様子は out/<機体>/flight.csv(調整用)。
着陸はせず、降下したところでポーズして終わる。
"""
import argparse
import csv
import math
import os
import sys
import time

import msfs
import survey
from simconnect import DT_FLOAT64, PERIOD_SIM_FRAME, SimConnect

# 機体ごとの操縦の定数。速度はIAS[kt]
PROFILES = {
    'Cirrus SR22T': dict(vr=78, climb=115, flaps=1, cruise_throttle=75, climb_fpm=700),
    'C172SP G1000 Passengers': dict(vr=55, climb=80, flaps=0, cruise_throttle=80, climb_fpm=500),
    'Beechcraft Bonanza': dict(vr=75, climb=105, flaps=1, cruise_throttle=75, climb_fpm=700, gear=True),
}
CRUISE_AGL_FT = 3500
DESCENT_FT = 1000  # 巡航からどれだけ降りるか

KEY_IDS = {}  # Key Event名 -> イベントID。接続の間は変えられないので、全機体で共有する
DEF_STATE = 9200
STATE = [('lat', 'PLANE LATITUDE', 'degrees'), ('lon', 'PLANE LONGITUDE', 'degrees'),
         ('alt', 'INDICATED ALTITUDE', 'feet'), ('agl', 'PLANE ALT ABOVE GROUND', 'feet'),
         ('ias', 'AIRSPEED INDICATED', 'knots'), ('vs', 'VERTICAL SPEED', 'feet per minute'),
         ('pitch', 'PLANE PITCH DEGREES', 'degrees'), ('bank', 'PLANE BANK DEGREES', 'degrees'),
         ('hdg', 'PLANE HEADING DEGREES TRUE', 'degrees'), ('mag', 'PLANE HEADING DEGREES MAGNETIC', 'degrees'),
         ('q', 'ROTATION VELOCITY BODY X', 'degrees per second'), ('p', 'ROTATION VELOCITY BODY Z', 'degrees per second'),
         ('r', 'ROTATION VELOCITY BODY Y', 'degrees per second'), ('ground', 'SIM ON GROUND', 'Bool'),
         ('yoke_x', 'YOKE X POSITION', 'position'), ('yoke_y', 'YOKE Y POSITION', 'position'),
         ('rudder', 'RUDDER PEDAL POSITION', 'position'), ('thr', 'GENERAL ENG THROTTLE LEVER POSITION:1', 'percent'),
         ('mix', 'GENERAL ENG MIXTURE LEVER POSITION:1', 'percent'), ('prop', 'GENERAL ENG PROPELLER LEVER POSITION:1', 'percent'),
         ('trim', 'ELEVATOR TRIM POSITION', 'degrees'), ('ap', 'AUTOPILOT MASTER', 'Bool'),
         ('brake', 'BRAKE PARKING POSITION', 'Bool'), ('eng', 'GENERAL ENG COMBUSTION:1', 'Bool')]


class Abort(RuntimeError):
    pass


def clamp(x, lo, hi):
    return max(lo, min(hi, x))


def angle(x):
    """-180〜180度に直す"""
    return (x + 180) % 360 - 180


class Flight:
    """状態を毎フレーム受け取り、操縦(control)を呼びながら記録する。"""

    def __init__(self, sc, rec, csv_path):
        self.sc, self.rec = sc, rec
        self.s = None
        self.control = None  # 毎フレーム呼ぶ操縦。None なら手を離す
        self.sign = {'pitch': 1, 'roll': 1, 'yaw': 1}
        self.trim_i = self.roll_i = 0.0
        self.last_trim = 0.0
        self.cmd = {'pitch': 0.0, 'roll': 0.0, 'yaw': 0.0}
        self.airborne = False
        if DEF_STATE not in sc.defs:
            for _k, name, unit in STATE:
                sc.add_def(DEF_STATE, name, unit, DT_FLOAT64)
        self.f = open(csv_path, 'w', encoding='utf-8', newline='')
        self.csv = csv.writer(self.f)
        self.csv.writerow(['t', 'phase'] + [k for k, _n, _u in STATE] + ['c_pitch', 'c_roll', 'c_yaw'])
        self.last_csv = 0.0
        sc.request(DEF_STATE, DEF_STATE, PERIOD_SIM_FRAME)

    def close(self):
        self.sc.request(DEF_STATE, DEF_STATE, 0)
        self.f.close()

    def key(self, name, data=0):
        if name not in KEY_IDS:
            KEY_IDS[name] = 400 + len(KEY_IDS)
            self.sc.map_event(KEY_IDS[name], name)
        self.sc.send_event(KEY_IDS[name], int(data))

    def run(self, seconds, until=None):
        """seconds 秒、または until(状態) が真になるまで飛ぶ。真になったら True"""
        end = time.time() + seconds
        while time.time() < end:
            fresh = False
            for k, d in self.sc.poll():
                self.rec.handle(k, d)
                if k == 'SIMOBJECT_DATA' and d['define'] == DEF_STATE:
                    v = d['values']
                    self.s = {key: v[name] for key, name, _u in STATE}
                    self.s['pitch'] *= -1  # シムは機首下げが正、左バンクが正。人の感覚(機首上げ・右が正)に直す
                    self.s['bank'] *= -1
                    self.s['q'] *= -1
                    fresh = True
            if fresh:
                self._guard()
                if self.control:
                    self.control(self.s)
                self._log()
                if until and until(self.s):
                    return True
            time.sleep(0.005)
        return False

    def need(self, seconds, until, what):
        if not self.run(seconds, until):
            raise Abort('%s: not reached in %ds (%s)' % (what, seconds, self.brief()))

    def brief(self):
        s = self.s
        return 'alt %.0f agl %.0f ias %.0f vs %.0f pitch %.1f bank %.1f mag %.0f thr %.0f mix %.1f ap %d' % (
            s['alt'], s['agl'], s['ias'], s['vs'], s['pitch'], s['bank'], s['mag'], s['thr'], s['mix'], s['ap'])

    def _guard(self):
        s = self.s
        if s['agl'] > 300:
            self.airborne = True
        if abs(s['bank']) > 50 or abs(s['pitch']) > 30:
            raise Abort('attitude: ' + self.brief())
        if self.airborne and s['agl'] < 150:
            raise Abort('too low: ' + self.brief())

    def _log(self):
        now = time.time()
        if now - self.last_csv > 0.2:
            self.last_csv = now
            self.csv.writerow([self.rec.now(), self.rec.phase] + ['%.6g' % self.s[k] for k, _n, _u in STATE]
                              + ['%.3f' % self.cmd[a] for a in ('pitch', 'roll', 'yaw')])

    # ---- 舵。-1〜1、機首上げ・右が正 ----
    AXES = {'pitch': 'AXIS_ELEVATOR_SET', 'roll': 'AXIS_AILERONS_SET', 'yaw': 'AXIS_RUDDER_SET'}

    def stick(self, axis, x):
        x = clamp(x, -1, 1)
        self.cmd[axis] = x
        self.key(self.AXES[axis], self.sign[axis] * x * 16383)

    def probe_signs(self):
        """各軸を動かして、どちらが正かを操縦桿の位置から調べる(停止中に呼ぶ)"""
        for axis, pos in (('pitch', 'yoke_y'), ('roll', 'yoke_x'), ('yaw', 'rudder')):
            self.sign[axis] = 1
            self.stick(axis, 0)
            self.run(0.5)
            before = self.s[pos]
            self.stick(axis, 0.5)
            self.run(0.7)
            moved = self.s[pos] - before
            self.stick(axis, 0)
            self.run(0.5)
            if abs(moved) < 0.05:
                raise Abort('%s does not move (%.3f)' % (axis, moved))
            self.sign[axis] = 1 if moved > 0 else -1
        survey.log('    signs: %s' % self.sign)

    def throttle(self, percent):
        self.key('THROTTLE_SET', percent / 100 * 16383)

    def hold(self, pitch, bank=0.0, trim=True):
        """姿勢を保つ。pitch は値か、状態から目標を返す関数"""
        def f(s):
            target = pitch(s) if callable(pitch) else pitch
            e = clamp(target - s['pitch'], -8, 8)
            self.trim_i = clamp(self.trim_i + e * 0.0008, -0.6, 0.6)
            self.stick('pitch', 0.045 * e - 0.03 * s['q'] + self.trim_i)
            b = angle(bank - s['bank'])
            self.roll_i = clamp(self.roll_i + b * 0.0004, -0.2, 0.2)
            self.stick('roll', 0.02 * b - 0.012 * s['p'] + self.roll_i)
            self.stick('yaw', 0)
            # 舵を持ち続けている分を、人と同じようにトリムで抜く
            now = time.time()
            if trim and abs(self.trim_i) > 0.04 and now - self.last_trim > 0.25:
                self.last_trim = now
                self.key('ELEV_TRIM_UP' if self.trim_i > 0 else 'ELEV_TRIM_DN')
                self.trim_i -= math.copysign(0.01, self.trim_i)
        return f

    def release(self):
        self.control = None
        for axis in self.AXES:
            self.stick(axis, 0)


def takeoff_roll(fl, hdg0, lat0, lon0):
    """滑走路の中心線を保つ"""
    def f(s):
        dn = (s['lat'] - lat0) * 60 * 6076
        de = (s['lon'] - lon0) * 60 * 6076 * math.cos(math.radians(lat0))
        h = math.radians(hdg0)
        off = de * math.cos(h) - dn * math.sin(h)  # 中心線から右へのずれ[ft]
        e = angle(hdg0 - clamp(off * 0.08, -5, 5) - s['hdg'])
        gain = 0.12 if s['ias'] < 40 else 0.07
        fl.stick('yaw', gain * e - 0.05 * s['r'])
        fl.stick('roll', -0.02 * s['bank'])
        fl.stick('pitch', 0)
    return f


def fly(fl, p):
    r, log = fl.rec, survey.log
    fl.run(2)
    if not fl.s['eng']:
        raise Abort('the engine is not running')
    fl.probe_signs()

    r.mark('preflight')
    tower, departure, vor = 118100000, 126000000, 112200000  # Hz。羽田のタワー、デパーチャー、VOR(HME)
    for name, data in (('COM_STBY_RADIO_SET_HZ', tower), ('COM1_RADIO_SWAP', 0), ('COM_STBY_RADIO_SET_HZ', departure),
                       ('NAV1_STBY_SET_HZ', vor), ('NAV1_RADIO_SWAP', 0)):
        fl.key(name, data)
        fl.run(1.5)
    for _ in range(p['flaps']):
        fl.key('FLAPS_INCR')
        fl.run(3)
    for name in ('ELEV_TRIM_UP',) * 5 + ('ELEV_TRIM_DN',) * 5:
        fl.key(name)
        fl.run(0.3)
    cruise = round((fl.s['alt'] + CRUISE_AGL_FT) / 500) * 500
    fl.key('AP_ALT_VAR_SET_ENGLISH', cruise)
    fl.run(1.5)
    fl.key('HEADING_BUG_SET', round(fl.s['mag']))
    fl.run(1.5)

    r.mark('takeoff')
    hdg0, lat0, lon0 = fl.s['hdg'], fl.s['lat'], fl.s['lon']
    if fl.s['brake']:
        fl.key('PARKING_BRAKES')
        fl.run(0.5)
    fl.control = takeoff_roll(fl, hdg0, lat0, lon0)
    for pct in (30, 60, 100):
        fl.throttle(pct)
        fl.run(1.5)
    fl.need(60, lambda s: s['ias'] > p['vr'], 'rotation speed')
    log('      rotate: ' + fl.brief())
    fl.control = fl.hold(8, trim=False)
    fl.need(25, lambda s: s['agl'] > 100 and s['vs'] > 100, 'lift off')
    log('      airborne: ' + fl.brief())

    r.mark('climb')
    if p.get('gear'):
        fl.key('GEAR_UP')
    climb = fl.hold(lambda s: clamp(6 + 0.25 * (s['ias'] - p['climb']), 2, 11))
    fl.control = climb
    fl.need(90, lambda s: s['agl'] > 600, '600 ft')
    for _ in range(p['flaps']):
        fl.key('FLAPS_DECR')
        fl.run(3)
    fl.key('COM1_RADIO_SWAP')  # デパーチャーへ
    fl.need(90, lambda s: s['agl'] > 1200, '1200 ft')
    fl.run(10)
    log('      trimmed: ' + fl.brief())

    if fl.s['ap']:
        raise Abort('the autopilot is already on')
    fl.release()
    fl.key('AP_MASTER')
    fl.run(1.5)
    if not fl.s['ap']:
        raise Abort('the autopilot did not engage')
    fl.key('AP_HDG_HOLD')
    fl.run(1)
    fl.key('AP_VS_HOLD')
    fl.run(1)
    for fpm in range(100, p['climb_fpm'] + 1, 100):
        fl.key('AP_VS_VAR_SET_ENGLISH', fpm)
        fl.run(0.4)
    log('      ap climb: ' + fl.brief())
    r.mark('idle_climb')
    fl.run(75)
    log('      ' + fl.brief())

    r.mark('turn')
    bug = round(fl.s['mag'])
    for i in range(1, 9):  # 右へ80度
        fl.key('HEADING_BUG_SET', (bug + i * 10) % 360)
        fl.run(0.5)
    fl.run(25)
    fl.need(420, lambda s: abs(s['alt'] - cruise) < 100, 'cruise altitude')
    log('      level: ' + fl.brief())
    r.mark('idle_cruise')
    fl.run(45)

    r.mark('power')
    for pct in (90, 80, p['cruise_throttle']):
        fl.throttle(pct)
        fl.run(4)
    r.mark('idle_power')
    fl.run(45)
    log('      ' + fl.brief())

    r.mark('levers')
    mix, prop = fl.s['mix'], fl.s['prop']
    for x in (mix - 3, mix - 6, mix):
        fl.key('MIXTURE_SET', clamp(x, 0, 100) / 100 * 16383)
        fl.run(3)
        log('      mixture set %.1f -> %.1f' % (x, fl.s['mix']))
    for x in (prop - 5, prop - 10, prop):
        fl.key('PROP_PITCH_SET', clamp(x, 0, 100) / 100 * 16383)
        fl.run(3)
        log('      propeller set %.1f -> %.1f' % (x, fl.s['prop']))

    r.mark('nav')
    for name, data in (('VOR1_SET', 360), ('VOR1_SET', 270), ('AP_NAV1_HOLD', 0)):
        fl.key(name, data)
        fl.run(3)
    fl.run(10)
    fl.key('AP_HDG_HOLD')
    fl.run(3)

    r.mark('descent')
    fl.key('AP_ALT_VAR_SET_ENGLISH', cruise - DESCENT_FT)
    fl.run(1.5)
    fl.key('AP_VS_HOLD')
    fl.run(1)
    for fpm in range(-100, -501, -100):
        fl.key('AP_VS_VAR_SET_ENGLISH', fpm)
        fl.run(0.4)
    fl.throttle(p['cruise_throttle'] - 20)
    fl.run(2)
    r.mark('idle_descent')
    fl.run(75)
    log('      ' + fl.brief())
    r.mark('end')


def fly_aircraft(sc, base, title):
    d = os.path.join(survey.OUT, survey.slug(title))
    os.makedirs(d, exist_ok=True)
    flt = os.path.join(d, 'ground.FLT')
    msfs.flt_write(flt, msfs.flt_for_aircraft(base, title))
    survey.log('[%s] flight' % title)
    msfs.load_and_start(sc, flt, title, log=survey.log)
    time.sleep(5)
    rec = survey.Recorder(sc, os.path.join(d, 'flight.jsonl'))
    fl = Flight(sc, rec, os.path.join(d, 'flight.csv'))
    rec.start()
    try:
        fly(fl, PROFILES[title])
        ok = True
    except Abort as e:
        survey.log('  ABORT in %s: %s' % (rec.phase, e))
        ok = False
    finally:
        fl.release()
        survey.pause(sc)
        fl.close()
        rec.stop()
    if ok:  # 途中でやめた記録は残さない
        survey.pack_recordings(d, title, ('flight',))
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('titles', nargs='+', choices=sorted(PROFILES), metavar='title', help=', '.join(sorted(PROFILES)))
    ap.add_argument('--reuse-base', action='store_true', help='out/base.FLT を作り直さずに使う')
    args = ap.parse_args()
    with SimConnect() as sc:
        survey.map_events(sc, survey.LEVER_EVENTS)
        KEY_IDS.update({n: i for i, n in survey.WATCH_IDS.items()})
        base = survey.load_base(sc, args.reuse_base)
        return 0 if all([fly_aircraft(sc, base, t) for t in args.titles]) else 1


if __name__ == '__main__':
    sys.exit(main())
