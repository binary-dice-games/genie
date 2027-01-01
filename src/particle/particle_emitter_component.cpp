// MIT License © 2026 Binary Dice Games
/// @file particle_emitter_component.cpp
/// @brief Registers the ParticleEmitterComponent prototype and implements
///        its cached atlas resolution.
#include "src/particle/particle_emitter_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/editor/editor_icons.hpp"

#include "src/math/field_vector_view.hpp"

#include <algorithm>

namespace bdg::genie {

using namespace bdg::bison;

void particle_emitter_component::set_image(const std::string& reference, asset_manager& manager) {
  *ensured_field(*this, image_field_, "image"_key) = reference;
  source(manager);
}

const atlas_ref& particle_emitter_component::source(asset_manager& manager) {
  const auto& reference = cached_field(*this, image_field_, "image"_key)->as<std::string>();
  source_.update(manager, reference, sprite_animation());
  if (!source_.animated() || source_.frame_count() > 0)
    return source_;
  image_ref_.update(manager, reference);
  return image_ref_;
}

atlas_asset* particle_emitter_component::resolved_atlas(asset_manager& manager) {
  return source(manager).atlas();
}

std::string particle_emitter_component::base_name() const {
  const auto& reference = cached_field(*this, image_field_, "image"_key)->as<std::string>();
  auto split = split_atlas_reference(reference);
  return split ? split->second : std::string{};
}

std::string particle_emitter_component::atlas_path() const {
  const auto& reference = cached_field(*this, image_field_, "image"_key)->as<std::string>();
  auto split = split_atlas_reference(reference);
  return split ? split->first : std::string{};
}

vec2 particle_emitter_component::initial_speed() const {
  return as_vector<vec2>(*cached_field(*this, initial_speed_field_, "initial_speed"_key));
}

vec2 particle_emitter_component::life() const {
  return as_vector<vec2>(*cached_field(*this, life_field_, "life"_key));
}

vec2 particle_emitter_component::size() const {
  return as_vector<vec2>(*cached_field(*this, size_field_, "size"_key));
}

color4 particle_emitter_component::tint_min() const {
  return as_vector<color4>(*cached_field(*this, tint_min_field_, "tint_min"_key));
}

color4 particle_emitter_component::tint_max() const {
  return as_vector<color4>(*cached_field(*this, tint_max_field_, "tint_max"_key));
}

std::span<const vec2> particle_emitter_component::frame_curve() const {
  return as_array<vec2>(*cached_field(*this, frame_curve_field_, "frame_curve"_key));
}

std::span<const vec2> particle_emitter_component::size_curve() const {
  return as_array<vec2>(*cached_field(*this, size_curve_field_, "size_curve"_key));
}

vec2 particle_emitter_component::pair(field_cache& cache, const char* name) const {
  return as_vector<vec2>(*cached_field(*this, cache, key_t{name}));
}

void particle_emitter_component::set_playing(bool playing) {
  *ensured_field(*this, playing_field_, "playing"_key) = playing;
}

void particle_emitter_component::play() {
  requests_.start = true;
  requests_.stop = false;
  set_playing(true);
}

void particle_emitter_component::stop(bool clear) {
  requests_.start = false;
  requests_.stop = true;
  if (clear) { // also what was to be born
    requests_.clear = true;
    requests_.burst = 0;
  }
  set_playing(false);
}

void particle_emitter_component::burst(int32_t count) {
  constexpr int32_t kMost = 1 << 20;
  requests_.burst = std::min(requests_.burst + std::clamp(count, 0, kMost), kMost);
}

std::span<const color_curve_key> particle_emitter_component::tint_curve() const {
  return as_array<color_curve_key>(*cached_field(*this, tint_curve_field_, "tint_curve"_key));
}

rect particle_emitter_component::bounds() const {
  return as_vector<rect>(*cached_field(*this, bounds_field_, "bounds"_key));
}

namespace {

void add_shape_and_cycle_fields(dynamic& proto) {
  register_shape_fields(proto,
      {.kinds = {shape_kind::point, shape_kind::box, shape_kind::circle, shape_kind::line, shape_kind::polygon,
           shape_kind::spline},
          .default_shape = "Point",
          .width = 64.0f,
          .height = 64.0f,
          .radius = 32.0f,
          .points = {{-32.0f, 0.0f}, {32.0f, 0.0f}},
          .order = 20,
          .description = "Where particles are born.",
          .color = 0xFF9650});
  proto.addField("emit_from"_rkey,
      field{"Area"_rkey, attr<DisplayName>("Emit From"),
          attr<Description>("\"Area\": anywhere inside the shape. \"Edge\": only on its outline. Shapes without an "
                            "area always use their outline."),
          attr<Enum>(Enum::table{{"Area", 0}, {"Edge", 1}}), attr<Category>("Shape"), attr<Order>(28)});
  proto.addField("emit_direction"_rkey,
      field{"Forward"_rkey, attr<DisplayName>("Emit Direction"),
          attr<Description>("Where new particles go. \"Forward\": the object's local +X. \"Outward\": away from the "
                            "shape's outline; of an open line, to the right of its direction."),
          attr<Enum>(Enum::table{{"Forward", 0}, {"Outward", 1}}), attr<Category>("Shape"), attr<Order>(29)});
  (void)"Edge"_rkey;
  (void)"Outward"_rkey;
  proto.addField("burst_count"_rkey,
      field{std::vector<float>{0.0f, 0.0f}, attr<DisplayName>("Burst Count"),
          attr<Description>("Particles (min, max) born at once when a cycle starts."), attr<Category>("Spawning"),
          attr<Order>(5)});
  proto.addField("duration"_rkey,
      field{float{0.0f}, attr<DisplayName>("Duration"),
          attr<Description>("Length of a cycle in seconds, during which Spawn Rate applies. 0: without end if Loop is "
                            "on, otherwise only the burst."),
          attr<Category>("Spawning"), attr<Order>(5)});
  proto.addField("loop"_rkey,
      field{true, attr<DisplayName>("Loop"),
          attr<Description>("Start the next cycle at the end of one. Off: a one-shot effect, which turns Playing off "
                            "when it ends."),
          attr<Category>("Spawning"), attr<Order>(5)});
  proto.addField("destroy_when_done"_rkey,
      field{false, attr<DisplayName>("Destroy When Done"),
          attr<Description>("Remove the object with its children once the emitter has stopped and its last particle is "
                            "gone. Waits for emitters on its children."),
          attr<Category>("Spawning"), attr<Order>(5)});
}

void add_motion_fields(dynamic& proto) {
  proto.addField("curve_time"_rkey,
      field{"Seconds"_rkey, attr<DisplayName>("Curve Time"),
          attr<Description>("The time of this emitter's curves. \"Seconds\": since the particle's birth. \"Life\": 0 "
                            "at its birth, 1 at its death, however long it lives."),
          attr<Enum>(Enum::table{{"Seconds", 0}, {"Life", 1}}), attr<Category>("Appearance"), attr<Order>(8)});
  (void)"Life"_rkey;
  proto.addField("size_curve"_rkey,
      field{std::vector<float>{}, attr<DisplayName>("Size Curve"),
          attr<Description>("Flat (time, factor) keyframe pairs, linear interpolation, multiplied with the particle's "
                            "size at its current age. Empty means no change."),
          attr<Category>("Appearance"), attr<Order>(10),
          attr<ParticleCurve>(curve_interpolation::linear, /*value_components=*/1, /*domain_max=*/5.0f,
              /*value_min=*/0.0f, /*value_max=*/4.0f),
          attr<Hidden>()});
  proto.addField("rotation_degrees"_rkey,
      field{std::vector<float>{0.0f, 0.0f}, attr<DisplayName>("Rotation (Degrees)"),
          attr<Description>("Angle (min, max) of a new particle's image, clockwise. With Align To Velocity it is added "
                            "to the direction of motion."),
          attr<Category>("Appearance"), attr<Order>(12)});
  proto.addField("spin_degrees"_rkey,
      field{std::vector<float>{0.0f, 0.0f}, attr<DisplayName>("Spin (Degrees/s)"),
          attr<Description>("How fast (min, max) a particle turns, in degrees per second. Ignored with Align To "
                            "Velocity."),
          attr<Category>("Appearance"), attr<Order>(12)});
  proto.addField("align_to_velocity"_rkey,
      field{false, attr<DisplayName>("Align To Velocity"),
          attr<Description>("The image's +X points where the particle goes: rain, sparks."),
          attr<Category>("Appearance"), attr<Order>(12)});
  proto.addField("gravity"_rkey,
      field{std::vector<float>{0.0f, 0.0f}, attr<DisplayName>("Gravity"),
          attr<Description>("Acceleration of this emitter's particles, units per second squared; +Y is down the screen. "
                            "In a top-down scene that is south: leave it at 0 there."),
          attr<Category>("Motion"), attr<Order>(9)});
  proto.addField("drag"_rkey,
      field{float{0.0f}, attr<DisplayName>("Drag"),
          attr<Description>("How fast particles lose speed: after a second exp(-Drag) of it is left. 0 = never."),
          attr<Category>("Motion"), attr<Order>(9)});
  proto.addField("force_influence"_rkey,
      field{float{1.0f}, attr<DisplayName>("Force Influence"),
          attr<Description>("Multiplies what force fields and attractors do to this emitter's particles. 0 = they "
                            "ignore them."),
          attr<Category>("Motion"), attr<Order>(9)});
}

void add_methods(dynamic& proto) {
  const auto self_of = [](dynamic& self) -> particle_emitter_component& {
    return static_cast<particle_emitter_component&>(self);
  };
  proto.addMethod("play"_rkey,
      method{[self_of](dynamic& self, const dynamic&) -> dynamic {
               self_of(self).play();
               return dynamic{};
             },
          attr<DisplayName>("play"), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("Start the effect anew at the next frame: its burst, then its spawn rate. Also while it "
                            "plays.")});
  proto.addMethod("stop"_rkey,
      method{[self_of](dynamic& self, const dynamic& p) -> dynamic {
               self_of(self).stop(p.get_as<bool>("clear"_key, false));
               return dynamic{};
             },
          attr<DisplayName>("stop"), attr<ScriptArgs>(std::vector<std::string>{"clear:bool"}),
          attr<Description>("Stop emitting. Params: \"clear\" (bool, default False: particles in the air live on).")});
  proto.addMethod("burst"_rkey,
      method{[self_of](dynamic& self, const dynamic& p) -> dynamic {
               self_of(self).burst(p.get_as<int32_t>("count"_key, 0));
               return dynamic{};
             },
          attr<DisplayName>("burst"), attr<ScriptArgs>(std::vector<std::string>{"count:int"}),
          attr<Description>("Emit particles at once at the next frame, also while stopped. Params: \"count\" (int).")});
}

} // namespace

void register_particle_emitter_component() {
  auto proto = dynamic_ptr{"ParticleEmitterComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("particles"));
  proto->addField(
      "image"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Image"),
          attr<Description>("\"<atlas path>#<image name>\" reference naming the atlas image spawned "
                            "particles render as."),
          attr<Category>("Content"), attr<Order>(0),
          attr<Hidden>(), // assigned through the Inspector's drop slot
          attr<AssetRef>("AtlasImage")});
  proto->addField(
      "sprite_animation"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Sprite Animation"),
          attr<Description>("Atlas animation name under Image's base name whose frame list "
                            "Frame Curve indexes into. Empty means no per-particle frame stepping."),
          attr<Category>("Content"), attr<Order>(1)});
  proto->addField(
      "frame_curve"_rkey,
      field{
          std::vector<float>{},
          attr<DisplayName>("Frame Curve"),
          attr<Description>("Flat (time, frame_index) keyframe pairs, step interpolation, selecting "
                            "which frame of Sprite Animation shows at a given particle age (see Curve "
                            "Time). Empty always shows frame 0."),
          attr<Category>("Content"), attr<Order>(2),
          attr<ParticleCurve>(curve_interpolation::step, /*value_components=*/1, /*domain_max=*/5.0f,
              /*value_min=*/0.0f, /*value_max=*/16.0f),
          // ParticleCurve fields need the bespoke CurveEditor widget (its
          // fields -- value_components/domain_max/... -- come straight from
          // this attribute, a populate contract ObjectInspector's generic
          // dispatch doesn't know); the Inspector keeps its own dedicated
          // row for it (see inspector_window.cpp).
          attr<Hidden>()});
  proto->addField(
      "tint_curve"_rkey,
      field{
          std::vector<float>{},
          attr<DisplayName>("Tint Curve"),
          attr<Description>("Flat (time, r, g, b, a) keyframe pairs, linear interpolation, multiplied "
                            "over the particle's sampled base tint at its current age. Empty means "
                            "identity (no effect), not black."),
          attr<Category>("Appearance"), attr<Order>(9),
          attr<ParticleCurve>(curve_interpolation::linear, /*value_components=*/4, /*domain_max=*/5.0f,
              /*value_min=*/0.0f, /*value_max=*/1.0f),
          attr<Hidden>()});
  proto->addField(
      "size"_rkey,
      field{
          std::vector<float>{8.0f, 8.0f},
          attr<DisplayName>("Size"),
          attr<Description>("World-space edge length (min, max) range of the (square) particle quad, "
                            "sampled once per spawn. Size Curve changes it over the particle's life."),
          attr<Category>("Appearance"), attr<Order>(10)});
  proto->addField(
      "tint_min"_rkey,
      field{
          std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f},
          attr<DisplayName>("Tint Min"),
          attr<Description>("Low end of the per-particle tint range."),
          attr<Category>("Appearance"), attr<Order>(11),
          attr<ColorField>()});
  proto->addField(
      "tint_max"_rkey,
      field{
          std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f},
          attr<DisplayName>("Tint Max"),
          attr<Description>("High end of the per-particle tint range."),
          attr<Category>("Appearance"), attr<Order>(12),
          attr<ColorField>()});
  proto->addField(
      "life"_rkey,
      field{
          std::vector<float>{2.0f, 2.0f},
          attr<DisplayName>("Life"),
          attr<Description>("Seconds (min, max) range a particle survives after spawning."),
          attr<Category>("Spawning"), attr<Order>(6)});
  proto->addField(
      "spawn_rate"_rkey,
      field{
          float{10.0f},
          attr<DisplayName>("Spawn Rate"),
          attr<Description>("Particles born per second while Playing is true and the cycle lasts (see "
                            "Duration)."),
          attr<Category>("Spawning"), attr<Order>(5)});
  proto->addField(
      "max_particles"_rkey,
      field{
          int32_t{500},
          attr<DisplayName>("Max Particles"),
          attr<Description>("Hard cap on this emitter's live particle count; what does not fit, also of a "
                            "burst, is dropped."),
          attr<Category>("Spawning"), attr<Order>(4)});
  proto->addField(
      "initial_speed"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f},
          attr<DisplayName>("Initial Speed"),
          attr<Description>("Speed (min, max) range a spawned particle moves at, along its spawn "
                            "direction. Negative: the other way, such as into the shape."),
          attr<Category>("Spawning"), attr<Order>(7)});
  proto->addField(
      "initial_direction_spread_degrees"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Initial Direction Spread (Degrees)"),
          attr<Description>("Spawn direction is picked uniformly within this many degrees, centered "
                            "on Emit Direction. 0 means always exactly that; 360 means fully random."),
          attr<Category>("Spawning"), attr<Order>(8)});
  proto->addField(
      "playing"_rkey,
      field{
          true,
          attr<DisplayName>("Playing"),
          attr<Description>("Whether spawning is active. False stops new spawns; already-live "
                            "particles keep simulating until they expire. An emitter without Loop turns "
                            "it off at its end."),
          attr<Category>("Spawning"), attr<Order>(3)});
  proto->addField(
      "bounds"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f, 0.0f, 0.0f},
          attr<DisplayName>("Bounds"),
          attr<Description>("World-space play area the particles are kept to: left, top, right, bottom. "
                            "Without width or height, as at first, there is no limit. See Bounds Mode for "
                            "what happens on exit; by \"Kill\", particles born outside are lost at once. In a scene with a vertical physics plane y is minus the height."),
          attr<Category>("Bounds"), attr<Order>(13)});
  proto->addField(
      "bounds_mode"_rkey,
      field{
          "Kill"_key,
          attr<DisplayName>("Bounds Mode"),
          attr<Description>("\"Kill\" removes a particle the tick it leaves Bounds. \"Clamp\" keeps "
                            "it at the boundary instead, zeroing the outward component of its "
                            "velocity."),
          attr<Enum>(Enum::table{{"Kill", 0}, {"Clamp", 1}}),
          attr<Category>("Bounds"), attr<Order>(14)});
  proto->addField(
      "collide_with_geometry"_rkey,
      field{
          false,
          attr<DisplayName>("Collide With Geometry"),
          attr<Description>("When true, each live particle is checked every tick against the "
                            "scene's Box2D physics world and bounces off any overlapping body. "
                            "Opt-in due to the extra per-particle query cost."),
          attr<Category>("Collision"), attr<Order>(15)});
  proto->addField(
      "collision_bounce"_rkey,
      field{
          float{0.5f},
          attr<DisplayName>("Collision Bounce"),
          attr<Description>("Restitution multiplier applied to a particle's reflected velocity on "
                            "collision."),
          attr<Category>("Collision"), attr<Order>(16)});
  proto->addField(
      "emissive"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Emissive"),
          attr<Description>("0 = particles are lit by the scene's lights like sprites, 1 = they show "
                            "their own colour unlit (fire, sparks). Clamped to [0, 1]."),
          attr<Category>("Rendering"), attr<Order>(17)});
  add_texture_filter_field(*proto, "Rendering", 17);
  proto->addField(
      "ground_orientation"_rkey,
      field{
          "Upright"_rkey,
          attr<DisplayName>("Ground Orientation"),
          attr<Description>("How the particles sits in the world under camera perspective. \"Upright\": stands on "
                            "the ground at its origin as a billboard. \"Flat\": lies in the ground and is "
                            "foreshortened with it."),
          attr<Enum>(Enum::table{{"Upright", 0}, {"Flat", 1}}),
          attr<Category>("Rendering"), attr<Order>(18)});
  (void)"Flat"_rkey;
  // Post-processing mask (spec/34_post_processing/DESIGN.md section 3.5).
  proto->addField(
      "post_mask"_rkey,
      field{std::vector<float>{0.0f, 0.0f, 0.0f}, attr<DisplayName>("Post Mask"),
          attr<Description>("Channels this emitter's particles write into the post-processing mask input "
                            "(e.g. red = outline, green = heat haze). Black = none."),
          attr<Category>("Rendering"), attr<Order>(18), attr<ColorField>()});
  add_shape_and_cycle_fields(*proto);
  add_motion_fields(*proto);
  add_methods(*proto);
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Particle Emitter Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Effects"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("particles"), 85));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Particles"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Emits particles from a point, line, area or outline at this object, simulated by "
                        "particle_manager."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key));
}

} // namespace bdg::genie
