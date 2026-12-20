/*
 * 再生の受け側。ファームウェアの表示をエミュレータで動かし、画面の変化を場面ごとに数える。
 *
 * 画面は、SETTLE_MS変わらなかったとき(落ち着いた画面)と場面の終わりに、PBMで書き出す。
 */
#include "../../../FSController/tools/lcd_emu.h"
#include "lcd.h"

#define SETTLE_MS 1000
#define SHOW_MS 100// 場面の始めに出した画面が描き終わるまで。この間の変化は数えない
#define STEP_MS 10// 描画は30ms周期なので、これより細かく見れば取りこぼさない

static const char *out_dir;
static uint8_t last_lcd[PAGE_NUM][LCD_WIDTH];// 直前に見た画面
static uint8_t last_snap[PAGE_NUM][LCD_WIDTH];
static int snap_count;
static TickType_t changed_at;// 最後に画面が変わった時刻
static char phase[32] = "start";
static TickType_t phase_start;
static int main_changes, ap_changes;// この場面で、左側と右側が変わった回数

static void snap(void){
    char path[512];
    if(snap_count>0 && memcmp(last_snap, emu_lcd, sizeof(emu_lcd))==0)
        return;
    memcpy(last_snap, emu_lcd, sizeof(emu_lcd));
    snprintf(path, sizeof(path), "%s/%03d_%05.1fs_%s.pbm", out_dir, ++snap_count, emu_now/1000.0, phase);
    emu_write_pbm(path);
}

void lcd_start(const char *dir){
    out_dir = dir;
    display_init();
    display_set_bank(0);
    emu_advance(100);
    memcpy(last_lcd, emu_lcd, sizeof(emu_lcd));
    memcpy(last_snap, emu_lcd, sizeof(emu_lcd));
    snap_count = 0;
    emu_now = 0;// 記録の時刻に合わせる
    emu_task_wake = 0;
}

void lcd_write(uint8_t *buf, uint16_t length){
    interprete_rev_sim_data(buf, length);
}

void lcd_run(uint32_t ms){
    while(ms>0){
        const uint32_t step = ms<STEP_MS ? ms : STEP_MS;
        bool main_changed = false, ap_changed = false;
        emu_advance(step);
        ms -= step;
        for(int page=0;page<PAGE_NUM;++page){
            main_changed |= memcmp(emu_lcd[page], last_lcd[page], AP_TEXT_AREA_X_OFFSET)!=0;
            ap_changed |= memcmp(&emu_lcd[page][AP_TEXT_AREA_X_OFFSET], &last_lcd[page][AP_TEXT_AREA_X_OFFSET], LCD_WIDTH-AP_TEXT_AREA_X_OFFSET)!=0;
        }
        if(emu_now-phase_start>SHOW_MS){
            main_changes += main_changed;
            ap_changes += ap_changed;
        }
        if(main_changed || ap_changed){
            memcpy(last_lcd, emu_lcd, sizeof(emu_lcd));
            changed_at = emu_now;
        }else if(emu_now-changed_at>=SETTLE_MS){
            snap();
        }
    }
}

// COM1の画面にする。揺れる値の画面が出たままだと、画面を奪ったのか表示中の更新なのか区別できない
static void show_com1(void){
    uint8_t packet[1+sizeof(struct ComNavFreq)] = {SEND_DATA_ID_COM_NAV_FREQ};
    const struct ComNavFreq d = {
        .comNavFreqTag = {COM_NAV_FREQ_TAG1_COM, 0, COM_NAV_FREQ_TAG3_ACTIVE, COM_NAV_FREQ_TAG4_FREQUENCY},
        .value = com[0].active};
    memcpy(packet+1, &d, sizeof(d));
    interprete_rev_sim_data(packet, sizeof(packet));
}

void lcd_phase(const char *name){
    snap();
    printf("phase\t%s\t%.1f\t%d\t%d\n", phase, (emu_now-phase_start)/1000.0, main_changes, ap_changes);
    snprintf(phase, sizeof(phase), "%s", name);
    phase_start = emu_now;
    main_changes = ap_changes = 0;
    if(strncmp(name, "idle", 4)==0 || strcmp(name, "takeoff")==0 || strcmp(name, "power")==0)// replay.pyのQUIETと同じ
        show_com1();
}

int lcd_errors(void){
    return emu_errors;
}
