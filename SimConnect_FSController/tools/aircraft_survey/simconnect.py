"""SimConnect.dll を ctypes で呼ぶ最小限のラッパー。

PC側クライアント(C++)とは独立。MSFS 2024 SDK の SimConnect.dll を直接読み込む。
DLLの場所は環境変数 MSFS2024_SDK(SDKインストーラーが設定する)から引く。
"""
import ctypes as C
import ctypes.wintypes as W
import os
import struct
import time

SDK = os.environ.get('MSFS2024_SDK', r'D:\MSFS 2024 SDK' + '\\')
DLL_PATH = os.path.join(SDK, 'SimConnect SDK', 'lib', 'SimConnect.dll')

# SIMCONNECT_RECV_ID。SimConnect.h の列挙順そのまま。
# PICK は ENABLE_SIMCONNECT_EXPERIMENTAL のときだけ定義されるので数えない(数えると27以降が1ずれる)
RECV_ID = {
    0: 'NULL', 1: 'EXCEPTION', 2: 'OPEN', 3: 'QUIT', 4: 'EVENT',
    5: 'EVENT_OBJECT_ADDREMOVE', 6: 'EVENT_FILENAME', 7: 'EVENT_FRAME',
    8: 'SIMOBJECT_DATA', 9: 'SIMOBJECT_DATA_BYTYPE', 15: 'SYSTEM_STATE',
    27: 'EVENT_EX1', 38: 'ENUMERATE_SIMOBJECT_AND_LIVERY_LIST',
}

DT_INT32, DT_INT64, DT_FLOAT32, DT_FLOAT64 = 1, 2, 3, 4
DT_STRING256 = 9
DT_SIZE = {DT_INT32: 4, DT_INT64: 8, DT_FLOAT32: 4, DT_FLOAT64: 8, DT_STRING256: 256}
DT_FMT = {DT_INT32: '<i', DT_INT64: '<q', DT_FLOAT32: '<f', DT_FLOAT64: '<d'}

PERIOD_NEVER, PERIOD_ONCE, PERIOD_SIM_FRAME, PERIOD_SECOND = 0, 1, 3, 4
GROUP_PRIORITY_HIGHEST = 1
FLAG_CHANGED = 1
OBJECT_ID_USER = 0
SIMOBJECT_TYPE_USER = 0


class SimConnectError(RuntimeError):
    pass


class SimConnect:
    def __init__(self, name='FSController aircraft survey'):
        self.dll = C.WinDLL(DLL_PATH)
        self._argtypes()
        self.h = W.HANDLE()
        hr = self.dll.SimConnect_Open(C.byref(self.h), name.encode(), None, 0, None, 0)
        if hr != 0:
            raise SimConnectError('SimConnect_Open failed: 0x%08x (is MSFS running?)' % (hr & 0xffffffff))
        self.defs = {}  # define_id -> [(name, unit, dtype)]
        self.wait(lambda k, d: k == 'OPEN', 5)

    def _argtypes(self):
        d = self.dll
        d.SimConnect_AddToDataDefinition.argtypes = [
            W.HANDLE, W.DWORD, C.c_char_p, C.c_char_p, W.DWORD, C.c_float, W.DWORD]
        d.SimConnect_RequestDataOnSimObject.argtypes = [
            W.HANDLE, W.DWORD, W.DWORD, W.DWORD, W.DWORD, W.DWORD, W.DWORD, W.DWORD, W.DWORD]
        d.SimConnect_TransmitClientEvent.argtypes = [W.HANDLE, W.DWORD, W.DWORD, W.DWORD, W.DWORD, W.DWORD]
        d.SimConnect_MapClientEventToSimEvent.argtypes = [W.HANDLE, W.DWORD, C.c_char_p]
        d.SimConnect_SubscribeToSystemEvent.argtypes = [W.HANDLE, W.DWORD, C.c_char_p]
        d.SimConnect_RequestSystemState.argtypes = [W.HANDLE, W.DWORD, C.c_char_p]
        d.SimConnect_EnumerateSimObjectsAndLiveries.argtypes = [W.HANDLE, W.DWORD, W.DWORD]
        d.SimConnect_FlightSave.argtypes = [W.HANDLE, C.c_char_p, C.c_char_p, C.c_char_p, W.DWORD]
        d.SimConnect_FlightLoad.argtypes = [W.HANDLE, C.c_char_p]
        d.SimConnect_ClearDataDefinition.argtypes = [W.HANDLE, W.DWORD]
        d.SimConnect_AddClientEventToNotificationGroup.argtypes = [W.HANDLE, W.DWORD, W.DWORD, W.BOOL]
        d.SimConnect_SetNotificationGroupPriority.argtypes = [W.HANDLE, W.DWORD, W.DWORD]
        d.SimConnect_GetLastSentPacketID.argtypes = [W.HANDLE, C.POINTER(W.DWORD)]

    def close(self):
        self.dll.SimConnect_Close(self.h)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    @staticmethod
    def _check(hr, what):
        if hr != 0:
            raise SimConnectError('%s failed: 0x%08x' % (what, hr & 0xffffffff))

    # ---- データ定義と要求 ----
    def add_def(self, define_id, name, unit, dtype=DT_FLOAT64):
        self._check(self.dll.SimConnect_AddToDataDefinition(
            self.h, define_id, name.encode(), unit.encode() if unit else None, dtype, 0.0, 0xffffffff),
            'AddToDataDefinition ' + name)
        self.defs.setdefault(define_id, []).append((name, unit, dtype))

    def clear_def(self, define_id):
        self._check(self.dll.SimConnect_ClearDataDefinition(self.h, define_id), 'ClearDataDefinition')
        self.defs.pop(define_id, None)

    def request(self, req_id, define_id, period, flags=0, obj=OBJECT_ID_USER):
        self._check(self.dll.SimConnect_RequestDataOnSimObject(
            self.h, req_id, define_id, obj, period, flags, 0, 0, 0), 'RequestDataOnSimObject')

    def read_once(self, define_id, timeout=5.0):
        """定義 define_id を1回だけ読む。読めなければ None。"""
        self.request(define_id, define_id, PERIOD_ONCE)
        _, m = self.wait(lambda k, d: k == 'SIMOBJECT_DATA' and d['define'] == define_id, timeout)
        return m[1]['values'] if m else None

    # ---- イベント ----
    def map_event(self, event_id, name):
        self._check(self.dll.SimConnect_MapClientEventToSimEvent(self.h, event_id, name.encode()), 'MapEvent ' + name)

    def send_event(self, event_id, data=0):
        # GroupID に最高優先度を渡し、GROUPID_IS_PRIORITY(0x10) で優先度として解釈させる
        self._check(self.dll.SimConnect_TransmitClientEvent(
            self.h, OBJECT_ID_USER, event_id, data & 0xffffffff, 1, 0x10), 'TransmitClientEvent')

    def observe(self, group_id, event_id):
        """マップ済みのイベントが(誰が出したものでも)起きたら EVENT で届くようにする。横取りはしない。"""
        self._check(self.dll.SimConnect_AddClientEventToNotificationGroup(self.h, group_id, event_id, False), 'AddToGroup')
        self._check(self.dll.SimConnect_SetNotificationGroupPriority(self.h, group_id, GROUP_PRIORITY_HIGHEST), 'GroupPriority')

    def last_packet_id(self):
        """直前に送った要求の番号。EXCEPTION の send_id と突き合わせて、どの要求が失敗したかを知る。"""
        n = W.DWORD()
        self._check(self.dll.SimConnect_GetLastSentPacketID(self.h, C.byref(n)), 'GetLastSentPacketID')
        return n.value

    def subscribe(self, event_id, name):
        self._check(self.dll.SimConnect_SubscribeToSystemEvent(self.h, event_id, name.encode()), 'Subscribe ' + name)

    def request_system_state(self, req_id, name):
        self._check(self.dll.SimConnect_RequestSystemState(self.h, req_id, name.encode()), 'RequestSystemState')

    # ---- 機体一覧とフライト ----
    def enumerate_aircraft(self, req_id=900, timeout=60.0):
        """操縦できる機体(USER)とリバリーの組を全部返す。"""
        self._check(self.dll.SimConnect_EnumerateSimObjectsAndLiveries(self.h, req_id, SIMOBJECT_TYPE_USER), 'Enumerate')
        items = []
        end = time.time() + timeout
        while time.time() < end:
            for k, d in self.poll():
                if k == 'ENUMERATE_SIMOBJECT_AND_LIVERY_LIST' and d['req'] == req_id:
                    items += d['items']
                    if d['entry'] + 1 >= d['outof']:
                        return items
            time.sleep(0.05)
        raise SimConnectError('EnumerateSimObjectsAndLiveries timed out')

    def flight_save(self, path_without_ext):
        """path_without_ext + '.FLT' に保存する(MSFSが拡張子を付ける)。"""
        self._check(self.dll.SimConnect_FlightSave(
            self.h, path_without_ext.encode('mbcs'), b'survey base', b'saved by aircraft_survey', 0), 'FlightSave')

    def flight_load(self, path):
        self._check(self.dll.SimConnect_FlightLoad(self.h, path.encode('mbcs')), 'FlightLoad')

    # ---- 受信 ----
    def poll(self):
        """届いているメッセージを全部 (kind, dict) のリストで返す。"""
        out = []
        while True:
            p = C.POINTER(C.c_ubyte)()
            n = W.DWORD()
            if self.dll.SimConnect_GetNextDispatch(self.h, C.byref(p), C.byref(n)) != 0:
                return out
            out.append(self._parse(C.string_at(p, n.value)))

    def wait(self, pred, timeout=10.0, interval=0.02):
        """pred(kind, d) が真になるメッセージを待つ。(途中で届いた全部, 一致したもの or None)"""
        got = []
        end = time.time() + timeout
        while time.time() < end:
            for m in self.poll():
                got.append(m)
                if pred(*m):
                    return got, m
            time.sleep(interval)
        return got, None

    def _parse(self, raw):
        _size, _ver, rid = struct.unpack_from('<III', raw, 0)
        kind = RECV_ID.get(rid, str(rid))
        d = {}
        if kind == 'EXCEPTION':
            d['exception'], d['send_id'], d['index'] = struct.unpack_from('<III', raw, 12)
        elif kind in ('EVENT', 'EVENT_FILENAME', 'EVENT_FRAME', 'EVENT_OBJECT_ADDREMOVE'):
            d['group'], d['event'], d['data'] = struct.unpack_from('<IIi', raw, 12)
            if kind == 'EVENT_FILENAME':
                d['file'] = _cstr(raw[24:24 + 260], 'mbcs')
        elif kind == 'EVENT_EX1':
            d['group'], d['event'] = struct.unpack_from('<II', raw, 12)
            d['data'] = list(struct.unpack_from('<5i', raw, 20))
        elif kind in ('SIMOBJECT_DATA', 'SIMOBJECT_DATA_BYTYPE'):
            req, obj, define, _flags, _entry, _outof, _count = struct.unpack_from('<7I', raw, 12)
            d.update(req=req, obj=obj, define=define)
            vals = {}
            off = 40
            for name, _unit, dtype in self.defs.get(define, []):
                if dtype == DT_STRING256:
                    vals[name] = _cstr(raw[off:off + 256], 'utf-8')
                else:
                    vals[name] = struct.unpack_from(DT_FMT[dtype], raw, off)[0]
                off += DT_SIZE[dtype]
            d['values'] = vals
        elif kind == 'SYSTEM_STATE':
            d['req'], d['int'], d['float'] = struct.unpack_from('<IIf', raw, 12)
            d['str'] = _cstr(raw[24:24 + 260], 'mbcs')
        elif kind == 'ENUMERATE_SIMOBJECT_AND_LIVERY_LIST':
            req, count, entry, outof = struct.unpack_from('<4I', raw, 12)
            items = []
            for i in range(count):
                o = 28 + i * 512  # SIMCONNECT_ENUMERATE_SIMOBJECT_LIVERY = char[256] + char[256]
                items.append((_cstr(raw[o:o + 256], 'utf-8'), _cstr(raw[o + 256:o + 512], 'utf-8')))
            d.update(req=req, entry=entry, outof=outof, items=items)
        return kind, d


def _cstr(b, enc):
    return b.split(b'\0')[0].decode(enc, errors='replace')
