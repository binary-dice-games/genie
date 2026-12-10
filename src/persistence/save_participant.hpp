// MIT License © 2026 Binary Dice Games
/**
 * @file save_participant.hpp
 * @brief genie::save_participant -- lets a manager or a project extension
 *        add its own data to every save (spec/43_persistence/DESIGN.md
 *        section 6.5).
 */
#pragma once

#include "src/bison/bison_object.hpp"

namespace bdg::genie {

/**
 * @brief Data a manager keeps outside the scene tree but wants in saves.
 *
 * Both methods run on the render thread with the session lock held; workers
 * never call a participant.
 */
class save_participant {
 public:
  virtual ~save_participant() = default;

  /// @brief A copy of the data to save; null saves nothing.
  virtual bison::dynamic_ptr capture() = 0;

  /// @brief Apply data a save holds; null means the save has none (it
  ///        predates this participant): reset to the default state.
  virtual void restore(const bison::dynamic_ptr& data) = 0;
};

} // namespace bdg::genie
