// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_ui_util.hpp"
#include "src/server/genie_registry.hpp"

#include <future>
#include <memory>
#include <thread>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

constexpr bdg::bison::key_t kChannel = "test_channel"_key;

class SubscribeLockedTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    session_ = std::make_shared<wish::sync_context>(std::make_unique<genie::context>(bdg::bison::key_t{1U}));
    auto sess = wish::context_wlock{*session_};
    auto& gs = static_cast<genie::context&>(*sess);
    if (!gs.event_manager)
      gs.event_manager = genie::event_manager::instantiate();
    events_ = gs.event_manager;
  }

  wish::sync_context_ptr session_;
  genie::event_manager_ptr events_;
};

} // namespace

TEST_F(SubscribeLockedTest, RunsTheHandlerWithTheSessionAsTheDispatchContext) {
  int calls = 0;
  {
    auto sess = wish::context_wlock{*session_};
    genie::subscribe_locked(static_cast<genie::context&>(*sess), session_, kChannel,
        [&](genie::context& gs, const genie::event&) {
          ++calls;
          EXPECT_EQ(wish::detail::current_context, &gs);
        });
  }
  events_->send(kChannel, bdg::bison::key_t{0U}, nullptr);
  events_->dispatch();
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(wish::detail::current_context, nullptr);
}

// The event pump's thread waits for the session lock while the client's
// thread, holding it, destroys the form.
TEST_F(SubscribeLockedTest, AFormDestroyedWhileItsHandlerWaitsIsNotCalled) {
  std::promise<void> dispatching;
  events_->subscribe(kChannel, [&](const genie::event&) { dispatching.set_value(); });
  bool called = false;
  genie::subscription_id sub;
  std::thread pump;
  {
    auto sess = wish::context_wlock{*session_};
    sub = genie::subscribe_locked(static_cast<genie::context&>(*sess), session_, kChannel,
        [&](genie::context&, const genie::event&) { called = true; });
    events_->send(kChannel, bdg::bison::key_t{0U}, nullptr);
    pump = std::thread([&] { events_->dispatch(); });
    dispatching.get_future().wait(); // the snapshot holds both handlers
    events_->unsubscribe(sub);
  }
  pump.join();
  EXPECT_FALSE(called);
}
