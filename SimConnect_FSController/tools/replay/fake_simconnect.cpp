/*
 * 偽のSimConnect。記録したSimVarを、本物と同じ形でPC側クライアント(RequestSimVar.cpp)に渡す。
 * クライアントが書き込むバイト列は、LCDエミュレータ(lcd.c)に渡す。
 *
 * クライアントが AddToDataDefinition で登録したとおりに(型・単位・並び・タグの有無)データを組むので、
 * 登録の誤りも再生の結果に出る。
 *
 * 使い方: replay <入力> <画面の出力先>   入力は replay.py が記録から作る。1行1件のタブ区切り:
 *   U  SimVar名  単位                記録したときの単位
 *   S  時刻ms  SimVar名  値  ...     届いたデータ(同時に届いたもの)
 *   E  時刻ms  Key Event名           起きたKey Event
 *   P  時刻ms  場面の名前            場面の切り替わり
 */
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "SimConnect.h"
#include "../../SimConnect_FSController/RequestSimVar.hpp"
#include "lcd.h"

#define TICK_BASE 1000000ULL// 起動からの時刻。0から始めるとトリム操作の時間の判定が実際と変わる

struct Datum { std::string name, unit; SIMCONNECT_DATATYPE type; DWORD id; };
struct Request { DWORD id, define; bool tagged, sent; std::vector<std::vector<uint8_t>> last; };
typedef std::vector<std::string> Line;

static std::vector<Line> lines;
static size_t line_pos;
static uint32_t now_ms;// 記録の時刻
static std::map<std::string, std::string> recorded_unit;
static std::map<std::string, double> value;// SimVarの今の値
static std::map<DWORD, std::vector<Datum>> definitions;
static std::vector<Request> requests;
static std::map<std::string, DWORD> event_ids;// Key Event名 -> クライアントが付けたID
static std::map<DWORD, DWORD> event_groups;// そのID -> 通知グループ
static std::deque<std::vector<uint8_t>> queue;// クライアントがまだ受け取っていないメッセージ
static std::set<std::string> not_recorded;

static uint32_t to_bcd(double v) {
    uint32_t n = (uint32_t)std::llround(v), bcd = 0;
    for (int i = 0; i < 8; ++i, n /= 10)
        bcd |= (n % 10) << (4 * i);
    return bcd;
}

// 記録した値を、クライアントが求めた単位に直す
static double convert(const Datum& d) {
    if (!value.count(d.name)) {
        not_recorded.insert(d.name);
        return 0;
    }
    const std::string& from = recorded_unit[d.name];
    const double v = value[d.name];
    if (from == d.unit)
        return v;
    if ((from == "MHz" && d.unit == "Frequency BCD32") || (from == "KHz" && d.unit == "Frequency ADF BCD32"))
        return to_bcd(v * 10000);
    fprintf(stderr, "cannot convert %s from %s to %s\n", d.name.c_str(), from.c_str(), d.unit.c_str());
    exit(2);
}

template <typename T> static std::vector<uint8_t> bytes_of(T v) {
    const uint8_t* p = (const uint8_t*)&v;
    return std::vector<uint8_t>(p, p + sizeof(v));
}

static std::vector<uint8_t> encode(const Datum& d) {
    const double v = convert(d);
    switch (d.type) {
    case SIMCONNECT_DATATYPE_INT32: return bytes_of((int32_t)(uint32_t)std::llround(v));
    case SIMCONNECT_DATATYPE_INT64: return bytes_of((int64_t)std::llround(v));
    case SIMCONNECT_DATATYPE_FLOAT32: return bytes_of((float)v);
    case SIMCONNECT_DATATYPE_FLOAT64: return bytes_of(v);
    default:
        fprintf(stderr, "unsupported data type %d for %s\n", (int)d.type, d.name.c_str());
        exit(2);
    }
}

static void append(std::vector<uint8_t>& msg, const std::vector<uint8_t>& b) {
    msg.insert(msg.end(), b.begin(), b.end());
}

// 変わったデータを含むリクエストだけ、メッセージを積む(SIMCONNECT_DATA_REQUEST_FLAG_CHANGED)
static void deliver_changed(const std::set<std::string>& arrived) {
    for (Request& r : requests) {
        const std::vector<Datum>& def = definitions[r.define];
        std::vector<uint8_t> body;
        std::vector<std::vector<uint8_t>> current;
        DWORD changed = 0;
        if (std::none_of(def.begin(), def.end(), [&](const Datum& d) { return arrived.count(d.name) > 0; }))
            continue;
        for (size_t i = 0; i < def.size(); ++i) {
            current.push_back(encode(def[i]));
            const bool is_changed = !r.sent || current[i] != r.last[i];
            changed += is_changed;
            if (r.tagged && !is_changed)
                continue;
            if (r.tagged)
                append(body, bytes_of(def[i].id));
            append(body, current[i]);
        }
        if (changed == 0)
            continue;
        SIMCONNECT_RECV_SIMOBJECT_DATA head = {};
        head.dwID = SIMCONNECT_RECV_ID_SIMOBJECT_DATA;
        head.dwRequestID = r.id;
        head.dwDefineID = r.define;
        head.dwDefineCount = r.tagged ? changed : (DWORD)def.size();
        const size_t head_size = (uint8_t*)&head.dwData - (uint8_t*)&head;
        head.dwSize = (DWORD)(head_size + body.size());
        std::vector<uint8_t> msg((uint8_t*)&head, (uint8_t*)&head + head_size);
        append(msg, body);
        queue.push_back(msg);
        r.last = current;
        r.sent = true;
    }
}

static void deliver_event(const std::string& name) {
    if (!event_ids.count(name) || !event_groups.count(event_ids[name]))
        return;// クライアントが見ていない
    SIMCONNECT_RECV_EVENT evt = {};
    evt.dwSize = sizeof(evt);
    evt.dwID = SIMCONNECT_RECV_ID_EVENT;
    evt.uGroupID = event_groups[event_ids[name]];
    evt.uEventID = event_ids[name];
    queue.push_back(bytes_of(evt));
}

// ---- 時刻と待ちの代わり(fake_win.h) ----------------------------------
ULONGLONG replay_tick(void) {
    return TICK_BASE + now_ms;
}

// 記録の時刻を、次にメッセージが届くところまで進める
DWORD replay_wait(HANDLE, DWORD) {
    const size_t pending = queue.size();// バッファ不足で残った分では起きない(本物のイベントと同じ)
    while (queue.size() == pending) {
        if (line_pos == lines.size()) {
            SIMCONNECT_RECV_QUIT q = {};
            q.dwSize = sizeof(q);
            q.dwID = SIMCONNECT_RECV_ID_QUIT;
            queue.push_back(bytes_of(q));
            break;
        }
        const uint32_t t = std::stoul(lines[line_pos][1]);
        lcd_run(t - now_ms);
        now_ms = t;
        for (; line_pos < lines.size() && std::stoul(lines[line_pos][1]) == t; ++line_pos) {
            const Line& l = lines[line_pos];
            if (l[0] == "P") {
                lcd_phase(l[2].c_str());
            } else if (l[0] == "E") {
                deliver_event(l[2]);
            } else {
                std::set<std::string> arrived;
                for (size_t i = 2; i + 1 < l.size(); i += 2) {
                    value[l[i]] = std::stod(l[i + 1]);
                    arrived.insert(l[i]);
                }
                deliver_changed(arrived);
            }
        }
    }
    return WAIT_OBJECT_0;
}

// ---- SimConnect.lib の代わり --------------------------------------------
SIMCONNECTAPI SimConnect_Open(HANDLE* h, LPCSTR, HWND, DWORD, HANDLE, DWORD) {
    *h = (HANDLE)1;
    return S_OK;
}

SIMCONNECTAPI SimConnect_Close(HANDLE) {
    return S_OK;
}

SIMCONNECTAPI SimConnect_AddToDataDefinition(HANDLE, SIMCONNECT_DATA_DEFINITION_ID define, const char* name, const char* unit, SIMCONNECT_DATATYPE type, float, DWORD id) {
    definitions[define].push_back({ name, unit, type, id });
    return S_OK;
}

SIMCONNECTAPI SimConnect_RequestDataOnSimObject(HANDLE, SIMCONNECT_DATA_REQUEST_ID id, SIMCONNECT_DATA_DEFINITION_ID define, SIMCONNECT_OBJECT_ID, SIMCONNECT_PERIOD, SIMCONNECT_DATA_REQUEST_FLAG flags, DWORD, DWORD, DWORD) {
    requests.push_back({ id, define, (flags & SIMCONNECT_DATA_REQUEST_FLAG_TAGGED) != 0, false, {} });
    return S_OK;
}

SIMCONNECTAPI SimConnect_MapClientEventToSimEvent(HANDLE, SIMCONNECT_CLIENT_EVENT_ID id, const char* name) {
    event_ids[name] = id;
    return S_OK;
}

SIMCONNECTAPI SimConnect_AddClientEventToNotificationGroup(HANDLE, SIMCONNECT_NOTIFICATION_GROUP_ID group, SIMCONNECT_CLIENT_EVENT_ID id, BOOL) {
    event_groups[id] = group;
    return S_OK;
}

SIMCONNECTAPI SimConnect_SetNotificationGroupPriority(HANDLE, SIMCONNECT_NOTIFICATION_GROUP_ID, DWORD) {
    return S_OK;
}

SIMCONNECTAPI SimConnect_CallDispatch(HANDLE, DispatchProc proc, void* context) {
    if (queue.empty())
        return E_FAIL;
    std::vector<uint8_t> msg = queue.front();
    queue.pop_front();
    proc((SIMCONNECT_RECV*)msg.data(), (DWORD)msg.size(), context);
    return S_OK;
}

int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: replay <input> <out dir>\n");
        return 2;
    }
    std::ifstream in(argv[1]);
    for (std::string s; std::getline(in, s);) {
        std::stringstream ss(s);
        Line l;
        for (std::string f; std::getline(ss, f, '\t');)
            l.push_back(f);
        if (l[0] == "U")
            recorded_unit[l[1]] = l[2];
        else
            lines.push_back(l);
    }
    if (lines.empty()) {
        fprintf(stderr, "no data in %s\n", argv[1]);
        return 2;
    }
    int writes = 0;
    lcd_start(argv[2]);
    data_request([&](uint8_t* begin, uint8_t* end) {
        ++writes;
        lcd_write(begin, (uint16_t)(end - begin));
    }, [] { return false; });
    lcd_run(1000);// 最後の書き込みを描き終わるまで
    lcd_phase("");
    for (const std::string& name : not_recorded)
        printf("missing\t%s\n", name.c_str());
    printf("writes\t%d\n", writes);
    printf("errors\t%d\n", lcd_errors());
    return 0;
}
