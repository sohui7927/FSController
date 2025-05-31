#include "display_sim_data.h"

#include <esp_log.h>
#include <stdio.h>

#define TAG "DispSimData"
#define LOG_LOCAL_LEVEL ESP_LOG_DEBUG

#pragma pack(1)

enum SendDataID{
    SEND_DATA_ID_COM_NAV_FREQ,
    SEND_DATA_ID_PROP_MIX_LEVER_POS,
    SEND_DATA_ID_WING_CONST,
    SEND_DATA_ID_WING_VAR,
    SEND_DATA_ID_AUTO_PILOT_MODE,
    SEND_DATA_ID_AUTO_PILOT_VAR
};

struct DataNames {
    uint8_t tag1;
    uint8_t tag2;
    uint8_t tag3;
    uint8_t tag4;
};
enum ComNavFreqTag1{
    COM_NAV_FREQ_TAG1_COM,
    COM_NAV_FREQ_TAG1_NAV,
    COM_NAV_FREQ_TAG1_ADF
};
//tag2はindex
enum ComNavFreqTag3{
    COM_NAV_FREQ_TAG3_ACTIVE,
    COM_NAV_FREQ_TAG3_STANBY
};
enum ComNavFreqTag4{
    COM_NAV_FREQ_TAG4_FREQUENCY,
    COM_NAV_FREQ_TAG4_AVAILABLE
};

struct ComNavFreq {
    struct DataNames comNavFreqTag;
    uint32_t value;
};
struct PropMixLeverPos {
    float propeller;
    float mixture;
};
struct WingConst {
    uint8_t flaps_num;
    float aileron_trim_max_deg;
    float aileron_trim_min_deg;
    float elevator_trim_max_deg;
    float elevator_trim_min_deg;
    float rudder_trim_max_deg;
    float rudder_trim_min_deg;
};
struct WingVar {
    uint8_t flaps_index;
    float flaps_trailing_edge_left_angle;
    float spoilers_pos_ratio;
    float aileron_trim_deg;
    float elevator_trim_deg;
    float rudder_trim_deg;
};
struct AutoPilotMode {
    uint16_t mode_flag;
};
enum ModeFlag {
    MODE_FLAG_MASTER = 0x0001,
    MODE_FLAG_ALT_MODE = 0x0002,
    MODE_FLAG_VS_MODE = 0x0004,
    MODE_FLAG_BANK_MODE = 0x0008,
    MODE_FLAG_HEADING_MODE = 0x0010,
    MODE_FLAG_NAV_MODE = 0x0020,
    MODE_FLAG_FLC_MODE = 0x0040,
    MODE_FLAG_PITCH_MODE = 0x0080,
    MODE_FLAG_RPM_MODE = 0x0100,
    MODE_FLAG_AIRSPEED_MODE = 0x0200,
    MODE_FLAG_APPROACH_MODE = 0x0400,
    MODE_FLAG_BACKCOURSE_MODE = 0x0800,
    MODE_FLAG_GLIDESLOPE_HOLD = 0x1000,
};
struct AutoPilotVar{
    uint32_t alt;
    int32_t vs;
    float heading;
    uint8_t nav_selected;
    uint16_t airspeed;
};

void interprete_rev_sim_data(uint8_t *buf, uint16_t length){
    uint8_t id;
    while(length>0){
        id=*buf;
        buf++;
        length--;
        switch (id){
        case SEND_DATA_ID_COM_NAV_FREQ:{
            if(length < sizeof(struct ComNavFreq)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            struct ComNavFreq d = *(struct ComNavFreq*)buf;
            buf += sizeof(struct ComNavFreq);
            length -= sizeof(struct ComNavFreq);
            printf("ComNavFreq tag:%08lx val:%08lx\n", *(uint32_t*)&d.comNavFreqTag, d.value);
            // do something
            break;
        }
        case SEND_DATA_ID_PROP_MIX_LEVER_POS:{
            if(length < sizeof(struct PropMixLeverPos)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            struct PropMixLeverPos d = *(struct PropMixLeverPos*)buf;
            buf += sizeof(struct PropMixLeverPos);
            length -= sizeof(struct PropMixLeverPos);
            printf("mixture:%.1f propeller:%.1f\n", d.mixture, d.propeller);
            // do something with d
            break;
        }
        case SEND_DATA_ID_WING_CONST:{
            if(length < sizeof(struct WingConst)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            struct WingConst d = *(struct WingConst*)buf;
            buf += sizeof(struct WingConst);
            length -= sizeof(struct WingConst);
            printf("FlapNum:%u AileronTrimMax:%.1f AileronTrimMin:%.1f ElevatorTrimMax:%.1f ElevatorTrimMin:%.1f RudderTrimMax:%.1f RudderTrimMin:%.1f\n", d.flaps_num, d.aileron_trim_max_deg, d.aileron_trim_min_deg, d.elevator_trim_max_deg, d.elevator_trim_min_deg, d.rudder_trim_max_deg, d.rudder_trim_min_deg);
            // do something with d
            break;
        }
        case SEND_DATA_ID_WING_VAR:{
            if(length < sizeof(struct WingVar)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            struct WingVar d = *(struct WingVar*)buf;
            buf += sizeof(struct WingVar);
            length -= sizeof(struct WingVar);
            printf("FlapIndex:%u FlapAngle:%.1f SpoilerPos:%.3f AileronTrim:%.1f ElevatorTrim:%.1f RudderTrim:%.1f\n", d.flaps_index, d.flaps_trailing_edge_left_angle, d.spoilers_pos_ratio, d.aileron_trim_deg, d.elevator_trim_deg, d.rudder_trim_deg);
            // do something with d
            break;
        }
        case SEND_DATA_ID_AUTO_PILOT_MODE:{
            if(length < sizeof(struct AutoPilotMode)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            struct AutoPilotMode d = *(struct AutoPilotMode*)buf;
            buf += sizeof(struct AutoPilotMode);
            length -= sizeof(struct AutoPilotMode);
            
            printf("AP mode: %04x\n", d.mode_flag);
            // do something with d
            break;
        }
        case SEND_DATA_ID_AUTO_PILOT_VAR:{
            if(length < sizeof(struct AutoPilotVar)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            struct AutoPilotVar d = *(struct AutoPilotVar*)buf;
            buf += sizeof(struct AutoPilotVar);
            length -= sizeof(struct AutoPilotVar);
            printf("ALT:%lu VS:%ld HDG:%.1f NAV:%u SPD:%u\n", d.alt, d.vs, d.heading, d.nav_selected, d.airspeed);
            // do something with d
            break;
        }
        default:
            ESP_LOGE(TAG, "Unexpected SendDataID: %u", id);
            return;
        }
    }
}
