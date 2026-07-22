// MIT License © 2026 Binary Dice Games
/// @file rigidbody_component.cpp
/// @brief Registers the RigidbodyComponent prototype and implements
///        rigidbody_component's velocity/impulse command setters.
#include "src/scene/rigidbody_component.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void rigidbody_component::set_linear_velocity(float x, float y) {
  (*this)["pending_velocity_x"_key] = x;
  (*this)["pending_velocity_y"_key] = y;
  (*this)["velocity_request_id"_key] = (*this)["velocity_request_id"_key].as<std::int32_t>() + 1;
}

void rigidbody_component::apply_linear_impulse(float x, float y) {
  (*this)["pending_impulse_x"_key] = x;
  (*this)["pending_impulse_y"_key] = y;
  (*this)["impulse_request_id"_key] = (*this)["impulse_request_id"_key].as<std::int32_t>() + 1;
}

void register_rigidbody_component() {
  auto proto = dynamic_ptr{"RigidbodyComponent"_key, {}};
  proto->addField(
      "body_type"_key,
      field{
          "Static"_key,
          attr<DisplayName>("Body Type"),
          attr<Description>("One of \"Static\", \"Dynamic\", \"Kinematic\"."),
          attr<Category>("Body")});
  proto->addField(
      "shape"_key,
      field{
          "Box"_key,
          attr<DisplayName>("Shape"),
          attr<Description>("One of \"Box\", \"Circle\"."),
          attr<Category>("Body")});
  proto->addField(
      "width"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Width"),
          attr<Description>("Box full width. Ignored unless shape is \"Box\"."),
          attr<Category>("Body")});
  proto->addField(
      "height"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Height"),
          attr<Description>("Box full height. Ignored unless shape is \"Box\"."),
          attr<Category>("Body")});
  proto->addField(
      "radius"_key,
      field{
          float{0.5f},
          attr<DisplayName>("Radius"),
          attr<Description>("Circle radius. Ignored unless shape is \"Circle\"."),
          attr<Category>("Body")});
  proto->addField(
      "density"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Density"),
          attr<Description>("Shape density, kg/m^2. Matches Box2D's own default."),
          attr<Category>("Material")});
  proto->addField(
      "friction"_key,
      field{
          float{0.6f},
          attr<DisplayName>("Friction"),
          attr<Description>("Coulomb friction coefficient, usually [0,1]. Matches Box2D's own "
                            "default."),
          attr<Category>("Material")});
  proto->addField(
      "restitution"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Restitution"),
          attr<Description>("Bounciness coefficient, usually [0,1]."),
          attr<Category>("Material")});
  proto->addField(
      "fixed_rotation"_key,
      field{
          false,
          attr<DisplayName>("Fixed Rotation"),
          attr<Description>("Prevent this body from rotating (maps to Box2D's motionLocks.angularZ)."),
          attr<Category>("Body")});
  proto->addField(
      "gravity_scale"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Gravity Scale"),
          attr<Description>("Scales the world gravity applied to this body."),
          attr<Category>("Body")});
  proto->addField(
      "linear_damping"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Linear Damping"),
          attr<Description>("Reduces linear velocity over time."),
          attr<Category>("Body")});
  proto->addField(
      "angular_damping"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Angular Damping"),
          attr<Description>("Reduces angular velocity over time."),
          attr<Category>("Body")});
  proto->addField(
      "velocity_x"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Velocity X (read-only)"),
          attr<Description>("Last-synced linear velocity X, written by physics_manager every tick. "
                            "Hand-editing this field has no effect -- use set_linear_velocity()."),
          attr<Category>("Runtime")});
  proto->addField(
      "velocity_y"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Velocity Y (read-only)"),
          attr<Description>("Last-synced linear velocity Y, written by physics_manager every tick. "
                            "Hand-editing this field has no effect -- use set_linear_velocity()."),
          attr<Category>("Runtime")});
  proto->addField(
      "pending_velocity_x"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Pending Velocity X"),
          attr<Description>("Set by set_linear_velocity(); consumed by physics_manager's next tick."),
          attr<Category>("Runtime")});
  proto->addField(
      "pending_velocity_y"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Pending Velocity Y"),
          attr<Description>("Set by set_linear_velocity(); consumed by physics_manager's next tick."),
          attr<Category>("Runtime")});
  proto->addField(
      "velocity_request_id"_key,
      field{
          std::int32_t{0},
          attr<DisplayName>("Velocity Request ID"),
          attr<Description>("Bumped by every set_linear_velocity() call -- lets physics_manager "
                            "detect a new command since it last looked."),
          attr<Category>("Runtime")});
  proto->addField(
      "pending_impulse_x"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Pending Impulse X"),
          attr<Description>("Set by apply_linear_impulse(); consumed by physics_manager's next tick."),
          attr<Category>("Runtime")});
  proto->addField(
      "pending_impulse_y"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Pending Impulse Y"),
          attr<Description>("Set by apply_linear_impulse(); consumed by physics_manager's next tick."),
          attr<Category>("Runtime")});
  proto->addField(
      "impulse_request_id"_key,
      field{
          std::int32_t{0},
          attr<DisplayName>("Impulse Request ID"),
          attr<Description>("Bumped by every apply_linear_impulse() call -- lets physics_manager "
                            "detect a new command since it last looked."),
          attr<Category>("Runtime")});
  proto->addMethod(
      "set_linear_velocity"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<rigidbody_component&>(self).set_linear_velocity(
                p.as<float>("x"_key), p.as<float>("y"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_linear_velocity"),
          attr<Description>("Request an authoritative linear velocity override, applied on the next "
                            "physics tick. Params: \"x\" (float), \"y\" (float).")});
  proto->addMethod(
      "apply_linear_impulse"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<rigidbody_component&>(self).apply_linear_impulse(
                p.as<float>("x"_key), p.as<float>("y"_key));
            return dynamic{};
          },
          attr<DisplayName>("apply_linear_impulse"),
          attr<Description>("Request a one-shot linear impulse, applied on the next physics tick. "
                            "Params: \"x\" (float), \"y\" (float).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Rigidbody Component"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Configures a Box2D rigid body + collider for the owning object, simulated "
                        "by physics_manager."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<rigidbody_component>("genie"_key, "RigidbodyComponent"_key));
}

} // namespace bdg::genie
