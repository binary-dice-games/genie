// MIT License © 2026 Binary Dice Games
/**
 * @file ui_test_refs.hpp
 * @brief Test helper: point a UI component's object reference at a path.
 */
#pragma once

#include <gtest/gtest.h>

#include "src/game_ui/ui_path.hpp"
#include "src/scene/component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"

#include <memory>
#include <string>

namespace bdg::genie::test {

/// @brief Store in @p comp's reference field @p name the id of the object
///        @p path names, starting at the component's owner.
inline void link(scene& sc, bison::dynamic& comp, const char* name, const std::string& path) {
  auto owner = std::dynamic_pointer_cast<component_owner>(comp.getUserdata());
  ASSERT_TRUE(owner && owner->owner) << "attach the component before linking " << name;
  object* target = resolve_ui_path(sc, *owner->owner, path);
  ASSERT_NE(target, nullptr) << name << " -> " << path;
  comp[bison::key_t{name}] = target->id();
}

} // namespace bdg::genie::test
