#include <cstdint>
#include <functional>

// MSFSにつなぎ、変化したSimVarを詰めて sim_var_change_cb に渡す。MSFSが起動するまで待つ。
// should_return を約1秒ごとに呼び、trueなら戻る。MSFSが終了して戻ったときはtrueを返す
bool data_request(std::function<void(uint8_t*, uint8_t*)> sim_var_change_cb, std::function<bool()> should_return);
