// MIT License © 2026 Binary Dice Games
/**
 * @file no_udp_driver.cpp
 * @brief `make_default_net_driver()` for builds without `GENIE_ENABLE_NET`
 *        (the browser build): no driver, so hosting and joining report that
 *        networking is unavailable.
 */
#include "src/net/net_driver.hpp"

#include <memory>

namespace bdg::genie {

std::unique_ptr<net_driver> make_default_net_driver() {
  return nullptr;
}

} // namespace bdg::genie
