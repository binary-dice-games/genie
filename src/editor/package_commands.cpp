// MIT License © 2026 Binary Dice Games
/**
 * @file package_commands.cpp
 * @brief Implements set_scene_packages_command and objects_using_package().
 */
#include "src/editor/package_commands.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/scene_manager.hpp"

#include "src/loading/asset_dependencies.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

std::vector<std::string> current_packages(context& ctx, key_t scene_name) {
  scene_ptr sc = ctx.scene_manager ? ctx.scene_manager->find(scene_name) : nullptr;
  return sc ? sc->packages() : std::vector<std::string>{};
}

std::string join(const std::vector<std::string>& names) {
  std::string out;
  for (const auto& n : names)
    out += (out.empty() ? "" : ", ") + n;
  return out.empty() ? std::string{"none"} : out;
}

} // namespace

set_scene_packages_command::set_scene_packages_command(key_t scene_name, std::vector<std::string> packages)
    : scene_name_(scene_name), new_(std::move(packages)) {}

std::unique_ptr<set_scene_packages_command> set_scene_packages_command::link(
    context& ctx, key_t scene_name, const std::string& package) {
  auto list = current_packages(ctx, scene_name);
  if (std::find(list.begin(), list.end(), package) == list.end())
    list.push_back(package);
  return std::make_unique<set_scene_packages_command>(scene_name, std::move(list));
}

std::unique_ptr<set_scene_packages_command> set_scene_packages_command::unlink(
    context& ctx, key_t scene_name, const std::string& package) {
  auto list = current_packages(ctx, scene_name);
  list.erase(std::remove(list.begin(), list.end(), package), list.end());
  return std::make_unique<set_scene_packages_command>(scene_name, std::move(list));
}

std::string set_scene_packages_command::describe(context& ctx) const {
  const auto before = current_packages(ctx, scene_name_);
  for (const auto& n : new_)
    if (std::find(before.begin(), before.end(), n) == before.end())
      return "Link Package \"" + n + "\"";
  for (const auto& n : before)
    if (std::find(new_.begin(), new_.end(), n) == new_.end())
      return "Unlink Package \"" + n + "\"";
  return "Set Linked Packages (" + join(new_) + ")";
}

void set_scene_packages_command::redo(context& ctx) {
  scene_ptr sc = ctx.scene_manager ? ctx.scene_manager->find(scene_name_) : nullptr;
  if (!sc)
    return;
  if (!captured_) {
    old_ = sc->packages();
    captured_ = true;
  }
  sc->set_packages(new_);
}

void set_scene_packages_command::undo(context& ctx) {
  scene_ptr sc = ctx.scene_manager ? ctx.scene_manager->find(scene_name_) : nullptr;
  if (sc && captured_)
    sc->set_packages(old_);
}

std::vector<std::string> objects_using_package(context& ctx, key_t scene_name, const std::string& package) {
  std::vector<std::string> out;
  scene_ptr sc = ctx.scene_manager ? ctx.scene_manager->find(scene_name) : nullptr;
  if (!sc || !ctx.package_manager)
    return out;
  sc->for_each_layer_ordered([&](key_t, layer& lyr) {
    const auto* objects = lyr.findField<dynamic_ptr>("objects"_key);
    if (!objects || !*objects)
      return;
    (*objects)->forEach([&](key_t, const field& f) {
      auto* obj = f.is<dynamic_ptr>() ? dynamic_cast<object*>(f.as<dynamic_ptr>().get()) : nullptr;
      if (!obj)
        return;
      std::vector<asset_dependency> deps;
      collect_object_dependencies(*obj, deps);
      for (const auto& d : deps) {
        std::string file = d.path.substr(0, d.path.find('#'));
        if (ctx.package_manager->find_package(file) == package) {
          out.push_back(obj->get_as<std::string>("name"_key, std::string{"#"} + std::to_string(obj->id().id)));
          break;
        }
      }
    });
  });
  return out;
}

key_t edited_scene(context& ctx) {
  if (ctx.editor_manager) {
    const key_t k = ctx.editor_manager->active_scene();
    if (k.id != 0U && ctx.scene_manager && ctx.scene_manager->find(k))
      return k;
  }
  return ctx.scene_manager ? ctx.scene_manager->active() : key_t{0U};
}

std::vector<std::string> scene_visible_set(context& ctx, key_t scene_name) {
  if (!ctx.package_manager || ctx.package_manager->package_names().empty())
    return {};
  scene_ptr sc = ctx.scene_manager ? ctx.scene_manager->find(scene_name) : nullptr;
  if (!sc)
    return {};
  const std::string path = ctx.editor_manager ? ctx.editor_manager->scene_path(scene_name) : std::string{};
  return ctx.package_manager->visible_set_of(path, sc->packages());
}

std::string unlinked_package_of(context& ctx, key_t scene_name, const std::string& asset_path) {
  if (!ctx.package_manager || scene_name.id == 0U)
    return {};
  const std::string package = ctx.package_manager->find_package(asset_path.substr(0, asset_path.find('#')));
  if (package.empty())
    return {};
  const auto visible = scene_visible_set(ctx, scene_name);
  if (visible.empty() || std::find(visible.begin(), visible.end(), package) != visible.end())
    return {};
  return package;
}

drop_link_scope::drop_link_scope(context& ctx, key_t scene_name, const std::string& asset_path) : ctx_(ctx) {
  const std::string package = unlinked_package_of(ctx, scene_name, asset_path);
  if (package.empty() || !ctx.editor_manager)
    return;
  group_ = ctx.editor_manager->begin_group("Link Package \"" + package + "\" and Drop");
  if (ctx.editor_manager->execute(ctx, set_scene_packages_command::link(ctx, scene_name, package))) {
    linked_ = package;
    log_info(kLogEditor, "linked package \"" + package + "\" to the scene for " + asset_path);
  }
}

drop_link_scope::~drop_link_scope() {
  if (group_)
    ctx_.editor_manager->end_group();
}

} // namespace bdg::genie
