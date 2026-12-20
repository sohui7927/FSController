"""MSFS 2024 を外から操作する部分: 機体の切り替え(FLTの書き換え)と「Ready to fly」。

分かっている癖(2026-12-13 に確認):
- 機体の切り替えは、今のフライトを FlightSave したFLTの `[Sim.0] Sim=` だけを書き換えて
  FlightLoad する。節を削って小さくしたFLTは、同じ機体でも読み込まれない。
- FlightLoad の後は「Ready to fly」の待機になる。待機中は CAMERA STATE が16、
  開始後はコックピットの2になる。Pause_EX1 は待機中でも0のことがあり、判定に使えない。
- 「Ready to fly」は PostMessage では押せない(MSFSは実際の入力しか読まない)。
  MSFSを一瞬前面に出し、SendInput で A → スペース を送り、元のウィンドウに戻す。
- 空中に置くには `[SimVars.0]` の高度・速度・SimOnGround=False に加えて
  `[FreeFlight] FirstFlightState=FLIGHT_CRUISE` が要る。PREFLIGHT_HOLDSHORT のままだと
  MSFSが地上へ置き直す。
"""
import ctypes as C
import ctypes.wintypes as W
import re
import time

from simconnect import DT_FLOAT64, DT_INT32, DT_STRING256, PERIOD_SECOND

CAMERA_WAITING = 16  # Ready to fly の待機中
WINDOW_TITLE = 'Microsoft Flight Simulator 2024'

# ---------------------------------------------------------------- FLT
def flt_read(path):
    return open(path, encoding='mbcs', errors='replace').read()


def flt_write(path, text):
    open(path, 'w', encoding='mbcs', errors='replace').write(text)


def flt_set(text, section, key, value):
    """[section] の key=value を書き換える(無ければ節の先頭に足す)。"""
    m = re.search(r'(?ms)^\[%s\]\n(.*?)(?=^\[|\Z)' % re.escape(section), text)
    if not m:
        raise ValueError('no [%s] in FLT' % section)
    body = m.group(1)
    line = '%s=%s' % (key, value)
    if re.search(r'(?m)^%s=' % re.escape(key), body):
        body = re.sub(r'(?m)^%s=.*$' % re.escape(key), lambda _: line, body, count=1)
    else:
        body = line + '\n' + body
    return text[:m.start(1)] + body + text[m.end(1):]


def flt_get(text, section, key):
    m = re.search(r'(?ms)^\[%s\]\n(.*?)(?=^\[|\Z)' % re.escape(section), text)
    if not m:
        return None
    k = re.search(r'(?m)^%s=(.*)$' % re.escape(key), m.group(1))
    return k.group(1) if k else None


def flt_for_aircraft(base, title, livery=None):
    """base(FlightSaveしたFLT)の機体だけを title に替える。"""
    t = flt_set(base, 'Sim.0', 'Sim', title)
    if livery:
        t = flt_set(t, 'Sim.0', 'Livery', livery)
    else:
        t = re.sub(r'(?m)^Livery=.*\n', '', t, count=1)  # 元の機体のリバリーは新しい機体に無い
    return t


def flt_airborne(text, altitude_ft, speed_kt):
    t = flt_set(text, 'SimVars.0', 'Altitude', '+%09.2f' % altitude_ft)
    t = flt_set(t, 'SimVars.0', 'SimOnGround', 'False')
    t = flt_set(t, 'SimVars.0', 'ZVelBodyAxis', '%.3f' % (speed_kt * 1.68781))  # ft/s
    t = flt_set(t, 'SimVars.0', 'Pitch', '0')
    t = flt_set(t, 'SimVars.0', 'Bank', '0')
    return flt_set(t, 'FreeFlight', 'FirstFlightState', 'FLIGHT_CRUISE')


# ---------------------------------------------------------------- Ready to fly
_u = C.WinDLL('user32', use_last_error=True)


class _KEYBDINPUT(C.Structure):
    _fields_ = [('wVk', W.WORD), ('wScan', W.WORD), ('dwFlags', W.DWORD),
                ('time', W.DWORD), ('dwExtraInfo', C.c_size_t)]


class _INPUTUNION(C.Union):
    _fields_ = [('ki', _KEYBDINPUT), ('pad', C.c_byte * 32)]


class _INPUT(C.Structure):
    _fields_ = [('type', W.DWORD), ('u', _INPUTUNION)]


def find_window():
    found = []

    @C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
    def cb(h, _l):
        n = _u.GetWindowTextLengthW(h)
        if n:
            buf = C.create_unicode_buffer(n + 1)
            _u.GetWindowTextW(h, buf, n + 1)
            if buf.value.startswith(WINDOW_TITLE):
                found.append(h)
        return True

    _u.EnumWindows(cb, 0)
    return found[0] if found else None


def is_hung():
    h = find_window()
    return h is None or bool(_u.IsHungAppWindow(h))


def _key(vk, up):
    KEYEVENTF_KEYUP, KEYEVENTF_SCANCODE = 0x2, 0x8
    sc = _u.MapVirtualKeyW(vk, 0)
    i = _INPUT(1, _INPUTUNION(ki=_KEYBDINPUT(0, sc, KEYEVENTF_SCANCODE | (KEYEVENTF_KEYUP if up else 0), 0, 0)))
    _u.SendInput(1, C.byref(i), C.sizeof(_INPUT))


def _bring_front(h):
    # 裏のプロセスからの SetForegroundWindow は拒否されることがあるので、ALTを空押ししてから呼ぶ
    _u.keybd_event(0x12, 0, 0, 0)
    _u.keybd_event(0x12, 0, 2, 0)
    _u.ShowWindow(h, 9)  # SW_RESTORE
    _u.SetForegroundWindow(h)


def press_ready_to_fly():
    """MSFSを一瞬前面に出して A → スペース を送り、元のウィンドウに戻す。前面にいた秒数を返す。"""
    h = find_window()
    if not h:
        raise RuntimeError('MSFS window not found')
    prev = _u.GetForegroundWindow()
    t0 = time.time()
    _bring_front(h)
    time.sleep(0.25)
    if _u.GetForegroundWindow() != h:
        raise RuntimeError('could not bring MSFS to the front')
    for vk in (ord('A'), 0x20):
        _key(vk, False)
        time.sleep(0.12)
        _key(vk, True)
        time.sleep(0.2)
    if prev and prev != h:
        _bring_front(prev)
    return time.time() - t0


# ---------------------------------------------------------------- 状態の確認
DEF_STATE = 9000


def define_state(sc):
    sc.add_def(DEF_STATE, 'TITLE', None, DT_STRING256)
    sc.add_def(DEF_STATE, 'CAMERA STATE', 'number', DT_INT32)
    sc.add_def(DEF_STATE, 'SIM ON GROUND', 'Bool', DT_INT32)
    sc.add_def(DEF_STATE, 'PLANE ALTITUDE', 'feet', DT_FLOAT64)
    sc.add_def(DEF_STATE, 'AIRSPEED INDICATED', 'knots', DT_FLOAT64)
    sc.subscribe(DEF_STATE, 'AircraftLoaded')


def load_and_start(sc, path, title, log=print, wait_ready_s=15, timeout=240):
    """FLTを読み込み、Ready to fly を押して、物理演算が動き出すまで待つ。

    待機の判定: 機体の読み込み(AircraftLoaded)の後、CAMERA STATE=16 が wait_ready_s 秒続く。
    開始の判定: CAMERA STATE が16以外になり、高度の値が動いている。
    """
    if DEF_STATE not in sc.defs:
        define_state(sc)
    t0 = time.time()
    sc.flight_load(path)
    sc.request(DEF_STATE, DEF_STATE, PERIOD_SECOND)
    loaded = False
    since_waiting = cam = None
    pressed = tried = 0
    prev_alt = None
    try:
        while time.time() - t0 < timeout:
            for k, d in sc.poll():
                now = time.time() - t0
                if k == 'EVENT_FILENAME' and d['event'] == DEF_STATE:
                    loaded = True
                    log('  %5.1fs aircraft loaded' % now)
                if k != 'SIMOBJECT_DATA' or d['define'] != DEF_STATE:
                    continue
                v = d['values']
                cam, alt = v['CAMERA STATE'], v['PLANE ALTITUDE']
                if cam == CAMERA_WAITING:
                    since_waiting = since_waiting or now
                    if loaded and now - since_waiting > wait_ready_s and (tried == 0 or now - tried > 20):
                        if v['TITLE'] != title:
                            raise RuntimeError('loaded %r, expected %r' % (v['TITLE'], title))
                        tried = now
                        try:
                            took = press_ready_to_fly()
                        except RuntimeError as e:  # 前面に出せないことがある。20秒後に押し直す
                            log('  %5.1fs %s' % (now, e))
                            continue
                        pressed = now
                        log('  %5.1fs pressed Ready to fly (MSFS in front for %.2fs)' % (now, took))
                else:
                    since_waiting = None
                    if pressed and prev_alt is not None and alt != prev_alt:
                        log('  %5.1fs started: camera=%d alt=%.0fft ias=%.0fkt' % (now, cam, alt, v['AIRSPEED INDICATED']))
                        return v
                prev_alt = alt
            time.sleep(0.1)
    finally:
        sc.request(DEF_STATE, DEF_STATE, 0)  # PERIOD_NEVER
    raise RuntimeError('did not start within %ds (camera=%s)' % (timeout, cam))
