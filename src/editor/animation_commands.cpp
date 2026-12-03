// MIT License © 2026 Binary Dice Games
/// @file animation_commands.cpp
#include "src/editor/animation_commands.hpp"

#include "src/assets/animation_asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/component.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"
#include "src/toolchains/animation_toolchain.hpp"
#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/json_write.hpp"

#include <fstream>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief Write @p data to disk the way the asset is built: source, `.meta`
///        (if new), then the "animation" toolchain.
void save_animation(context& ctx, const std::string& path, const animation_data& data) {
  const auto file = ctx.asset_manager->file_path(path);
  if (file.empty())
    return;
  if (ctx.asset_manager->source_dir().empty()) {
    if (!save_animation_binary(data, file))
      log_error(kLogAssets, "cannot write " + file.string());
    return;
  }

  const std::filesystem::path rel{path};
  const auto base = ctx.asset_manager->source_dir() / rel.parent_path() / rel.stem();
  const std::filesystem::path source = base.string() + ".animation";
  const std::filesystem::path meta = base.string() + ".meta";
  std::error_code ec;
  std::filesystem::create_directories(source.parent_path(), ec);
  {
    std::ofstream out(source, std::ios::binary | std::ios::trunc);
    out << animation_to_json(data);
    if (!out) {
      log_error(kLogAssets, "cannot write animation source " + source.string());
      return;
    }
  }
  if (!std::filesystem::exists(meta)) {
    std::ofstream out(meta, std::ios::trunc);
    out << "{\"toolchain\":\"animation\",\"sources\":[{\"role\":\"animation\",\"path\":"
        << toolchains::json_string(source.filename().string()) << "}]}\n";
  }

  toolchains::toolchain_registry registry;
  toolchains::register_animation_toolchain(registry);
  toolchains::asset_processor_options options;
  options.assets_dir = ctx.asset_manager->source_dir();
  options.output_dir = ctx.resource_dir;
  options.only_meta = meta;
  options.worker_count = 1;
  options.force = true;
  for (const auto& r : toolchains::asset_processor{options, registry}.run())
    if (!r.success)
      log_error(kLogAssets, "animation bake failed: " + r.error);
}

} // namespace

// ── edit_animation_command ───────────────────────────────────────────────────

edit_animation_command::edit_animation_command(
    std::string path,
    animation_data before,
    animation_data after,
    std::string label)
    : path_(std::move(path)),
      before_(std::move(before)),
      after_(std::move(after)),
      label_text_(std::move(label)) {}

void edit_animation_command::redo(context& ctx) {
  apply(ctx, after_);
}

void edit_animation_command::undo(context& ctx) {
  apply(ctx, before_);
}

bool edit_animation_command::try_merge(editor_command& next) {
  auto* other = dynamic_cast<edit_animation_command*>(&next);
  if (!other || other->path_ != path_)
    return false;
  after_ = other->after_;
  label_text_ = other->label_text_;
  return true;
}

void edit_animation_command::apply(context& ctx, const animation_data& data) {
  if (!ctx.asset_manager)
    return;
  auto loaded = ctx.asset_manager->find(path_, "AnimationAsset"_key);
  if (auto* asset = dynamic_cast<animation_asset*>(loaded.get()))
    asset->set_data(data);
  save_animation(ctx, path_, data);
}

// ── create_animation_command ─────────────────────────────────────────────────

void create_animation_command::redo(context& ctx) {
  if (!ctx.asset_manager)
    return;
  animation_data data;
  data.add_clip("idle");
  if (!asset_)
    asset_ = dynamic::create_instance("genie"_key, "AnimationAsset"_key);
  auto* animations = dynamic_cast<animation_asset*>(asset_.get());
  if (!animations)
    return;
  animations->set_data(data);
  ctx.asset_manager->add(path_, std::static_pointer_cast<asset>(asset_));
  save_animation(ctx, path_, data);
}

void create_animation_command::undo(context& ctx) {
  if (!ctx.asset_manager)
    return;
  ctx.asset_manager->unload(path_, "AnimationAsset"_key);
  std::error_code ec;
  std::filesystem::remove(ctx.asset_manager->file_path(path_), ec);
  if (ctx.asset_manager->source_dir().empty())
    return;
  const std::filesystem::path rel{path_};
  const auto base = (ctx.asset_manager->source_dir() / rel.parent_path() / rel.stem()).string();
  for (const char* extension : {".animation", ".meta", ".info"})
    std::filesystem::remove(base + extension, ec);
}

// ── animation_preview ────────────────────────────────────────────────────────

void animation_preview::apply(context& ctx, const object_ref& root, const anim_clip& clip, float frame) {
  if (active() && !(root == root_))
    restore(ctx);
  root_ = root;
  object* obj = resolve_object(ctx, root);
  if (!obj)
    return;
  for (const bound_track& bt : bind_clip(*obj, clip, nullptr)) {
    const auto value = sample_track(*bt.track, frame);
    if (!value)
      continue;
    remember(root, bt.property);
    bt.property.write(*value);
  }
}

void animation_preview::remember(const object_ref& root, const property_ref& property) {
  root_ = root;
  const property_id id = property.id();
  if (!originals_.count(id))
    if (auto current = property.read())
      originals_.emplace(id, original{property.component_key, property.obj->id(), property.field, property.type,
                                 std::move(*current)});
}

void animation_preview::restore(context& ctx) {
  // Looked up by id: an object or component may be gone since it was written.
  for (const auto& [id, saved] : originals_) {
    object* obj = resolve_object(ctx, object_ref{root_.scene_name, saved.object_id});
    if (!obj)
      continue;
    component* comp = saved.component.id ? obj->find_component(saved.component) : nullptr;
    if (saved.component.id && !comp)
      continue;
    property_ref property{obj, comp, saved.component, saved.field, saved.type, false};
    property.write(saved.value);
  }
  originals_.clear();
}

} // namespace bdg::genie
