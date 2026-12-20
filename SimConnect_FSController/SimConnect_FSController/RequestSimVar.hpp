#include <cstdint>
#include <functional>

void data_request(std::function<void(uint8_t*, uint8_t*)> sim_var_change_cb);
