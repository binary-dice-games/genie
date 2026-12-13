// MIT License © 2026 Binary Dice Games
/// @file rigidbody_component.cpp
/// @brief Registers the RigidbodyComponent prototype and implements
///        rigidbody_component's velocity/impulse command setters.
#include "src/scene/rigidbody_component.hpp"
#include "src/net/net_attributes.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

#include "src/math/field_vector_view.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void rigidbody_component::set_linear_velocity(float x, float y) {
  vec2_field_view(*ensured_field(*this, pending_velocity_field_, "pending_velocity"_key)) = vec2{x, y};
  *ensured_field(*this, velocity_request_id_field_, "velocity_request_id"_key) = velocity_request_id() + 1;
}

void rigidbody_component::apply_linear_impulse(float x, float y) {
  vec2_field_view(*ensured_field(*this, pending_impulse_field_, "pending_impulse"_key)) = vec2{x, y};
  *ensured_field(*this, impulse_request_id_field_, "impulse_request_id"_key) = impulse_request_id() + 1;
}

void rigidbody_component::observe_velocity(float x, float y) {
  vec2_field_view(*ensured_field(*this, velocity_field_, "velocity"_key)) = vec2{x, y};
}

vec2 rigidbody_component::offset() const {
  return static_cast<vec2>(vec2_field_view(*cached_field(*this, offset_field_, "offset"_key)));
}

vec2 rigidbody_component::pending_velocity() const {
  return static_cast<vec2>(vec2_field_view(*cached_field(*this, pending_velocity_field_, "pending_velocity"_key)));
}

vec2 rigidbody_component::pending_impulse() const {
  return static_cast<vec2>(vec2_field_view(*cached_field(*this, pending_impulse_field_, "pending_impulse"_key)));
}

void register_rigidbody_component() {
  auto proto = dynamic_ptr{"RigidbodyComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("rigidbody"));
  proto->addField(
      "body_type"_rkey,
      field{
          "Static"_key,
          attr<DisplayName>("Body Type"),
          attr<Description>("One of \"Static\", \"Dynamic\", \"Kinematic\"."),
          attr<Enum>(Enum::table{{"Static", 0}, {"Dynamic", 1}, {"Kinematic", 2}}),
          attr<Category>("Body")});
  proto->addField(
      "shape"_rkey,
      field{
          "Box"_key,
          attr<DisplayName>("Shape"),
          attr<Description>("One of \"Box\", \"Circle\", \"Sprite\". \"Sprite\" uses the collider drawn on "
                            "the shown atlas image (Inspector, atlas image selected), placed on the "
                            "SpriteComponent quad; Box with Width/Height when the image has none."),
          attr<Enum>(Enum::table{{"Box", 0}, {"Circle", 1}, {"Sprite", 2}}),
          attr<Category>("Body")});
  proto->addField(
      "offset"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f},
          attr<DisplayName>("Offset"),
          attr<Description>("Collider centre relative to the object origin, in the object's local space "
                            "(scaled and rotated with it). Use it when the origin is not the sprite's "
                            "centre, e.g. an image pivot at the feet."),
          attr<Category>("Body")});
  proto->addField(
      "width"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Width"),
          attr<Description>("Box full width. Ignored unless shape is \"Box\"."),
          attr<Category>("Body")});
  proto->addField(
      "height"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Height"),
          attr<Description>("Box full height. Ignored unless shape is \"Box\"."),
          attr<Category>("Body")});
  proto->addField(
      "radius"_rkey,
      field{
          float{0.5f},
          attr<DisplayName>("Radius"),
          attr<Description>("Circle radius. Ignored unless shape is \"Circle\"."),
          attr<Category>("Body")});
  proto->addField(
      "density"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Density"),
          attr<Description>("Shape density, kg/m^2. Matches Box2D's own default."),
          attr<Category>("Material")});
  proto->addField(
      "friction"_rkey,
      field{
          float{0.6f},
          attr<DisplayName>("Friction"),
          attr<Description>("Coulomb friction coefficient, usually [0,1]. Matches Box2D's own "
                            "default."),
          attr<Category>("Material")});
  proto->addField(
      "restitution"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Restitution"),
          attr<Description>("Bounciness coefficient, usually [0,1]."),
          attr<Category>("Material")});
  proto->addField(
      "fixed_rotation"_rkey,
      field{
          false,
          attr<DisplayName>("Fixed Rotation"),
          attr<Description>("Prevent this body from rotating (maps to Box2D's motionLocks.angularZ)."),
          attr<Category>("Body")});
  proto->addField(
      "gravity_scale"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Gravity Scale"),
          attr<Description>("Scales the world gravity applied to this body."),
          attr<Category>("Body")});
  proto->addField(
      "linear_damping"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Linear Damping"),
          attr<Description>("Reduces linear velocity over time."),
          attr<Category>("Body")});
  proto->addField(
      "angular_damping"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Angular Damping"),
          attr<Description>("Reduces angular velocity over time."),
          attr<Category>("Body")});
  proto->addField(
      "velocity"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f},
          attr<Replicated>(),
          attr<DisplayName>("Velocity (read-only)"),
          attr<Description>("Last-synced linear velocity, written by physics_manager every tick. "
                            "Hand-editing this field has no effect -- use set_linear_velocity()."),
          attr<Category>("Runtime")});
  proto->addField(
      "pending_velocity"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f},
          attr<DisplayName>("Pending Velocity"),
          attr<Description>("Set by set_linear_velocity(); consumed by physics_manager's next tick."),
          attr<Category>("Runtime")});
  proto->addField(
      "velocity_request_id"_rkey,
      field{
          std::int32_t{0},
          attr<DisplayName>("Velocity Request ID"),
          attr<Description>("Bumped by every set_linear_velocity() call -- lets physics_manager "
                            "detect a new command since it last looked."),
          attr<Category>("Runtime")});
  proto->addField(
      "pending_impulse"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f},
          attr<DisplayName>("Pending Impulse"),
          attr<Description>("Set by apply_linear_impulse(); consumed by physics_manager's next tick."),
          attr<Category>("Runtime")});
  proto->addField(
      "impulse_request_id"_rkey,
      field{
          std::int32_t{0},
          attr<DisplayName>("Impulse Request ID"),
          attr<Description>("Bumped by every apply_linear_impulse() call -- lets physics_manager "
                            "detect a new command since it last looked."),
          attr<Category>("Runtime")});
  proto->addMethod(
      "set_linear_velocity"_rkey,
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
      "apply_linear_impulse"_rkey,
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
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Physics"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("rigidbody"), 40));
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
