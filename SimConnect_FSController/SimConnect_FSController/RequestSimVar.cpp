#include "RequestSimVar.hpp"

#include <windows.h>
#include <stdio.h>
#include <string>
#include <cstring>
#include <cassert>

#include "SimConnect.h"

#define NUM_COM_DATA 4
#define NUM_NAV_DATA 4
#define NUM_ADF_DATA 2

#define MAX(a, b) ((a) > (b) ? (a) : (b))

// ★ ワイヤプロトコル: SendDataID、DataNames、Send* の構造体と ModeFlag、ComNavFreqTag は、
//   ESP32側の FSController/main/display_sim_data.c にも同じものが手書きされている
//   (共有のヘッダは無い。CLAUDE.md「ワイヤプロトコルの結合」)。**変えたら両方を直すこと。**
//   MAX_STRUCT_SIZE の後のサイズの検査は、片方だけ変えたときにビルドで気付くためのもの
#pragma pack(1)//これがないとデータ配置がずれるので注意

enum class SendDataID : uint8_t {COM_NAV_FREQ, PROP_MIX_LEVER_POS, WING_CONST, WING_VAR, AUTO_PILOT_MODE, AUTO_PILOT_VAR};

struct DataNames {
    UINT8 tag1; UINT8 tag2; UINT8 tag3; UINT8 tag4;
    DataNames(UINT8 tag1, UINT8 tag2, UINT8 tag3, UINT8 tag4) : tag1(tag1), tag2(tag2), tag3(tag3), tag4(tag4) {}
    DataNames(DWORD names) : tag1((names >> 24) & 0xFF), tag2((names >> 16) & 0xFF), tag3((names >> 8) & 0xFF), tag4(names & 0xFF) {}
    operator DWORD() const {
        return ((DWORD)tag1 << 24) | ((DWORD)tag2 << 16) | ((DWORD)tag3 << 8) | ((DWORD)tag4);
    }
};

struct SendComNavFreq {
    SendDataID id;
    DataNames comNavFreqTag;
    uint32_t value;
};
struct SendPropMixLeverPos {
    SendDataID id;
    float propeller;
    float mixture;
};
struct SendWingConst {
    SendDataID id;
    uint8_t flaps_num;
    float aileron_trim_max_deg;
    float aileron_trim_min_deg;
    float elevator_trim_max_deg;
    float elevator_trim_min_deg;
    float rudder_trim_max_deg;
    float rudder_trim_min_deg;
};
struct SendWingVar {
    SendDataID id;
    uint8_t flaps_index;
    float flaps_trailing_edge_left_angle;
    float spoilers_pos_ratio;
    float aileron_trim_deg;
    float elevator_trim_deg;
    float rudder_trim_deg;
};
struct SendAutoPilotMode {
    SendDataID id;
    uint16_t mode_flag;
    enum ModeFlag {
        master = 0x0001,
        alt_mode = 0x0002,
        vs_mode = 0x0004,
        bank_mode = 0x0008,
        heading_mode = 0x0010,
        nav_mode = 0x0020,
        flc_mode = 0x0040,
        pitch_mode = 0x0080,
        rpm_mode = 0x0100,
        airspeed_mode = 0x0200,
        approach_mode = 0x0400,
        backcourse_mode = 0x0800,
        glideslope_hold = 0x1000,
    };
};
struct SendAutoPilotVar{
    SendDataID id;
    int32_t alt;
    int32_t vs;
    float heading;
    uint8_t nav_selected;
    uint16_t airspeed;
};
#define MAX_STRUCT_SIZE MAX(sizeof(SendComNavFreq), MAX(sizeof(SendPropMixLeverPos), MAX(sizeof(SendWingConst), MAX(sizeof(SendWingVar), MAX(sizeof(SendAutoPilotMode), sizeof(SendAutoPilotVar))))))
// 上の★。ESP32側の構造体は id を持たないので、あちらの検査の値はこれより1小さい
#define WIRE_SYNC_MSG "wire format changed: update display_sim_data.c (ESP32 side) too, then this size"
static_assert(sizeof(SendComNavFreq) == 9, WIRE_SYNC_MSG);
static_assert(sizeof(SendPropMixLeverPos) == 9, WIRE_SYNC_MSG);
static_assert(sizeof(SendWingConst) == 26, WIRE_SYNC_MSG);
static_assert(sizeof(SendWingVar) == 22, WIRE_SYNC_MSG);
static_assert(sizeof(SendAutoPilotMode) == 3, WIRE_SYNC_MSG);
static_assert(sizeof(SendAutoPilotVar) == 16, WIRE_SYNC_MSG);


namespace ComNavFreqTag {
    enum ComNavFreqTag1 : UINT8 {
        COM, NAV, ADF
    };
    //tag2はindex
    enum ComNavFreqTag3 : UINT8 {
        ACTIVE, STANBY
    };
    enum ComNavFreqTag4 : UINT8 {
        FREQUENCY, AVAILABLE
    };
}

struct StructOneDatum {
    int id;
    UINT32 value;
};

struct PropMixLeverPos {
    DOUBLE propeller;
    DOUBLE mixture;
};

struct WingConst {
    UINT32 flaps_num;
    DOUBLE aileron_trim_max_deg;
    DOUBLE aileron_trim_min_deg;
    DOUBLE elevator_trim_max_deg;
    DOUBLE elevator_trim_min_deg;
    DOUBLE rudder_trim_max_deg;
    DOUBLE rudder_trim_min_deg;
};
struct WingVar {
    UINT32 flaps_index;
    DOUBLE flaps_trailing_edge_left_angle;
    DOUBLE spoilers_pos_ratio;
    DOUBLE aileron_trim_deg;
    DOUBLE elevator_trim_deg;
    DOUBLE rudder_trim_deg;
};

struct AutoPilotMode {
    UINT32 master;
    UINT32 alt_mode;
    UINT32 vs_mode;
    UINT32 bank_mode;
    UINT32 heading_mode;
    UINT32 nav_mode;
    UINT32 flc_mode;
    UINT32 pitch_mode;
    UINT32 rpm_mode;
    UINT32 airspeed_mode;
    UINT32 approach_mode;
    UINT32 backcourse_mode;
    UINT32 glideslope_hold;
};

struct AutoPilotVar {
    INT32 alt;
    INT64 vs;
    DOUBLE heading;
    UINT32 nav_selected;
    UINT32 airspeed;
};

static enum DATA_DEFINE_ID {
    DEFINITION_COM_NAV_FREQ,
    DEFINITION_PROP_MIX_LEVER_POS,
    DEFINITION_WING_CONST,
    DEFINITION_WING_VAR,
    DEFINITION_AUTO_PILOT_MODE,
    DEFINITION_AUTO_PILOT_VAR,
};

static enum DATA_REQUEST_ID {
    REQUEST_COM_NAV_FREQ,
    REQUEST_PROP_MIX_LEVER_POS,
    REQUEST_WING_CONST,
    REQUEST_WING_VAR,
    REQUEST_AUTO_PILOT_MODE,
    REQUEST_AUTO_PILOT_VAR,
};

struct DispatchProcContext {
    bool is_called;
    uint8_t *send_data_buf;
    unsigned int buf_size;
};

int     quit = 0;
HANDLE  hSimConnect = NULL;

// トリム操作のKey Event。APはこれを通さずにトリムを動かすので、パイロットの操作だけを拾える
enum TrimAxis { TRIM_AILERON, TRIM_ELEVATOR, TRIM_RUDDER, NUM_TRIM_AXIS };
static const struct { const char* name; TrimAxis axis; } trim_events[] = {
    {"AILERON_TRIM_LEFT", TRIM_AILERON}, {"AILERON_TRIM_RIGHT", TRIM_AILERON},
    {"AILERON_TRIM_SET", TRIM_AILERON}, {"AILERON_TRIM_SET_EX1", TRIM_AILERON},
    {"ELEV_TRIM_UP", TRIM_ELEVATOR}, {"ELEV_TRIM_DN", TRIM_ELEVATOR},
    {"ELEVATOR_TRIM_SET", TRIM_ELEVATOR}, {"AXIS_ELEV_TRIM_SET", TRIM_ELEVATOR},
    {"RUDDER_TRIM_LEFT", TRIM_RUDDER}, {"RUDDER_TRIM_RIGHT", TRIM_RUDDER},
    {"RUDDER_TRIM_SET", TRIM_RUDDER}, {"RUDDER_TRIM_SET_EX1", TRIM_RUDDER},
};
static const DWORD GROUP_TRIM_OP = 0;
static const ULONGLONG TRIM_OP_WINDOW_MS = 1000;// 操作からこの時間内のトリムの変化だけを送る
static ULONGLONG trim_op_tick[NUM_TRIM_AXIS];// 軸ごとに、最後に操作のKey Eventが来た時刻

static void on_trim_event(DWORD group, DWORD event) {
    if (group == GROUP_TRIM_OP && event < sizeof(trim_events) / sizeof(trim_events[0]))
        trim_op_tick[trim_events[event].axis] = GetTickCount64();
}

void CALLBACK MyDispatchProcRD(SIMCONNECT_RECV* pData, DWORD cbData, void* pContext) {
    HRESULT hr;
    DispatchProcContext* pcon = (DispatchProcContext*)pContext;
    pcon->is_called = true;
    switch (pData->dwID) {
    case SIMCONNECT_RECV_ID_SIMOBJECT_DATA:
    {
        SIMCONNECT_RECV_SIMOBJECT_DATA* pObjData = (SIMCONNECT_RECV_SIMOBJECT_DATA*)pData;
        //printf("SIMCONNECT_RECV_ID_SIMOBJECT_DATA: %d\n", pObjData->dwRequestID);

        switch (pObjData->dwRequestID) {
        case REQUEST_COM_NAV_FREQ:
        {
            StructOneDatum* taggedData = (StructOneDatum*)&pObjData->dwData;
            for (DWORD i = 0; i < pObjData->dwDefineCount; ++i) {
                DataNames names = taggedData[i].id;
                SendComNavFreq* sdata = (SendComNavFreq*)pcon->send_data_buf;
                sdata->id = SendDataID::COM_NAV_FREQ;
                sdata->comNavFreqTag = names;
                sdata->value = taggedData[i].value;
                pcon->send_data_buf += sizeof(SendComNavFreq);
                pcon->buf_size -= sizeof(SendComNavFreq);
                printf("TagID:%x data:%08x\n", (DWORD)names, taggedData[i].value);
            }
            break;
        }

        case REQUEST_PROP_MIX_LEVER_POS:
        {
            if(pObjData->dwDefineCount * 8 < sizeof(PropMixLeverPos))
                break;
            PropMixLeverPos* leverPosData = (PropMixLeverPos*)&pObjData->dwData;
            SendPropMixLeverPos* sdata = (SendPropMixLeverPos*)pcon->send_data_buf;
            sdata->id = SendDataID::PROP_MIX_LEVER_POS;
            sdata->mixture = (float)leverPosData->mixture;
            sdata->propeller = (float)leverPosData->propeller;
            pcon->send_data_buf += sizeof(SendPropMixLeverPos);
            pcon->buf_size -= sizeof(SendPropMixLeverPos);
            printf("Propeller:%.3f Mixture:%.3f\n", leverPosData->propeller, leverPosData->mixture);
            break;
        }

        case REQUEST_WING_CONST:
        {
            if(pObjData->dwDefineCount * 8 < sizeof(WingConst))
                break;
            WingConst* wingConstData = (WingConst*)&pObjData->dwData;
            SendWingConst* sdata = (SendWingConst*)pcon->send_data_buf;
            sdata->id = SendDataID::WING_CONST;
            sdata->flaps_num = (uint8_t)wingConstData->flaps_num;
            sdata->aileron_trim_max_deg = (float)wingConstData->aileron_trim_max_deg;
            sdata->aileron_trim_min_deg = (float)wingConstData->aileron_trim_min_deg;
            sdata->elevator_trim_max_deg = (float)wingConstData->elevator_trim_max_deg;
            sdata->elevator_trim_min_deg = (float)wingConstData->elevator_trim_min_deg;
            sdata->rudder_trim_max_deg = (float)wingConstData->rudder_trim_max_deg;
            sdata->rudder_trim_min_deg = (float)wingConstData->rudder_trim_min_deg;
            pcon->send_data_buf += sizeof(SendWingConst);
            pcon->buf_size -= sizeof(SendWingConst);
            printf("FlapNum:%u AileronTrimMax:%.1f AileronTrimMin:%.1f ElevatorTrimMax:%.1f ElevatorTrimMin:%.1f RudderTrimMax:%.1f RudderTrimMin:%.1f\n", wingConstData->flaps_num, wingConstData->aileron_trim_max_deg, wingConstData->aileron_trim_min_deg, wingConstData->elevator_trim_max_deg, wingConstData->elevator_trim_min_deg, wingConstData->rudder_trim_max_deg, wingConstData->rudder_trim_min_deg);
            break;
        }

        case REQUEST_WING_VAR:
        {
            static WingVar lastWingVarData = { 0 };// 最後に送った値
            static bool is_first = true;// 最初の1回はトリムも今の値を送る
            if(pObjData->dwDefineCount * 8 < sizeof(WingVar))
                break;
            WingVar* wingVarData = (WingVar*)&pObjData->dwData;
            // トリムは操作の直後だけ今の値にし、それ以外は前に送った値のままにする(APの動かすトリムで画面を奪わない)
            WingVar next = *wingVarData;
            ULONGLONG now = GetTickCount64();
            if (!is_first && now - trim_op_tick[TRIM_AILERON] > TRIM_OP_WINDOW_MS)
                next.aileron_trim_deg = lastWingVarData.aileron_trim_deg;
            if (!is_first && now - trim_op_tick[TRIM_ELEVATOR] > TRIM_OP_WINDOW_MS)
                next.elevator_trim_deg = lastWingVarData.elevator_trim_deg;
            if (!is_first && now - trim_op_tick[TRIM_RUDDER] > TRIM_OP_WINDOW_MS)
                next.rudder_trim_deg = lastWingVarData.rudder_trim_deg;
            if (!is_first && memcmp(&next, &lastWingVarData, sizeof(WingVar)) == 0)
                break;
            is_first = false;
            lastWingVarData = next;
            SendWingVar* sdata = (SendWingVar*)pcon->send_data_buf;
            sdata->id = SendDataID::WING_VAR;
            sdata->flaps_index = (uint8_t)next.flaps_index;
            sdata->flaps_trailing_edge_left_angle = (float)next.flaps_trailing_edge_left_angle;
            sdata->spoilers_pos_ratio = (float)next.spoilers_pos_ratio;
            sdata->aileron_trim_deg = (float)next.aileron_trim_deg;
            sdata->elevator_trim_deg = (float)next.elevator_trim_deg;
            sdata->rudder_trim_deg = (float)next.rudder_trim_deg;
            pcon->send_data_buf += sizeof(SendWingVar);
            pcon->buf_size -= sizeof(SendWingVar);
            printf("FlapIndex:%u FlapAngle:%.1f SpoilerPos:%.3f AileronTrim:%.1f ElevatorTrim:%.1f RudderTrim:%.1f\n", wingVarData->flaps_index, wingVarData->flaps_trailing_edge_left_angle, wingVarData->spoilers_pos_ratio, wingVarData->aileron_trim_deg, wingVarData->elevator_trim_deg, wingVarData->rudder_trim_deg);
            break;
        }

        case REQUEST_AUTO_PILOT_MODE:
        {
            if(pObjData->dwDefineCount * 8 < sizeof(AutoPilotMode))
                break;
            AutoPilotMode* apmodeData = (AutoPilotMode*)&pObjData->dwData;
            SendAutoPilotMode* sdata = (SendAutoPilotMode*)pcon->send_data_buf;
            sdata->id = SendDataID::AUTO_PILOT_MODE;
            sdata->mode_flag = apmodeData->master * SendAutoPilotMode::master //assume that bool is 1(true) or 0(false)
                + apmodeData->alt_mode * SendAutoPilotMode::alt_mode
                + apmodeData->vs_mode * SendAutoPilotMode::vs_mode
                + apmodeData->bank_mode * SendAutoPilotMode::bank_mode
                + apmodeData->heading_mode * SendAutoPilotMode::heading_mode
                + apmodeData->nav_mode * SendAutoPilotMode::nav_mode
                + apmodeData->flc_mode * SendAutoPilotMode::flc_mode
                + apmodeData->pitch_mode * SendAutoPilotMode::pitch_mode
                + apmodeData->rpm_mode * SendAutoPilotMode::rpm_mode
                + apmodeData->airspeed_mode * SendAutoPilotMode::airspeed_mode
                + apmodeData->approach_mode * SendAutoPilotMode::approach_mode
                + apmodeData->backcourse_mode * SendAutoPilotMode::backcourse_mode
                + apmodeData->glideslope_hold * SendAutoPilotMode::glideslope_hold;
            pcon->send_data_buf += sizeof(SendAutoPilotMode);
            pcon->buf_size -= sizeof(SendAutoPilotMode);
            printf("AP %s %s %s %s %s %s %s %s %s %s %s %s %s\n", apmodeData->master ? "master" : "", apmodeData->alt_mode ? "alt" : "", apmodeData->vs_mode ? "vs" : "", apmodeData->bank_mode ? "bank" : "", apmodeData->heading_mode ? "hdg" : "", apmodeData->nav_mode ? "nav" : "", apmodeData->flc_mode ? "flc" : "", apmodeData->pitch_mode ? "pitch" : "", apmodeData->rpm_mode ? "rpm" : "", apmodeData->airspeed_mode ? "spd" : "", apmodeData->approach_mode ? "apr" : "", apmodeData->backcourse_mode ? "back" : "", apmodeData->glideslope_hold ? "gs" : "");
            break;
        }

        case REQUEST_AUTO_PILOT_VAR:
        {
            if(pObjData->dwDefineCount * 8 < sizeof(AutoPilotVar))
                break;
            AutoPilotVar* apvarData = (AutoPilotVar*)&pObjData->dwData;
            SendAutoPilotVar* sdata = (SendAutoPilotVar*)pcon->send_data_buf;
            sdata->id = SendDataID::AUTO_PILOT_VAR;
            sdata->alt = apvarData->alt;
            sdata->vs = (int32_t)apvarData->vs;
            sdata->heading = (float)apvarData->heading;
            sdata->nav_selected = (uint8_t)apvarData->nav_selected;
            sdata->airspeed = (uint16_t)apvarData->airspeed;
            pcon->send_data_buf += sizeof(SendAutoPilotVar);
            pcon->buf_size -= sizeof(SendAutoPilotVar);
            printf("ALT:%d VS:%lld HDG:%.1f NAV:%u SPD:%u\n", apvarData->alt, apvarData->vs, apvarData->heading, apvarData->nav_selected, apvarData->airspeed);
            break;
        }

        default:
            printf("Unexpected SIMCONNECT_RECV_ID_SIMOBJECT_DATA: %d\n", pObjData->dwRequestID);
            break;
        }
        break;
    }

    case SIMCONNECT_RECV_ID_EVENT:
    {
        SIMCONNECT_RECV_EVENT* evt = (SIMCONNECT_RECV_EVENT*)pData;
        on_trim_event(evt->uGroupID, evt->uEventID);
        break;
    }

    case SIMCONNECT_RECV_ID_EVENT_EX1:
    {
        SIMCONNECT_RECV_EVENT_EX1* evt = (SIMCONNECT_RECV_EVENT_EX1*)pData;
        on_trim_event(evt->uGroupID, evt->uEventID);
        break;
    }

    case SIMCONNECT_RECV_ID_QUIT:
    {
        quit = 1;
        break;
    }

    default:
        printf("Receive simconnect event: %d\n", pData->dwID);
        break;
    }
}

void data_request(std::function<void(uint8_t*, uint8_t*)> sim_var_change_cb) {
    HANDLE hSimEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (hSimEvent == NULL) {
        printf("fail to create event\n");
        return;
    }

    if (SUCCEEDED(SimConnect_Open(&hSimConnect, "Request Data", NULL, 0, hSimEvent, 0))) {
        printf("Connected to Flight Simulator!\n");

        for (UINT8 i = 0; i < NUM_COM_DATA; ++i) {
            assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_COM_NAV_FREQ, (std::string("COM ACTIVE FREQUENCY:") + std::to_string(i + 1)).c_str(), "Frequency BCD32", SIMCONNECT_DATATYPE_INT32, 0, DataNames{ ComNavFreqTag::COM,i,ComNavFreqTag::ACTIVE,0 }));
            assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_COM_NAV_FREQ, (std::string("COM STANDBY FREQUENCY:") + std::to_string(i + 1)).c_str(), "Frequency BCD32", SIMCONNECT_DATATYPE_INT32, 0, DataNames{ ComNavFreqTag::COM,i,ComNavFreqTag::STANBY,0 }));
        }
        for (UINT8 i = 0; i < NUM_NAV_DATA; ++i) {
            assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_COM_NAV_FREQ, (std::string("NAV ACTIVE FREQUENCY:") + std::to_string(i + 1)).c_str(), "Frequency BCD32", SIMCONNECT_DATATYPE_INT32, 0, DataNames{ ComNavFreqTag::NAV,i,ComNavFreqTag::ACTIVE,0 }));
            assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_COM_NAV_FREQ, (std::string("NAV STANDBY FREQUENCY:") + std::to_string(i + 1)).c_str(), "Frequency BCD32", SIMCONNECT_DATATYPE_INT32, 0, DataNames{ ComNavFreqTag::NAV,i,ComNavFreqTag::STANBY,0 }));
        }
        for (UINT8 i = 0; i < NUM_ADF_DATA; ++i) {
            assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_COM_NAV_FREQ, (std::string("ADF ACTIVE FREQUENCY:") + std::to_string(i + 1)).c_str(), "Frequency ADF BCD32", SIMCONNECT_DATATYPE_INT32, 0, DataNames{ ComNavFreqTag::ADF,i,ComNavFreqTag::ACTIVE,ComNavFreqTag::FREQUENCY }));
            assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_COM_NAV_FREQ, (std::string("ADF AVAILABLE:") + std::to_string(i + 1)).c_str(), "Bool", SIMCONNECT_DATATYPE_INT32, 0, DataNames{ ComNavFreqTag::ADF,i,ComNavFreqTag::ACTIVE,ComNavFreqTag::AVAILABLE }));
            assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_COM_NAV_FREQ, (std::string("ADF STANDBY FREQUENCY:") + std::to_string(i + 1)).c_str(), "Frequency ADF BCD32", SIMCONNECT_DATATYPE_INT32, 0, DataNames{ ComNavFreqTag::ADF,i,ComNavFreqTag::STANBY,ComNavFreqTag::FREQUENCY }));
            assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_COM_NAV_FREQ, (std::string("ADF STANDBY AVAILABLE:") + std::to_string(i + 1)).c_str(), "Bool", SIMCONNECT_DATATYPE_INT32, 0, DataNames{ ComNavFreqTag::ADF,i,ComNavFreqTag::STANBY,ComNavFreqTag::AVAILABLE }));
        }
        assert(S_OK == SimConnect_RequestDataOnSimObject(hSimConnect, REQUEST_COM_NAV_FREQ, DEFINITION_COM_NAV_FREQ, SIMCONNECT_OBJECT_ID_USER, SIMCONNECT_PERIOD_SIM_FRAME, SIMCONNECT_DATA_REQUEST_FLAG_CHANGED | SIMCONNECT_DATA_REQUEST_FLAG_TAGGED));

        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_PROP_MIX_LEVER_POS, "GENERAL ENG PROPELLER LEVER POSITION:1", "percent"));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_PROP_MIX_LEVER_POS, "GENERAL ENG MIXTURE LEVER POSITION:1", "percent"));
        assert(S_OK == SimConnect_RequestDataOnSimObject(hSimConnect, REQUEST_PROP_MIX_LEVER_POS, DEFINITION_PROP_MIX_LEVER_POS, SIMCONNECT_OBJECT_ID_USER, SIMCONNECT_PERIOD_SIM_FRAME, SIMCONNECT_DATA_REQUEST_FLAG_CHANGED));

        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_CONST, "FLAPS NUM HANDLE POSITIONS", "number", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_CONST, "AILERON TRIM MAX", "degree"));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_CONST, "AILERON TRIM MIN", "degree"));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_CONST, "ELEVATOR TRIM MAX", "degree"));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_CONST, "ELEVATOR TRIM MIN", "degree"));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_CONST, "RUDDER TRIM MAX", "degree"));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_CONST, "RUDDER TRIM MIN", "degree"));
        assert(S_OK == SimConnect_RequestDataOnSimObject(hSimConnect, REQUEST_WING_CONST, DEFINITION_WING_CONST, SIMCONNECT_OBJECT_ID_USER, SIMCONNECT_PERIOD_SIM_FRAME, SIMCONNECT_DATA_REQUEST_FLAG_CHANGED));

        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_VAR, "FLAPS HANDLE INDEX", "number", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_VAR, "TRAILING EDGE FLAPS LEFT ANGLE", "degree"));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_VAR, "SPOILERS HANDLE POSITION", "percent"));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_VAR, "AILERON TRIM", "degree"));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_VAR, "ELEVATOR TRIM POSITION", "degree"));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_WING_VAR, "RUDDER TRIM", "degree"));
        assert(S_OK == SimConnect_RequestDataOnSimObject(hSimConnect, REQUEST_WING_VAR, DEFINITION_WING_VAR, SIMCONNECT_OBJECT_ID_USER, SIMCONNECT_PERIOD_SIM_FRAME, SIMCONNECT_DATA_REQUEST_FLAG_CHANGED));

        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT MASTER", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT ALTITUDE LOCK", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT VERTICAL HOLD", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT BANK HOLD", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT HEADING LOCK", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT NAV1 LOCK", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT FLIGHT LEVEL CHANGE", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT PITCH HOLD", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT RPM HOLD", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT AIRSPEED HOLD", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT APPROACH HOLD", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT BACKCOURSE HOLD", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_MODE, "AUTOPILOT GLIDESLOPE HOLD", "Bool", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_RequestDataOnSimObject(hSimConnect, REQUEST_AUTO_PILOT_MODE, DEFINITION_AUTO_PILOT_MODE, SIMCONNECT_OBJECT_ID_USER, SIMCONNECT_PERIOD_SIM_FRAME, SIMCONNECT_DATA_REQUEST_FLAG_CHANGED));

        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_VAR, "AUTOPILOT ALTITUDE LOCK VAR", "feet", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_VAR, "AUTOPILOT VERTICAL HOLD VAR", "feet per minute", SIMCONNECT_DATATYPE_INT64));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_VAR, "AUTOPILOT HEADING LOCK DIR", "degrees", SIMCONNECT_DATATYPE_FLOAT64));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_VAR, "AUTOPILOT NAV SELECTED", "number", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_AddToDataDefinition(hSimConnect, DEFINITION_AUTO_PILOT_VAR, "AUTOPILOT AIRSPEED HOLD VAR", "knots", SIMCONNECT_DATATYPE_INT32));
        assert(S_OK == SimConnect_RequestDataOnSimObject(hSimConnect, REQUEST_AUTO_PILOT_VAR, DEFINITION_AUTO_PILOT_VAR, SIMCONNECT_OBJECT_ID_USER, SIMCONNECT_PERIOD_SIM_FRAME, SIMCONNECT_DATA_REQUEST_FLAG_CHANGED));

        // assertで包まない(Releaseで呼び出しごと消えるため)
        for (DWORD i = 0; i < sizeof(trim_events) / sizeof(trim_events[0]); ++i) {
            if (FAILED(SimConnect_MapClientEventToSimEvent(hSimConnect, i, trim_events[i].name))
                || FAILED(SimConnect_AddClientEventToNotificationGroup(hSimConnect, GROUP_TRIM_OP, i, FALSE)))
                printf("fail to watch %s\n", trim_events[i].name);
        }
        if (FAILED(SimConnect_SetNotificationGroupPriority(hSimConnect, GROUP_TRIM_OP, SIMCONNECT_GROUP_PRIORITY_HIGHEST)))
            printf("fail to set the priority of trim events\n");

        printf("Launch a flight.\n");
        uint8_t buf[512];//Characteristicへの書き込み最大サイズは524 Bytes
        DispatchProcContext con;
        while (0 == quit) {
            DWORD waitRet = WaitForSingleObject(hSimEvent, INFINITE);
            con = { false, buf, sizeof(buf)};//TODO: データを入れていくか
            if (waitRet == WAIT_OBJECT_0) {
                do {
                    con.is_called = false;
                    SimConnect_CallDispatch(hSimConnect, MyDispatchProcRD, &con);//DispatchProcは同じスレッドでここから呼ばれているっぽい
                } while (con.is_called && con.buf_size>=MAX_STRUCT_SIZE);
            } else {
                printf("Unexpected return value of WaitForSingleObject : %d\n", waitRet);
            }
            if (buf != con.send_data_buf) {
                sim_var_change_cb(buf, con.send_data_buf);
                for (uint8_t* v = buf; v < con.send_data_buf; v++)
                    printf("%02x ", *v);
                printf("\n");
            }
        }
        SimConnect_Close(hSimConnect);
    }
}
