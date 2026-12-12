// MIT License © 2026 Binary Dice Games
/// @file test_animation_window.cpp
/// @brief The editor's Animation panel (spec/37_animation_system section 7):
///        create keys by recording, then manage them from the panel.
#include <gtest/gtest.h>

#include "src/assets/animation_asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/editor/animation_session.hpp"
#include "src/editor/animation_window.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <ui/ui_element.hpp>

#include "src/rmi/rmi.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace test = bdg::genie::test;

namespace {

class AnimationWindowTest : public test::GenieSessionTest {
  using proxy_t = bdg::bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    asset_ = dynamic::create_instance("genie"_key, "AnimationAsset"_key);
    genie::animation_data data;
    data.add_clip("idle");
    static_cast<genie::animation_asset&>(*asset_).set_data(data);
    ctx_->asset_manager->add("hero.anim", std::static_pointer_cast<genie::asset>(asset_));

    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto hero = genie::object::create("hero");
    hero->set_component("PoseComponent"_key, dynamic::create_instance("genie"_key, "PoseComponent"_key));
    auto comp = dynamic::create_instance("genie"_key, "AnimationComponent"_key);
    (*comp)["asset"_key] = std::string{"hero.anim"};
    hero->set_component("AnimationComponent"_key, comp);
    lyr->add_object("hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(hero)});
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    ctx_->scene_manager->add("Demo"_key, sc);
    hero_ = genie::object_ref{"Demo"_key, hero->id()};
    ctx_->editor_manager->select(hero_);

    proxy_.emplace(client_->instantiate("genie"_key, "AnimationWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());
  }
  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  bdg::wish::ui_element_ptr element(const std::string& path) {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    return it == ctx_->ui_objects.end() ? bdg::wish::ui_element_ptr{} : it->second;
  }

  void fire(const std::string& path, bdg::bison::key_t event_name, dynamic payload = dynamic{}) {
    auto widget = element(path);
    ASSERT_TRUE(widget) << path;
    auto handler = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(handler, ctx_->top_level_handlers.end());
    handler->second->on_event((*widget)["__wish_id"_key].as<bdg::bison::key_t>(), event_name, std::move(payload));
  }

  template <typename T>
  void change(const std::string& path, T value) {
    dynamic payload;
    payload["value"_key] = value;
    fire(path, "changed"_key, std::move(payload));
  }

  void click(const std::string& name) {
    fire("vbox.toolbar." + name, "clicked"_key);
  }

  std::vector<int32_t> key_frames() {
    std::vector<int32_t> out;
    for (const auto& key : asset().data()->clips[0].groups[0].tracks[0].keys)
      out.push_back(key.frame);
    return out;
  }

  float hero_x() {
    auto* pose = genie::resolve_object(*ctx_, hero_)->find_component("PoseComponent"_key);
    return pose->get_as<std::vector<float>>("position"_key, {0.0f, 0.0f})[0];
  }

  void record_move_at(int32_t frame, float x) {
    if (!ctx_->animation_session->recording())
      click("record");
    change("vbox.toolbar.frame", frame);
    dynamic value;
    value["position"_key] = std::vector<float>{x, 0.0f};
    ctx_->editor_manager->execute(*ctx_,
        std::make_unique<genie::set_field_command>(hero_, "position"_key, std::move(value), "PoseComponent"_key));
    // Delivers the history channel, as the server does in the app.
    server_->pump_editor_events();
  }

  const genie::animation_asset& asset() {
    return static_cast<genie::animation_asset&>(*asset_);
  }

  dynamic_ptr asset_{nullptr};
  genie::object_ref hero_{};
  std::optional<proxy_t> proxy_;
  std::string root_;
};

} // namespace

TEST_F(AnimationWindowTest, RecordStepsBetweenKeysAndStopRestores) {
  record_move_at(10, 5.0f);
  EXPECT_EQ(key_frames(), (std::vector<int32_t>{0, 10}));
  click("prev");
  EXPECT_FLOAT_EQ(hero_x(), 0.0f);
  click("next");
  EXPECT_FLOAT_EQ(hero_x(), 5.0f);
  click("record");
  EXPECT_FALSE(ctx_->animation_session->recording());
  EXPECT_FLOAT_EQ(hero_x(), 0.0f);
}

TEST_F(AnimationWindowTest, PlayPreviewsAndAdvancesTheFrame) {
  record_move_at(10, 5.0f);
  click("record");
  change("vbox.toolbar.frame", int32_t{0});
  click("play");
  EXPECT_TRUE(ctx_->animation_session->playing());
  ctx_->animation_session->advance(*ctx_, 1.0f / 6.0f);
  EXPECT_EQ(ctx_->animation_session->frame(), 5);
  EXPECT_FLOAT_EQ(hero_x(), 2.5f);
  click("play");
  EXPECT_FALSE(ctx_->animation_session->playing());
}

TEST_F(AnimationWindowTest, ManagesAnimations) {
  record_move_at(10, 5.0f);
  click("to_start");
  EXPECT_EQ(key_frames(), (std::vector<int32_t>{0, 10, 30}));

  click("rename");
  const auto modal = std::find_if(ctx_->ui_objects.begin(), ctx_->ui_objects.end(), [](const auto& entry) {
    return entry.first.rfind("__genie_animation_rename_", 0) == 0 &&
           entry.first.find(".vbox.name") != std::string::npos;
  });
  ASSERT_NE(modal, ctx_->ui_objects.end());
  const std::string window = std::exchange(root_, modal->first.substr(0, modal->first.find('.')));
  change("vbox.name", std::string{"walk"});
  fire("vbox.buttons.ok", "clicked"_key);
  root_ = window;
  EXPECT_EQ(asset().data()->clips[0].name, "walk");

  click("duplicate");
  ASSERT_EQ(asset().data()->clips.size(), 2u);
  EXPECT_EQ(asset().data()->clips[1].name, "walk copy");
  EXPECT_EQ(asset().data()->clips[1].groups, asset().data()->clips[0].groups);

  click("add");
  ASSERT_EQ(asset().data()->clips.size(), 3u);
  change("vbox.toolbar.duration", int32_t{60});
  EXPECT_EQ(asset().data()->clips[2].duration, 60);
  const bool looped = asset().data()->clips[2].loop;
  click("loop");
  EXPECT_NE(asset().data()->clips[2].loop, looped);
  click("remove");
  EXPECT_EQ(asset().data()->clips.size(), 2u);
}
