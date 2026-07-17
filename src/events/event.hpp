// MIT License © 2026 Binary Dice Games
/**
 * @file event.hpp
 * @brief genie::event -- the payload type dispatched by `event_manager`.
 */
#pragma once

#include "src/bison/bison_common.hpp"
#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <functional>

namespace bdg::genie {

/**
 * @brief One published event, as delivered to a matching subscriber's
 * `event_handler`.
 *
 * `source_id` identifies the publisher *by id*, never by pointer -- see
 * `event_manager`'s class comment ("Identifying a source by id, not by
 * pointer") for why a `dynamic_ptr`/raw pointer is deliberately not used
 * here. A default-constructed (`0`) `source_id` means a global event with no
 * single owner.
 */
struct event {
  bison::key_t channel;
  bison::key_t source_id;
  bison::dynamic_ptr params;
};

/// @brief Callback invoked synchronously, on whatever thread calls
///        `event_manager::dispatch()`, for a matching event.
using event_handler = std::function<void(const event&)>;

/// @brief Opaque handle returned by `event_manager::subscribe()`, passed
///        back to `event_manager::unsubscribe()`.
using subscription_id = std::uint64_t;

} // namespace bdg::genie
