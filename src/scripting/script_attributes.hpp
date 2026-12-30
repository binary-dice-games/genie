// MIT License © 2026 Binary Dice Games
/**
 * @file script_attributes.hpp
 * @brief bison attributes that decide what game scripts can reach
 *        (spec/23_scripting/DESIGN.md section 7.4).
 *
 * Exposure is deny-by-default:
 *  - `Scriptable` on a **class** (`(*proto)[dynamic::CLASS].addAttribute()`)
 *    exposes every field and method of that class and its subclasses.
 *    `Component`, `Object`, `Scene` and `Layer` carry it, so every component
 *    is reachable from scripts with no further work.
 *  - `Scriptable` on a single **field or method** exposes only that member.
 *    Managers are opted in member by member this way.
 *  - `ScriptHidden` withdraws a member from an otherwise scriptable class.
 *  - `ScriptReadOnly` makes a scriptable field read-only for scripts.
 *  - `ScriptSetter` routes script writes of a field through a bison method
 *    (e.g. `pose.position` through `set_position`), so engine invariants such
 *    as culling dirty-marking hold.
 *  - `ScriptArgs` names a method's parameters in positional order, so
 *    `pose.set_position(1, 2)` works (keyword calls always work).
 *  - `ScriptUntimed` on a method that may be slow once in a while (opening a
 *    file) keeps its time out of the script's limits.
 *  - `ScriptAlias` on a component class names the shortcut scripts use on an
 *    object (`obj.pose` for `PoseComponent`).
 *
 * Like `ShaderParam`, these are plain genie-side `bison::attribute`
 * subclasses: no bison change is needed.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

/// @brief Exposes a class (and subclasses), or one member, to scripts.
class Scriptable : public bison::attribute {
 public:
  Scriptable() = default;
};

/// @brief Hides a member of a scriptable class from scripts.
class ScriptHidden : public bison::attribute {
 public:
  ScriptHidden() = default;
};

/// @brief Makes a scriptable field read-only for scripts.
class ScriptReadOnly : public bison::attribute {
 public:
  ScriptReadOnly() = default;
};

/// @brief Positional parameter names of a scriptable method.
class ScriptArgs : public bison::attribute {
 public:
  explicit ScriptArgs(std::vector<std::string> names)
      : names_(std::move(names)) {}
  const std::vector<std::string>& names() const {
    return names_;
  }

 private:
  std::vector<std::string> names_;
};

/// @brief A method whose time does not count for the script's time limits
///        (`script_vm::limits_pause`): slow engine work a script asks for
///        once. The method must not call back into Python.
class ScriptUntimed : public bison::attribute {
 public:
  ScriptUntimed() = default;
};

/**
 * @brief Routes a script write of this field through bison method @p method.
 *
 * The value is spread over the method's `ScriptArgs` in order: a 2-float
 * vector field becomes `(x, y)`, a scalar field the single argument.
 */
class ScriptSetter : public bison::attribute {
 public:
  explicit ScriptSetter(std::string method) : method_(std::move(method)) {}
  const std::string& method() const {
    return method_;
  }

 private:
  std::string method_;
};

/// @brief Script-side shortcut name of a component class (`obj.pose`).
class ScriptAlias : public bison::attribute {
 public:
  explicit ScriptAlias(std::string name) : name_(std::move(name)) {}
  const std::string& name() const {
    return name_;
  }

 private:
  std::string name_;
};

} // namespace bdg::genie
