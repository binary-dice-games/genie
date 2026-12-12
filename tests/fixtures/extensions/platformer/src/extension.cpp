// MIT License © 2026 Binary Dice Games
/// @file extension.cpp
/// @brief The platformer example extension.
#include "platformer_controller.hpp"

#include "src/extensions/extension.hpp"
#include "src/input/input_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/net/network_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/object.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"

namespace platformer {

using namespace bdg::bison;
namespace genie = bdg::genie;

class platformer_extension : public genie::extension {
 public:
  const char* name() const override { return "platformer"; }

  void register_classes() override { register_player_controller(); }

  void on_tick(genie::context& ctx, genie::scene& sc, float) override {
    const float move = ctx.input_manager->action_value("move");
    const bool jump = ctx.input_manager->action_pressed("jump");
    sc.for_each_component<player_controller>(
        "PlatformerPlayerController"_key, [&](genie::layer&, genie::object& obj, player_controller& controller) {
          auto* body = dynamic_cast<genie::rigidbody_component*>(obj.find_component("RigidbodyComponent"_key));
          if (!body || ctx.network_manager->is_remote(obj))
            return;
          float vy = static_cast<genie::vec2>(genie::vec2_field_view((*body)["velocity"_key])).y;
          if (jump && grounded(ctx, sc, obj, *body))
            vy = -controller.get_as<float>("jump_speed"_key, 200.0f); // y is down
          body->set_linear_velocity(move * controller.get_as<float>("run_speed"_key, 100.0f), vy);
        });
  }

 private:
  // A ray from the body's centre to just below its feet.
  static bool grounded(genie::context& ctx, genie::scene& sc, genie::object& obj, genie::rigidbody_component& body) {
    const auto world = obj.world_transform();
    const float half = 0.5f * body.get_as<float>("height"_key, 1.0f);
    genie::ray_cast_options options;
    options.ignore_object = obj.id();
    return ctx.physics_manager
        ->ray_cast(sc, {world.tx, world.ty}, {world.tx, world.ty + half + 1.0f}, options)
        .has_value();
  }
};

} // namespace platformer

GENIE_DEFINE_EXTENSION(platformer::platformer_extension)
