/*
 * encoder_bank.c のホストテスト。実機もESP-IDFも要らない。
 *
 * 実行:  python FSController/tools/run_host_tests.py
 * 終了コード: 失敗があれば1
 *
 * .c を直接includeしてファイル内staticの状態を覗く。パルス生成は時間で決まる
 * 状態機械で、外から見えるのはHIDレポートのビットだけなので、そうしないと
 * 実機に焼いてMSFSごしに見るしか確かめる方法が無くなる。
 *
 * ★ 期待値はPULSE_TICKS / GAP_TICKS / PENDING_MAX から組み立てている。
 *   Q6(encoder_bank.md)でパルス幅を変えてもテストはそのまま使えること。
 */
// 測定用の一時コード(仮想回転の注入)は無効にして、本来の動作を検査する
#define ENCODER_BANK_TEST_ROTATION 0
#include "../main/encoder_bank.c"

#include <stdlib.h>
#include <string.h>

static int failures = 0;
static uint8_t buttons[ENCODER_BANK_BUTTON_BYTES];

// LCDはホストに無いので受け止める。ついでに何を渡されたかを見る。
static int display_bank_calls = 0;
static int display_bank_last = -1;
esp_err_t display_set_bank(uint8_t bank){
    ++display_bank_calls;
    display_bank_last = bank;
    return ESP_OK;
}

static void check_str(const char *what, const char *got, const char *want){
    if(strcmp(got, want)==0){
        printf("  ok   %-46s %s\n", what, got);
    }else{
        printf("  FAIL %-46s got  %s\n", what, got);
        printf("       %-46s want %s\n", "", want);
        ++failures;
    }
}

static void check_int(const char *what, int got, int want){
    if(got==want){
        printf("  ok   %-46s %d\n", what, got);
    }else{
        printf("  FAIL %-46s got %d, want %d\n", what, got, want);
        ++failures;
    }
}

// 1周期(20ms)進め、そのレポートでダイヤル1が出す向きを返す。
static int tick_dial(int diff){
    const int dir = step_pulse(0, diff);
    for(int i=1;i<4;++i)
        step_pulse(i, 0);
    return dir;
}

// 1周期進める。ダイヤルはdial_indexの1本だけ動かす。
// バンク切り替えとビット配置はこちらの経路でしか見られない。
static void tick_n(uint8_t raw_buttons, int dial_index, int diff){
    int8_t d[4] = {0, 0, 0, 0};
    d[dial_index] = (int8_t)diff;
    encoder_bank_update(raw_buttons, &d, &buttons);
}

static void tick(uint8_t raw_buttons, int diff){
    tick_n(raw_buttons, 0, diff);
}

static int set_bit_count(void){
    int n = 0;
    for(int i=0;i<ENCODER_BANK_BUTTON_BYTES;++i)
        for(int b=0;b<8;++b)
            if(buttons[i] & (1<<b))
                ++n;
    return n;
}

// 立っているビットの番号(0始まり)。1つも無ければ-1、複数あれば最も小さいもの。
static int first_set_bit(void){
    for(int i=0;i<ENCODER_BANK_BUTTON_BYTES;++i)
        for(int b=0;b<8;++b)
            if(buttons[i] & (1<<b))
                return i*8 + b;
    return -1;
}

// ちょうど1つだけ、期待する番号のビットが立っていること。
// 使っていないバンクが0のままであることも、これで一緒に見ている。
static void check_only_bit(const char *what, int want_index){
    char label[80];
    if(first_set_bit()==want_index && set_bit_count()==1){
        printf("  ok   %-46s button %d\n", what, want_index+1);
        return;
    }
    snprintf(label, sizeof(label), "%s (button %d)", what, want_index+1);
    check_int(label, first_set_bit(), want_index);
    check_int("  exactly one bit set", set_bit_count(), 1);
}

// バンク0から数えてn回進めた状態にする。
static void goto_bank(int n){
    encoder_bank_init();
    encoder_bank_reset();
    tick(0, 0);// リセット直後の1周期は立ち上がりを作らないので、先に空読みさせる
    for(int k=0;k<n;++k){
        tick(1<<BANK_NEXT_BUTTON_BIT, 0);
        tick(0, 0);
    }
}

static char sym(int dir){
    if(dir > 0) return '+';
    if(dir < 0) return '-';
    return '.';
}

// 「countsカウントが一度に届いたときの波形」を定数から組み立てる。
// 1カウントぶんがパルスPULSE_TICKS周期 + ギャップGAP_TICKS周期。
// PENDING_MAXを超えたぶんは捨てられるので出てこない。
static void build_expected(char *dst, int ticks, int counts){
    if(counts > PENDING_MAX)
        counts = PENDING_MAX;
    if(counts < -PENDING_MAX)
        counts = -PENDING_MAX;
    const char c = counts<0 ? '-' : '+';
    int n = 0;
    for(int k=0;k<abs(counts);++k){
        for(int j=0;j<PULSE_TICKS && n<ticks;++j)
            dst[n++] = c;
        for(int j=0;j<GAP_TICKS && n<ticks;++j)
            dst[n++] = '.';
    }
    while(n<ticks)
        dst[n++] = '.';
    dst[n] = '\0';
}

static void test_waveform(const char *what, int counts, int ticks){
    char got[128], want[128];
    encoder_bank_reset();
    for(int t=0;t<ticks;++t)
        got[t] = sym(tick_dial(t==0 ? counts : 0));
    got[ticks] = '\0';
    build_expected(want, ticks, counts);
    check_str(what, got, want);
    check_int("  backlog drained", pending[0], 0);
}

int main(void){
    printf("encoder_bank host tests (pulse %d ticks, gap %d ticks, cap %d)\n",
           PULSE_TICKS, GAP_TICKS, PENDING_MAX);

    printf("\npulse shape\n");
    encoder_bank_init();
    test_waveform("1 count", 1, 8);
    test_waveform("3 counts arriving together", 3, 12);
    test_waveform("counter-clockwise", -2, 8);
    test_waveform("more counts than the cap holds", 40, 32);

    printf("\nbank change drops the pulse and the backlog\n");
    encoder_bank_init();
    encoder_bank_reset();
    tick(0, 0);// リセット直後の1周期は立ち上がりを作らないので、先に空読みさせる
    for(int t=0;t<3;++t)
        tick_dial(t==0 ? 4 : 0);
    check_int("backlog before the press", pending[0], 4-1);
    tick(1<<BANK_NEXT_BUTTON_BIT, 0);
    check_int("backlog after the press", pending[0], 0);
    check_int("pulse after the press", pulse_left[0], 0);
    check_int("gap after the press", gap_left[0], 0);
    check_int("bank", current_bank, 1);

    printf("\na switch held across a reconnect must not step the bank\n");
    encoder_bank_init();
    encoder_bank_reset();
    for(int t=0;t<3;++t)
        tick(1<<BANK_NEXT_BUTTON_BIT, 0);// 接続した時点で押されたまま
    check_int("held down", current_bank, 0);
    tick(0, 0);// 離す
    tick(1<<BANK_NEXT_BUTTON_BIT, 0);// 押し直す
    check_int("pressed again", current_bank, 1);

    printf("\nbanks wrap at both ends\n");
    encoder_bank_init();
    encoder_bank_reset();
    tick(0, 0);
    for(int t=0;t<ENCODER_BANK_NUM;++t){
        tick(1<<BANK_NEXT_BUTTON_BIT, 0);
        tick(0, 0);
    }
    check_int("forward all the way round", current_bank, 0);
    tick(1<<BANK_PREV_BUTTON_BIT, 0);
    check_int("one step back from the first", current_bank, ENCODER_BANK_NUM-1);

    printf("\nboth switches in one poll cancel out\n");
    encoder_bank_init();
    encoder_bank_reset();
    tick(0, 0);
    tick((1<<BANK_NEXT_BUTTON_BIT)|(1<<BANK_PREV_BUTTON_BIT), 0);
    check_int("bank", current_bank, 0);

    printf("\nbit layout: bank*%d + n\n", ENCODER_BANK_BUTTONS_PER_BANK);
    goto_bank(0);
    tick(1<<0, 0);
    check_only_bit("SW1 in bank 1", 0);
    goto_bank(0);
    tick(1<<3, 0);
    check_only_bit("SW4 in bank 1", 3);
    goto_bank(0);
    tick(0, 1);
    check_only_bit("E1 one way in bank 1", 4);
    goto_bank(0);
    tick(0, -1);
    check_only_bit("E1 the other way sits next to it", 5);
    goto_bank(3);
    tick(1<<0, 0);
    check_only_bit("SW1 in bank 4 moves by three banks", 3*ENCODER_BANK_BUTTONS_PER_BANK);
    goto_bank(ENCODER_BANK_NUM-1);
    tick_n(0, 3, -1);
    check_only_bit("E4 the second way in the last bank is the last button",
                   ENCODER_BANK_BUTTON_NUM-1);

    printf("\nthe bank switches are not reported\n");
    goto_bank(0);
    tick(1<<BANK_NEXT_BUTTON_BIT, 0);
    check_int("bits set while stepping the bank", set_bit_count(), 0);
    check_int("bank did step", current_bank, 1);
    tick(1<<BANK_PREV_BUTTON_BIT, 0);
    check_int("bits set while stepping back", set_bit_count(), 0);

    printf("\ntwo controls at once\n");
    goto_bank(0);
    tick_n(1<<0, 1, 1);// SW1 held while E2 turns
    check_int("bits set", set_bit_count(), 2);
    check_int("lowest is SW1", first_set_bit(), 0);
    check_int("byte holding E2", buttons[0] & (1<<6), 1<<6);// bank0: n=6 -> bit 6

    printf("\nthe display is told the bank, and only when it changes\n");
    encoder_bank_init();
    check_int("told at startup", display_bank_last, 0);
    encoder_bank_reset();
    tick(0, 0);
    display_bank_calls = 0;
    tick(1<<BANK_NEXT_BUTTON_BIT, 0);
    check_int("told after a step", display_bank_last, 1);
    check_int("told once", display_bank_calls, 1);
    for(int t=0;t<5;++t)
        tick(1<<BANK_NEXT_BUTTON_BIT, 0);// 押しっぱなし
    check_int("still once while held", display_bank_calls, 1);

    printf("\n%s\n", failures==0 ? "all passed" : "FAILED");
    return failures==0 ? 0 : 1;
}
