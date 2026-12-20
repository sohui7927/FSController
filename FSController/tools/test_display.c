/*
 * display_sim_data.c のホストテスト。PCから届くバイト列を渡し、LCDに転送された画面を確かめる。
 *
 * 実行:        python FSController/tools/run_host_tests.py
 * 画面をPNGに: uv run FSController/tools/lcd_png.py
 * 終了コード:  失敗があれば1
 *
 * 引数にディレクトリを渡すと、snap() した画面をPBMで書き出す(lcd_png.py が使う)。
 */
#include "lcd_emu.h"

static int failures;
static const char *snap_dir;
static int snap_count;

static void check_int(const char *what, int got, int want){
    if(got==want){
        printf("  ok   %-46s %d\n", what, got);
    }else{
        printf("  FAIL %-46s got %d, want %d\n", what, got, want);
        ++failures;
    }
}

static void snap(const char *name){
    char path[512];
    ++snap_count;
    if(snap_dir==NULL)
        return;
    snprintf(path, sizeof(path), "%s/%02d_%s.pbm", snap_dir, snap_count, name);
    emu_write_pbm(path);
}

// 画面の(x, page)に、その文字列がそのフォントで出ているか。font_widthは8/12/16
static bool shows(int font_width, int x, int page, const char *text){
    uint8_t want[4][LCD_WIDTH+16];
    const int pages = font_width/4;
    const int width = font_width*strlen(text);
    char *s = (char*)text;
    if(font_width==8)
        print_to_buf_8_16(s, 16, want[0], want[1]);
    else if(font_width==12)
        print_to_buf_12_24(s, 16, want[0], want[1], want[2]);
    else
        print_to_buf_16_32(s, 16, want[0], want[1], want[2], want[3]);
    for(int i=0;i<pages;++i)
        if(memcmp(&emu_lcd[page+i][x], want[i], width)!=0)
            return false;
    return true;
}

static void check_text(const char *what, int font_width, int x, int page, const char *text){
    const bool ok = shows(font_width, x, page, text);
    printf("  %s %-46s \"%s\"\n", ok ? "ok  " : "FAIL", what, text);
    if(!ok)
        ++failures;
}

// ---- PCからの書き込み ---------------------------------------------------
static uint8_t packet[512];
static uint16_t packet_len;

static void put(uint8_t id, const void *data, size_t size){
    packet[packet_len++] = id;
    memcpy(packet+packet_len, data, size);
    packet_len += size;
}

// 溜めた分を1回の書き込みとして渡す
static void write_packet(void){
    interprete_rev_sim_data(packet, packet_len);
    packet_len = 0;
}

// 渡してから、描き終わるまで待つ
static void flush_packet(void){
    write_packet();
    emu_advance(100);
}

static void send_freq(uint8_t tag1, uint8_t index, uint8_t tag3, uint32_t bcd32){
    struct ComNavFreq d = {.comNavFreqTag={tag1, index, tag3, COM_NAV_FREQ_TAG4_FREQUENCY}, .value=bcd32};
    put(SEND_DATA_ID_COM_NAV_FREQ, &d, sizeof(d));
    flush_packet();
}

static struct WingVar wing;// 送る側が持つ今の値
static void send_wing(void){
    put(SEND_DATA_ID_WING_VAR, &wing, sizeof(wing));
    flush_packet();
}

static void send_ap_mode(uint16_t flag){
    struct AutoPilotMode d = {.mode_flag=flag};
    put(SEND_DATA_ID_AUTO_PILOT_MODE, &d, sizeof(d));
    flush_packet();
}

static struct AutoPilotVar ap;
static void send_ap_var(void){
    put(SEND_DATA_ID_AUTO_PILOT_VAR, &ap, sizeof(ap));
    flush_packet();
}

static void send_prop_mix(float propeller, float mixture){
    struct PropMixLeverPos d = {.propeller=propeller, .mixture=mixture};
    put(SEND_DATA_ID_PROP_MIX_LEVER_POS, &d, sizeof(d));
    flush_packet();
}

static void send_wing_const(struct WingConst d){
    put(SEND_DATA_ID_WING_CONST, &d, sizeof(d));
    flush_packet();
}

static const struct WingConst c172 = {3, 10, -10, 22, -19, 10, -10};
static const struct WingConst a320 = {4, 20, -20, 13.5, -4, 20, -20};

// ---- テスト -------------------------------------------------------------
static void test_init(void){
    int lit = 0, line = 0;
    printf("\ninit\n");
    check_int("display_init", display_init(), ESP_OK);
    for(int y=0;y<LCD_HEIGHT;++y)
        for(int x=0;x<LCD_WIDTH;++x){
            lit += emu_pixel(x, y);
            line += x==AP_TEXT_AREA_X_OFFSET-2 && emu_pixel(x, y);
        }
    check_int("separator is drawn", line, LCD_HEIGHT);
    check_int("nothing else is lit", lit-line, 0);
    display_set_bank(0);
    emu_advance(100);
    check_text("bank", 8, BANK_DIGIT_X, 4, "1");
    snap("init");
}

static void test_freq(void){
    printf("\nfrequencies\n");
    send_freq(COM_NAV_FREQ_TAG1_COM, 0, COM_NAV_FREQ_TAG3_ACTIVE, 0x01181000);
    send_freq(COM_NAV_FREQ_TAG1_COM, 0, COM_NAV_FREQ_TAG3_STANBY, 0x01217250);
    check_text("COM1 number", 8, 0, 2, "1");
    check_text("COM active", 12, 8, 0, "118");
    check_text("COM active", 12, 47, 0, "100");
    check_text("COM standby", 12, 8, 3, "121");
    check_text("COM standby", 12, 47, 3, "725");
    snap("com");
    send_freq(COM_NAV_FREQ_TAG1_NAV, 1, COM_NAV_FREQ_TAG3_ACTIVE, 0x01127000);
    check_text("NAV label", 8, 0, 2, "N");
    check_text("NAV2 number", 8, 0, 4, "2");
    check_text("NAV active", 12, 8, 0, "112");
    snap("nav");
    send_freq(COM_NAV_FREQ_TAG1_ADF, 0, COM_NAV_FREQ_TAG3_ACTIVE, 0x03535000);
    check_text("ADF label", 8, 0, 4, "A");
    check_text("ADF1 number", 8, 0, 0, "1");
    send_freq(COM_NAV_FREQ_TAG1_ADF, 0, COM_NAV_FREQ_TAG3_STANBY, 0x17999000);
    check_text("ADF active", 12, 8, 0, " 353");
    check_text("ADF active", 12, 59, 0, "5 ");
    check_text("ADF standby above 1000kHz", 12, 8, 3, "1799");
    check_text("ADF standby above 1000kHz", 12, 59, 3, "9 ");
    snap("adf");
    send_freq(COM_NAV_FREQ_TAG1_COM, 0, COM_NAV_FREQ_TAG3_ACTIVE, 0x01181250);
    check_text("COM after ADF", 12, 8, 0, "118");
    check_text("COM after ADF", 12, 47, 0, "125");
    check_int("COM after ADF: decimal point", emu_pixel(45, 21) && emu_pixel(45, 22) && !emu_pixel(45, 20), true);
}

static void test_prop_mix(void){
    printf("\npropeller / mixture / spoiler\n");
    send_prop_mix(0, 92.34);
    check_text("mixture", 8, 0, 4, "MIX");
    check_text("mixture", 16, 0, 0, "92");
    check_text("mixture", 16, 35, 0, "34%");
    snap("mixture");
    send_prop_mix(100, 92.34);
    check_text("propeller at 100%", 8, 0, 4, "PRP");
    check_text("propeller at 100%", 16, 0, 0, "100");
    check_text("propeller at 100%", 16, 51, 0, "0%");
    snap("propeller_100");
    // SR22Tの飛行中の揺れ。別の画面を奪わないこと
    send_prop_mix(100, 95);
    send_prop_mix(100, 92.20);
    send_prop_mix(100, 92.21);
    check_text("0.01% is drawn while shown", 16, 35, 0, "21%");
    send_freq(COM_NAV_FREQ_TAG1_COM, 0, COM_NAV_FREQ_TAG3_ACTIVE, 0x01181000);
    for(int i=0;i<60;++i)
        send_prop_mix(100, i%2 ? 92.19 : 92.25);
    check_text("SR22T jitter keeps the screen", 8, 0, 0, "C");
    send_prop_mix(100, 92.5);
    check_text("0.3% switches", 8, 0, 4, "MIX");
    check_text("0.3% switches", 16, 35, 0, "50%");
    wing.spoilers_pos_ratio = 50;
    send_wing();
    check_text("spoiler", 8, 0, 4, "SPO");
    snap("spoiler");
}

static void test_trim(void){
    printf("\ntrim\n");
    send_wing_const(c172);
    wing.elevator_trim_deg = -1.5;
    send_wing();
    check_text("elevator label", 8, 0, 2, "E");
    check_text("elevator -1.5", 16, 8, 0, "-1");
    check_text("elevator -1.5", 16, 43, 0, "50");
    check_text("elevator max", 8, 13, 4, "22");
    check_text("elevator min", 8, 48, 4, "-19");
    snap("trim_elevator");
    wing.elevator_trim_deg = -12.34;// e3edc4b より前は描けなかった
    send_wing();
    check_text("elevator -12.34", 16, 8, 0, "-12");
    check_text("elevator -12.34", 16, 59, 0, "3");
    snap("trim_below_minus_10");
    wing.aileron_trim_deg = 0.45;
    send_wing();
    check_text("aileron label", 8, 0, 0, "A");
    snap("trim_aileron");
    wing.rudder_trim_deg = 3;
    send_wing();
    check_text("rudder label", 8, 0, 4, "R");
    snap("trim_rudder");

    // 記録した機体の範囲を端から端まで。描けない値があればESP_LOGEが出る
    const int before = emu_errors;
    for(int i=-200;i<=220;++i){
        wing.elevator_trim_deg = i/10.0f;
        send_wing();
    }
    check_int("errors while sweeping -20.0 to 22.0", emu_errors-before, 0);
}

static void test_flap(void){
    printf("\nflap\n");
    send_wing_const(a320);
    wing.flaps_index = 2;
    wing.flaps_trailing_edge_left_angle = 15;
    send_wing();
    check_text("angle", 12, 20, 0, "15");
    check_text("index", 12, 13, 3, " 2/4 ");
    snap("flap");
    wing.flaps_trailing_edge_left_angle = 15.3;
    send_wing();
    check_text("0.3 degrees is drawn while shown", 12, 47, 0, "3");
    // A320neo(0.03度)とA330-300(0.4度)の揺れ。別の画面を奪わないこと
    wing.flaps_index = 0;
    wing.flaps_trailing_edge_left_angle = 0;
    send_wing();
    send_prop_mix(100, 50);
    for(int i=0;i<60;++i){
        wing.flaps_trailing_edge_left_angle = i%2 ? 0.006 : 0.41;
        send_wing();
    }
    check_text("jitter keeps the screen", 8, 0, 4, "MIX");
    wing.flaps_trailing_edge_left_angle = 1.1;
    send_wing();
    check_text("1.1 degrees switches", 12, 20, 0, " 1");
    check_text("1.1 degrees switches", 12, 47, 0, "1");
}

static void test_ap(void){
    printf("\nautopilot\n");
    send_ap_mode(MODE_FLAG_MASTER|MODE_FLAG_ALT_MODE|MODE_FLAG_HEADING_MODE|MODE_FLAG_AIRSPEED_MODE);
    check_text("row 1", 8, AP_TEXT_AREA_X_OFFSET, 0, "ALT");
    check_text("row 2", 8, AP_TEXT_AREA_X_OFFSET, 2, "HDG");
    check_text("row 3", 8, AP_TEXT_AREA_X_OFFSET, 4, "SPD");
    check_text("bank stays", 8, BANK_DIGIT_X, 4, "1");
    ap.alt = 25000;
    send_ap_var();
    check_text("altitude", 8, 0, 0, "AP ALT");
    check_text("altitude", 16, 3, 2, "25000");
    snap("ap_altitude");
    ap.vs = -1800;
    send_ap_var();
    check_text("vertical speed", 16, 3, 2, "-1800");
    snap("ap_vs");
    ap.heading = 270;
    send_ap_var();
    check_text("heading", 16, 3, 2, "270.0");
    snap("ap_heading");
    ap.airspeed = 250;
    send_ap_var();
    check_text("airspeed", 16, 3, 2, "  250");
    snap("ap_airspeed");
    display_set_battery_alert("15%");
    emu_advance(100);
    check_text("battery alert replaces SPD", 8, AP_TEXT_AREA_X_OFFSET, 4, "15%");
    check_text("bank stays with the alert", 8, BANK_DIGIT_X, 4, "1");
    snap("battery_alert");
    display_set_battery_alert(NULL);
    display_set_bank(7);
    emu_advance(100);
    check_text("SPD is back", 8, AP_TEXT_AREA_X_OFFSET, 4, "SPD");
    check_text("bank 8", 8, BANK_DIGIT_X, 4, "8");
    snap("bank_8");
}

static void put_ap_mode(uint16_t flag){
    struct AutoPilotMode d = {.mode_flag=flag};
    put(SEND_DATA_ID_AUTO_PILOT_MODE, &d, sizeof(d));
}

// AP領域とメイン領域の更新が重なっても、どちらも消えないこと
static void test_overlap(void){
    printf("\nupdates of both areas at once\n");
    send_ap_mode(0);
    put_ap_mode(MODE_FLAG_ALT_MODE);
    ap.alt = 11000;
    send_ap_var();// モードと同じ書き込みに入る
    check_text("one write: AP mode", 8, AP_TEXT_AREA_X_OFFSET, 0, "ALT");
    check_text("one write: AP altitude", 16, 3, 2, "11000");

    put_ap_mode(MODE_FLAG_VS_MODE);
    write_packet();
    ap.alt = 12000;
    send_ap_var();
    check_text("mode, then altitude: AP mode", 8, AP_TEXT_AREA_X_OFFSET, 0, "VS");
    check_text("mode, then altitude: AP altitude", 16, 3, 2, "12000");

    ap.alt = 13000;
    put(SEND_DATA_ID_AUTO_PILOT_VAR, &ap, sizeof(ap));
    write_packet();
    send_ap_mode(MODE_FLAG_ALT_MODE);
    check_text("altitude, then mode: AP mode", 8, AP_TEXT_AREA_X_OFFSET, 0, "ALT");
    check_text("altitude, then mode: AP altitude", 16, 3, 2, "13000");

    ap.alt = 14000;
    put(SEND_DATA_ID_AUTO_PILOT_VAR, &ap, sizeof(ap));
    write_packet();
    display_set_bank(2);
    emu_advance(100);
    check_text("altitude, then bank: bank", 8, BANK_DIGIT_X, 4, "3");
    check_text("altitude, then bank: AP altitude", 16, 3, 2, "14000");

    display_show_message("BATTERY LOW", NULL, NULL, true, 1000);
    send_ap_mode(MODE_FLAG_FLC_MODE);
    display_restore(1000);
    check_text("AP mode changed behind a message", 8, AP_TEXT_AREA_X_OFFSET, 0, "FLC");
}

static void test_message(void){
    static uint8_t before[PAGE_NUM][LCD_WIDTH];
    printf("\nfull screen message\n");
    memcpy(before, emu_lcd, sizeof(before));
    check_int("show", display_show_message("BATTERY LOW", "CHARGE SOON", "15%", false, 1000), ESP_OK);
    check_text("line 1 is centered", 8, 16, 0, "BATTERY LOW");
    snap("message");
    check_int("restore", display_restore(1000), ESP_OK);
    check_int("the screen comes back exactly", memcmp(before, emu_lcd, sizeof(before)), 0);
    display_show_message("BATTERY EMPTY", "SHUTTING DOWN", "TURN POWER OFF", true, 1000);
    memcpy(before, emu_lcd, sizeof(before));
    send_prop_mix(10, 10);
    check_int("sticky message ignores sim data", memcmp(before, emu_lcd, sizeof(before)), 0);
    display_restore(1000);

    // シムデータの転送中に要求が来ても、描かずに済ませないこと
    send_prop_mix(20, 20);
    wing.spoilers_pos_ratio = 25;
    put(SEND_DATA_ID_WING_VAR, &wing, sizeof(wing));
    write_packet();
    emu_advance(0);// 転送の途中で止める
    display_show_message("BATTERY LOW", NULL, NULL, true, 1000);
    check_text("message requested during a transfer", 8, 16, 0, "BATTERY LOW");
    display_restore(1000);
    check_text("the screen comes back", 8, 0, 4, "SPO");
}

int main(int argc, char **argv){
    snap_dir = argc>1 ? argv[1] : NULL;
    printf("display host tests\n");
    test_init();
    test_freq();
    test_prop_mix();
    test_trim();
    test_flap();
    test_ap();
    test_overlap();
    test_message();
    printf("\n");
    check_int("ESP_LOGE in total", emu_errors, 0);
    printf("\n%s\n", failures==0 ? "all passed" : "FAILED");
    return failures==0 ? 0 : 1;
}
