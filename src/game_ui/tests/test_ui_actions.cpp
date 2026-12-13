// MIT License © 2026 Binary Dice Games
//
// UI action lists (spec/44_game_ui/DESIGN.md section 8.1).
#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_actions.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/game_ui/ui_widgets.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

using namespace bdg::genie;
using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

dynamic_ptr as_ptr(const std::shared_ptr<dynamic>& p) {
  return dynamic_ptr{p};
}

std::shared_ptr<object> make(const std::string& name) {
  auto obj = object::create(name);
  obj->set_component("PoseComponent"_key,
      as_ptr(dynamic::instantiate<pose_component>("genie"_key, "PoseComponent"_key)));
  return obj;
}

/// One UiAction with @p fields (string values; "kind" and "active" too:
/// scene files store enums as strings).
dynamic_ptr action(std::initializer_list<std::pair<const char*, field>> fields) {
  auto a = std::make_shared<dynamic>(dynamic::instantiate("genie"_key, "UiAction"_key));
  for (const auto& [name, value] : fields) {
    register_key_name(hash(name), name);
    (*a)[bdg::bison::key_t{name}] = value;
  }
  return dynamic_ptr{a};
}

/// An action list holding @p actions in order.
dynamic_ptr list_of(std::initializer_list<dynamic_ptr> actions) {
  auto list = std::make_shared<dynamic>();
  std::size_t i = 0;
  for (const auto& a : actions)
    (*list)[i++] = a;
  return dynamic_ptr{list};
}

/// Scene "Game", layer "UI": Canvas > Menu > {Play (a button), Options}.
class UiActionsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    register_engine_classes();
    sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    (*sc)["name"_key] = std::string{"Game"};
    auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    auto canvas = make("Canvas");
    auto menu = make("Menu");
    play = make("Play");
    options = make("Options");
    auto bc = dynamic::instantiate<ui_button_component>("genie"_key, "UiButtonComponent"_key);
    button = bc.get();
    play->set_component("UiButtonComponent"_key, as_ptr(bc));
    auto tc = dynamic::instantiate<text_component>("genie"_key, "TextComponent"_key);
    options->set_component("TextComponent"_key, as_ptr(tc));
    canvas->set_component("UiCanvasComponent"_key,
        as_ptr(dynamic::instantiate<ui_canvas_component>("genie"_key, "UiCanvasComponent"_key)));
    for (auto* o : {menu.get(), play.get()})
      o->set_component("UiRectComponent"_key,
          as_ptr(dynamic::instantiate<ui_rect_component>("genie"_key, "UiRectComponent"_key)));
    menu->add_child("Play"_key, as_ptr(play));
    menu->add_child("Options"_key, as_ptr(options));
    canvas->add_child("Menu"_key, as_ptr(menu));
    lyr->add_object("Canvas"_key, as_ptr(canvas));
    sc->add_layer("UI"_key, as_ptr(lyr));
    events = event_manager::instantiate();
    settings = settings_store::instantiate({});
    services.events = events;
    services.settings = settings;
    services.send_message = [this](std::uint32_t id, const std::string& method, dynamic_ptr params) {
      sent.push_back({id, method, params});
    };
    services.quit = [this] { ++quits; };
  }

  int run(const dynamic_ptr& list, const ui_action_args& args = {}) {
    return run_ui_actions(*list, *sc, *play, args, services, warned);
  }

  struct message {
    std::uint32_t id;
    std::string method;
    dynamic_ptr params;
  };

  scene_ptr sc;
  std::shared_ptr<object> play;
  std::shared_ptr<object> options;
  ui_button_component* button = nullptr;
  std::shared_ptr<event_manager> events;
  settings_store_ptr settings;
  ui_action_services services;
  std::unordered_set<const void*> warned;
  std::vector<message> sent;
  int quits = 0;
};

} // namespace

TEST_F(UiActionsTest, PathsResolveRelativeAndAbsolute) {
  EXPECT_EQ(resolve_ui_path(*sc, *play, ""), play.get());
  EXPECT_EQ(resolve_ui_path(*sc, *play, "../Options"), options.get());
  EXPECT_EQ(resolve_ui_path(*sc, *play, "/UI/Canvas/Menu/Options"), options.get());
  EXPECT_EQ(resolve_ui_path(*sc, *play, "../.."), resolve_ui_path(*sc, *play, "/UI/Canvas"));
  EXPECT_EQ(resolve_ui_path(*sc, *play, "../Missing"), nullptr);
  EXPECT_EQ(resolve_ui_path(*sc, *play, "/HUD/Canvas"), nullptr);
}

TEST_F(UiActionsTest, MadePathsResolveBackToTheTarget) {
  EXPECT_EQ(make_ui_path(*sc, *play, *play), ".");
  EXPECT_EQ(make_ui_path(*sc, *play, *options), "../Options");
  auto* canvas = resolve_ui_path(*sc, *play, "/UI/Canvas");
  ASSERT_TRUE(canvas);
  EXPECT_EQ(make_ui_path(*sc, *play, *canvas), "../..");
  EXPECT_EQ(make_ui_path(*sc, *canvas, *options), "Menu/Options");
}

TEST_F(UiActionsTest, SetActiveShowsHidesAndToggles) {
  EXPECT_EQ(run(list_of({action({{"kind", std::string{"SetActive"}}, {"target", std::string{"../Options"}},
      {"active", std::string{"False"}}})})), 0);
  EXPECT_FALSE(options->get_as<bool>("visible"_key, true));
  run(list_of({action({{"kind", std::string{"SetActive"}}, {"target", std::string{"/UI/Canvas/Menu/Options"}}})}));
  EXPECT_TRUE(options->get_as<bool>("visible"_key, false)) << "default: toggle";
}

TEST_F(UiActionsTest, SetFieldConvertsAndSubstitutesTokens) {
  ui_action_args args;
  args.value = field{0.25f};
  args.text = "Hello";
  EXPECT_EQ(run(list_of({
                    action({{"kind", std::string{"SetField"}}, {"target", std::string{"../Options"}},
                        {"component", std::string{"TextComponent"}}, {"field", std::string{"text"}},
                        {"value", std::string{"$text"}}}),
                    action({{"kind", std::string{"SetField"}}, {"component", std::string{"UiButtonComponent"}},
                        {"field", std::string{"hold_time"}}, {"value", std::string{"1.5"}}}),
                }),
                args),
      0);
  EXPECT_EQ(options->find_component("TextComponent"_key)->get_as<std::string>("text"_key, ""), "Hello");
  EXPECT_FLOAT_EQ(button->hold_time(), 1.5f) << "\"1.5\" converts to the float field";
}

TEST_F(UiActionsTest, AFailingActionLogsOnceAndTheRestStillRun) {
  auto list = list_of({
      action({{"kind", std::string{"SetField"}}, {"component", std::string{"UiButtonComponent"}},
          {"field", std::string{"no_such_field"}}, {"value", std::string{"1"}}}),
      action({{"kind", std::string{"SetField"}}, {"component", std::string{"UiButtonComponent"}},
          {"field", std::string{"hold_time"}}, {"value", std::string{"not a number"}}}),
      action({{"kind", std::string{"SetSetting"}}, {"key", std::string{"game.started"}}, {"value", field{true}}}),
  });
  EXPECT_EQ(run(list), 2);
  EXPECT_TRUE(settings->get("game.started")->get_as<bool>()) << "later actions still run";
  EXPECT_EQ(warned.size(), 2u);
  EXPECT_EQ(run(list), 2);
  EXPECT_EQ(warned.size(), 2u) << "each action warns once";
}

TEST_F(UiActionsTest, CallReachesComponentsAndScripts) {
  ui_action_args args;
  args.index = 3;
  auto params = std::make_shared<dynamic>();
  (*params)["choice"_rkey] = std::string{"$index"};
  EXPECT_EQ(run(list_of({
                    action({{"kind", std::string{"Call"}}, {"component", std::string{"UiButtonComponent"}},
                        {"method", std::string{"click"}}}),
                    action({{"kind", std::string{"Call"}}, {"target", std::string{"../Options"}},
                        {"method", std::string{"on_option"}}, {"args", field{dynamic_ptr{params}}}}),
                }),
                args),
      0);
  EXPECT_TRUE(button->take_click_request()) << "UiButtonComponent.click() ran";
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].id, options->id().id);
  EXPECT_EQ(sent[0].method, "on_option");
  EXPECT_EQ(sent[0].params->get_as<int32_t>("choice"_key, -1), 3);
  EXPECT_EQ(run(list_of({action({{"kind", std::string{"Call"}}, {"component", std::string{"UiButtonComponent"}},
      {"method", std::string{"set_progress"}}})})),
      1)
      << "only script-callable methods";
}

TEST_F(UiActionsTest, SendEventSettingAndQuit) {
  int seen = 0;
  float volume = 0.0f;
  events->subscribe("menu_opened"_rkey, [&](const event& e) {
    if (e.source_id.id == play->id().id) {
      ++seen;
      volume = e.params->get_as<float>("volume"_key, -1.0f);
    }
  });
  auto params = std::make_shared<dynamic>();
  (*params)["volume"_rkey] = std::string{"$value"};
  ui_action_args args;
  args.value = field{0.7f};
  EXPECT_EQ(run(list_of({
                    action({{"kind", std::string{"SendEvent"}}, {"channel", std::string{"menu_opened"}},
                        {"params", field{dynamic_ptr{params}}}}),
                    action({{"kind", std::string{"SetSetting"}}, {"key", std::string{"audio.music_volume"}},
                        {"value", std::string{"$value"}}}),
                    action({{"kind", std::string{"Quit"}}}),
                }),
                args),
      0);
  events->dispatch();
  EXPECT_EQ(seen, 1);
  EXPECT_FLOAT_EQ(volume, 0.7f);
  EXPECT_FLOAT_EQ(settings->get("audio.music_volume")->get_as<float>(), 0.7f);
  EXPECT_EQ(quits, 1);
}

TEST_F(UiActionsTest, MissingServicesFailWithoutThrowing) {
  EXPECT_EQ(run(list_of({
                action({{"kind", std::string{"PlaySound"}}, {"sound", std::string{"click"}}}),
                action({{"kind", std::string{"LoadScene"}}, {"scene", std::string{"scenes/a.scene"}}}),
                action({{"kind", std::string{"Save"}}, {"slot", std::string{"s"}}}),
                action({{"kind", std::string{"SetLanguage"}}, {"language", std::string{"es"}}}),
                action({{"kind", std::string{"Teleport"}}}),
            })),
      5);
}

TEST_F(UiActionsTest, ButtonClickRunsOnClick) {
  auto mgr = ui_manager::instantiate();
  mgr->set_action_services(services);
  (*button)["on_click"_key] = list_of({action({{"kind", std::string{"SetSetting"}},
      {"key", std::string{"clicked"}}, {"value", field{int32_t{1}}}})});
  button->click();
  mgr->process_input(*sc, view_2d{{0.0f, 0.0f}, 1.0f, {800.0f, 600.0f}, {}}, ui_pointer{}, 0.016f);
  ASSERT_TRUE(settings->get("clicked").has_value()) << "click() ran the on_click list";
}

// The manager-backed kinds against a real session.
TEST(UiActionsSessionTest, LoadSceneSaveAndLanguageReachTheirManagers) {
  test::session_host host{std::make_unique<wish::null_renderer>()};
  host.start();
  context* ctx = host.ctx;
  ASSERT_NE(ctx, nullptr);
  auto sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  (*sc)["name"_key] = std::string{"Game"};
  auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
  auto widget = make("Widget");
  auto holder = dynamic::instantiate<ui_button_component>("genie"_key, "UiButtonComponent"_key);
  widget->set_component("UiButtonComponent"_key, as_ptr(holder));
  lyr->add_object("Widget"_key, as_ptr(widget));
  sc->add_layer("UI"_key, as_ptr(lyr));
  ctx->scene_manager->add("Game"_key, sc);
  (*holder)["on_click"_key] = list_of({
      action({{"kind", std::string{"LoadScene"}}, {"scene", std::string{"scenes/next.scene"}}}),
      action({{"kind", std::string{"Save"}}, {"slot", std::string{"quick"}}}),
      action({{"kind", std::string{"SetLanguage"}}, {"language", std::string{"fr"}}}),
  });
  EXPECT_EQ(ctx->ui_manager->run_actions(*sc, *widget, *holder, "on_click"_key), 0);
  EXPECT_EQ(ctx->scene_loader->status(1).state, scene_load_state::queued) << "the load is queued";
  EXPECT_TRUE(ctx->save_manager->busy()) << "the save is queued";
  EXPECT_EQ(ctx->localization_manager->requested_language(), "fr");
  host.stop();
}
