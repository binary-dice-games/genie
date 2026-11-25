// MIT License © 2026 Binary Dice Games
// Tests for genie::ParticleCurve (milestone (g), spec/19_particles/DESIGN.md):
// confirms "frame_curve"/"tint_curve" carry the exact display/interaction
// hints particle_emitter_component.cpp registers them with, since the
// Inspector's CurveEditor widget (src/editor/inspector_window.cpp) is
// stamped entirely from this attribute's values.
#include <gtest/gtest.h>

#include "src/particle/particle_emitter_component.hpp"
#include "src/server/genie_registry.hpp"

using namespace bdg::bison;

namespace genie = bdg::genie;

TEST(ParticleCurveAttributeTest, FrameCurveExposesConfiguredHints) {
  genie::register_engine_classes();
  auto comp = dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);

  const auto* pc = (*comp)["frame_curve"_key].findAttribute<genie::ParticleCurve>();
  ASSERT_NE(pc, nullptr);
  EXPECT_EQ(pc->mode(), genie::curve_interpolation::step);
  EXPECT_EQ(pc->value_components(), 1);
  EXPECT_FLOAT_EQ(pc->domain_max(), 5.0f);
  EXPECT_FLOAT_EQ(pc->value_min(), 0.0f);
  EXPECT_FLOAT_EQ(pc->value_max(), 16.0f);
}

TEST(ParticleCurveAttributeTest, TintCurveExposesConfiguredHints) {
  genie::register_engine_classes();
  auto comp = dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);

  const auto* pc = (*comp)["tint_curve"_key].findAttribute<genie::ParticleCurve>();
  ASSERT_NE(pc, nullptr);
  EXPECT_EQ(pc->mode(), genie::curve_interpolation::linear);
  EXPECT_EQ(pc->value_components(), 4);
  EXPECT_FLOAT_EQ(pc->domain_max(), 5.0f);
  EXPECT_FLOAT_EQ(pc->value_min(), 0.0f);
  EXPECT_FLOAT_EQ(pc->value_max(), 1.0f);
}

TEST(ParticleCurveAttributeTest, UnrelatedFieldHasNoParticleCurveAttribute) {
  genie::register_engine_classes();
  auto comp = dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);

  EXPECT_EQ((*comp)["spawn_rate"_key].findAttribute<genie::ParticleCurve>(), nullptr);
}
