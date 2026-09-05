// ホストでファームウェアのロジックをテストするためのスタブ。
// ESP-IDFのビルドでは使われない(tools/run_host_tests.py だけが -I でこれを見る)。
// ログはstderrへ出す。テストの判定はstdoutの出力と突き合わせるため。
#pragma once
#include <stdio.h>

#define ESP_LOGE(tag, fmt, ...) fprintf(stderr, "E %s: " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) fprintf(stderr, "W %s: " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) fprintf(stderr, "I %s: " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) fprintf(stderr, "D %s: " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGV(tag, fmt, ...) fprintf(stderr, "V %s: " fmt "\n", tag, ##__VA_ARGS__)
