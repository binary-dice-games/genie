// MIT License © 2026 Binary Dice Games
// Smoke test for the vendored Box2D dependency itself
// (spec/11_physics/DESIGN.md) -- not genie::physics_manager, which doesn't
// exist yet at this step. Reproduces
// https://box2d.org/documentation/hello.html's classic ground + falling box
// example directly against the vendored headers, using Box2D's own Y-up gravity
// convention ({0, -10}) unmodified -- physics_manager's own Y-down flip
// (spec/11_physics/DESIGN.md's "`physics_manager`" section) is a genie-level
// concern, not something this test needs to reproduce.
#include <gtest/gtest.h>

#include <box2d/box2d.h>
#include <box2d/math_functions.h>

#include <cmath>

TEST(Box2DSmokeTest, GroundAndFallingBoxSettleAtTheExpectedRestingHeight) {
  b2WorldDef world_def = b2DefaultWorldDef();
  world_def.gravity = {0.0f, -10.0f};
  b2WorldId world_id = b2CreateWorld(&world_def);
  ASSERT_TRUE(b2World_IsValid(world_id));

  // Static ground: half-extents (50, 10) centered at (0, -10) -- top
  // surface at y = -10 + 10 = 0.
  b2BodyDef ground_def = b2DefaultBodyDef();
  ground_def.position = {0.0f, -10.0f};
  b2BodyId ground_id = b2CreateBody(world_id, &ground_def);
  b2Polygon ground_box = b2MakeBox(50.0f, 10.0f);
  b2ShapeDef ground_shape_def = b2DefaultShapeDef();
  b2CreatePolygonShape(ground_id, &ground_shape_def, &ground_box);

  // Dynamic falling box: half-extents (1, 1), starting at (0, 4) -- should
  // come to rest with its center at y = 0 (ground top) + 1 (half-height) = 1.
  b2BodyDef body_def = b2DefaultBodyDef();
  body_def.type = b2_dynamicBody;
  body_def.position = {0.0f, 4.0f};
  b2BodyId body_id = b2CreateBody(world_id, &body_def);
  b2Polygon dynamic_box = b2MakeBox(1.0f, 1.0f);
  b2ShapeDef shape_def = b2DefaultShapeDef();
  shape_def.density = 1.0f;
  shape_def.material.friction = 0.3f;
  b2CreatePolygonShape(body_id, &shape_def, &dynamic_box);

  constexpr float kTimeStep = 1.0f / 60.0f;
  constexpr int kSubStepCount = 4;

  float first_step_y = 0.0f;
  for (int i = 0; i < 90; ++i) {
    b2World_Step(world_id, kTimeStep, kSubStepCount);
    b2Vec2 position = b2Body_GetPosition(body_id);
    if (i == 0)
      first_step_y = position.y;
  }

  b2Vec2 final_position = b2Body_GetPosition(body_id);
  b2Rot final_rotation = b2Body_GetRotation(body_id);

  // It fell (first step's y is already below the starting 4.0, confirming
  // gravity is actually being applied)...
  EXPECT_LT(first_step_y, 4.0f);
  // ...and settled resting on the ground's top surface, not through it or
  // still falling.
  EXPECT_NEAR(final_position.y, 1.0f, 0.5f);
  EXPECT_GT(final_position.y, 0.0f);
  // A symmetric box falling straight down onto a flat surface with no
  // initial torque should end up close to unrotated.
  EXPECT_NEAR(b2Rot_GetAngle(final_rotation), 0.0f, 0.2f);

  b2DestroyWorld(world_id);
}
