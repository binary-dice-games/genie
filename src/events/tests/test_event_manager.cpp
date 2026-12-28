// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/server/genie_registry.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace bison = bdg::bison;

namespace {

constexpr bison::key_t kSceneWillRender = "scene_will_render"_key;
constexpr bison::key_t kSceneRendered = "scene_rendered"_key;
constexpr bison::key_t kSceneA = "scene_a"_key;
constexpr bison::key_t kSceneB = "scene_b"_key;

// register_engine_classes() is idempotent and safe to call from every test
// in this binary regardless of ordering (gtest_discover_tests runs each TEST
// in its own process, but within a process the registry is process-global).
class EventManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    manager = genie::event_manager::instantiate();
  }

  genie::event_manager_ptr manager;
};

} // namespace

// ── Registration ─────────────────────────────────────────────────────────────

TEST_F(EventManagerTest, RegistrationIsIdempotent) {
  EXPECT_NO_THROW(genie::register_engine_classes());
  EXPECT_NO_THROW(genie::register_engine_classes());
}

// ── send() + dispatch() basics ───────────────────────────────────────────────

TEST_F(EventManagerTest, SendThenDispatchInvokesChannelWideSubscriberOnce) {
  std::vector<genie::event> received;
  manager->subscribe(kSceneWillRender, [&](const genie::event& e) { received.push_back(e); });

  dynamic_ptr params{bison::key_t{0U}};
  manager->send(kSceneWillRender, kSceneA, params);
  manager->dispatch();

  ASSERT_EQ(received.size(), 1u);
  EXPECT_EQ(received[0].channel.id, kSceneWillRender.id);
  EXPECT_EQ(received[0].source_id.id, kSceneA.id);
  EXPECT_EQ(received[0].params.get(), params.get());
}

TEST_F(EventManagerTest, SendWithoutDispatchInvokesNoHandler) {
  bool called = false;
  manager->subscribe(kSceneWillRender, [&](const genie::event&) { called = true; });

  manager->send(kSceneWillRender, kSceneA, nullptr);

  EXPECT_FALSE(called);
}

TEST_F(EventManagerTest, MultipleSendsBeforeOneDispatchDeliverAllInOrder) {
  std::vector<bison::key_t> order;
  manager->subscribe(kSceneWillRender, [&](const genie::event& e) { order.push_back(e.source_id); });

  manager->send(kSceneWillRender, kSceneA, nullptr);
  manager->send(kSceneWillRender, kSceneB, nullptr);
  manager->dispatch();

  ASSERT_EQ(order.size(), 2u);
  EXPECT_EQ(order[0].id, kSceneA.id);
  EXPECT_EQ(order[1].id, kSceneB.id);
}

// ── channel+source_id filtering ──────────────────────────────────────────────

TEST_F(EventManagerTest, SourceFilteredSubscriptionOnlyFiresForThatSourceId) {
  int matching = 0, other = 0;
  manager->subscribe(kSceneWillRender, kSceneA, [&](const genie::event&) { ++matching; });

  manager->send(kSceneWillRender, kSceneA, nullptr);
  manager->send(kSceneWillRender, kSceneB, nullptr);
  manager->send(kSceneWillRender, bison::key_t{0U}, nullptr); // default/global source_id
  manager->dispatch();

  EXPECT_EQ(matching, 1);
  EXPECT_EQ(other, 0);
}

TEST_F(EventManagerTest, ChannelWideSubscriberStillReceivesAlongsideSourceFiltered) {
  int wide = 0, filtered = 0;
  manager->subscribe(kSceneWillRender, [&](const genie::event&) { ++wide; });
  manager->subscribe(kSceneWillRender, kSceneA, [&](const genie::event&) { ++filtered; });

  manager->send(kSceneWillRender, kSceneA, nullptr);
  manager->send(kSceneWillRender, kSceneB, nullptr);
  manager->dispatch();

  EXPECT_EQ(wide, 2);
  EXPECT_EQ(filtered, 1);
}

// ── dispatch() channel filtering ─────────────────────────────────────────────

TEST_F(EventManagerTest, DispatchWithChannelFilterOnlyDeliversThoseChannels) {
  int will_render = 0, rendered = 0;
  manager->subscribe(kSceneWillRender, [&](const genie::event&) { ++will_render; });
  manager->subscribe(kSceneRendered, [&](const genie::event&) { ++rendered; });

  manager->send(kSceneWillRender, kSceneA, nullptr);
  manager->send(kSceneRendered, kSceneA, nullptr);

  manager->dispatch({kSceneWillRender});
  EXPECT_EQ(will_render, 1);
  EXPECT_EQ(rendered, 0);

  manager->dispatch({kSceneRendered});
  EXPECT_EQ(will_render, 1);
  EXPECT_EQ(rendered, 1);
}

TEST_F(EventManagerTest, NoFilterDispatchDeliversEveryPendingChannel) {
  int will_render = 0, rendered = 0;
  manager->subscribe(kSceneWillRender, [&](const genie::event&) { ++will_render; });
  manager->subscribe(kSceneRendered, [&](const genie::event&) { ++rendered; });

  manager->send(kSceneWillRender, kSceneA, nullptr);
  manager->send(kSceneRendered, kSceneA, nullptr);
  manager->dispatch();

  EXPECT_EQ(will_render, 1);
  EXPECT_EQ(rendered, 1);
}

// ── unsubscribe() ─────────────────────────────────────────────────────────────

TEST_F(EventManagerTest, UnsubscribeStopsFurtherDelivery) {
  int count = 0;
  auto sub = manager->subscribe(kSceneWillRender, [&](const genie::event&) { ++count; });

  manager->send(kSceneWillRender, kSceneA, nullptr);
  manager->dispatch();
  EXPECT_EQ(count, 1);

  EXPECT_TRUE(manager->is_subscribed(sub));
  manager->unsubscribe(sub);
  EXPECT_FALSE(manager->is_subscribed(sub));
  manager->send(kSceneWillRender, kSceneA, nullptr);
  manager->dispatch();
  EXPECT_EQ(count, 1);
}

TEST_F(EventManagerTest, DoubleUnsubscribeDoesNotThrow) {
  auto sub = manager->subscribe(kSceneWillRender, [](const genie::event&) {});
  manager->unsubscribe(sub);
  EXPECT_NO_THROW(manager->unsubscribe(sub));
}

// ── re-entrant send() from inside dispatch() ─────────────────────────────────

TEST_F(EventManagerTest, SendFromInsideDispatchIsNotDeliveredUntilLaterDispatch) {
  int outer = 0;
  manager->subscribe(kSceneWillRender, [&](const genie::event&) {
    ++outer;
    if (outer == 1)
      manager->send(kSceneWillRender, kSceneA, nullptr);
  });

  manager->send(kSceneWillRender, kSceneA, nullptr);
  manager->dispatch();
  EXPECT_EQ(outer, 1); // the re-entrant send() must not be delivered in this same call

  manager->dispatch();
  EXPECT_EQ(outer, 2);
}

// ── cross-thread send() ──────────────────────────────────────────────────────

TEST_F(EventManagerTest, SendFromBackgroundThreadIsDeliveredByMainThreadDispatch) {
  std::atomic<int> received{0};
  manager->subscribe(kSceneWillRender, [&](const genie::event&) { received.fetch_add(1); });

  auto fut = std::async(std::launch::async, [&] { manager->send(kSceneWillRender, kSceneA, nullptr); });
  fut.wait();

  manager->dispatch();

  EXPECT_EQ(received.load(), 1);
}

// ── a channel nobody dispatches ──────────────────────────────────────────────

TEST_F(EventManagerTest, UndispatchedEventsAreBounded) {
  for (std::size_t i = 0; i < 3 * genie::event_manager::kMaxPending; ++i)
    manager->send(kSceneWillRender, kSceneA, nullptr);
  EXPECT_LE(manager->pending_count(), genie::event_manager::kMaxPending);
  int last = 0;
  manager->subscribe(kSceneRendered, [&](const genie::event&) { ++last; });
  manager->send(kSceneRendered, kSceneA, nullptr);
  manager->dispatch();
  EXPECT_EQ(last, 1) << "the newest events are the ones kept";
  EXPECT_EQ(manager->pending_count(), 0U);
}
