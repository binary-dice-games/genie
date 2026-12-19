// MIT License © 2026 Binary Dice Games
// Wire encoding round trips, malformed input and ack windows
// (spec/39_networking/PLAN.md step 3).
#include "src/net/net_protocol.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/server/genie_registry.hpp"

#include <gtest/gtest.h>

#include <random>

using namespace bdg::bison;
namespace genie = bdg::genie;

namespace {

class NetProtocolTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::register_engine_classes(); }
};

template <typename M>
M round_trip(const M& m) {
  M out;
  EXPECT_TRUE(genie::decode(genie::encode(m), out));
  return out;
}

genie::net_object_values sample_values() {
  genie::net_object_values v;
  v.id = {3, 1234567};
  v.fields.push_back({"PoseComponent"_key, "position"_key, 42, field{std::vector<float>{1.5f, -2.25f}}});
  v.fields.push_back({bdg::bison::key_t{0U}, "name"_key, 7, field{std::string{"Hero"}}});
  v.fields.push_back({bdg::bison::key_t{0U}, "visible"_key, 8, field{false}});
  v.fields.push_back({"PoseComponent"_key, "sort_order"_key, 9, field{int32_t{-5}}});
  v.fields.push_back({"PoseComponent"_key, "rotation"_key, 10, field{0.75f}});
  v.fields.push_back({bdg::bison::key_t{genie::kNetVarComponent}, "health"_key, 11, field{"Owner"_key}});
  return v;
}

void expect_values_equal(const genie::net_object_values& a, const genie::net_object_values& b) {
  EXPECT_EQ(a.id, b.id);
  ASSERT_EQ(a.fields.size(), b.fields.size());
  for (size_t i = 0; i < a.fields.size(); ++i) {
    EXPECT_EQ(a.fields[i].component.id, b.fields[i].component.id);
    EXPECT_EQ(a.fields[i].key.id, b.fields[i].key.id);
    EXPECT_EQ(a.fields[i].change_seq, b.fields[i].change_seq);
    genie::net_writer wa, wb;
    wa.field(a.fields[i].value);
    wb.field(b.fields[i].value);
    EXPECT_EQ(wa.buffer(), wb.buffer());
  }
}

} // namespace

// ── Round trips ─────────────────────────────────────────────────────────────

TEST_F(NetProtocolTest, HandshakeMessagesRoundTrip) {
  genie::msg_hello h{"demo", 0xDEADBEEFCAFEull, "Ann", "127.0.0.1", 27016, 60000};
  auto h2 = round_trip(h);
  EXPECT_EQ(h2.project_id, "demo");
  EXPECT_EQ(h2.content_hash, 0xDEADBEEFCAFEull);
  EXPECT_EQ(h2.name, "Ann");
  EXPECT_EQ(h2.listen_address, "127.0.0.1");
  EXPECT_EQ(h2.listen_port, 27016);
  EXPECT_EQ(h2.sim_rate, 60000u);

  auto w = round_trip(genie::msg_welcome{4, genie::net_mode::p2p, 123456});
  EXPECT_EQ(w.peer_id, 4);
  EXPECT_EQ(w.mode, genie::net_mode::p2p);
  EXPECT_EQ(w.host_time, 123456u);

  EXPECT_EQ(round_trip(genie::msg_reject{"content hash mismatch"}).reason, "content hash mismatch");
  EXPECT_EQ(round_trip(genie::msg_bye{"quit"}).reason, "quit");

  genie::msg_peer_list pl;
  pl.mode = genie::net_mode::p2p;
  pl.peers = {{1, "Host", "h", 1}, {2, "B", "b", 2}};
  auto pl2 = round_trip(pl);
  ASSERT_EQ(pl2.peers.size(), 2u);
  EXPECT_EQ(pl2.peers[1].name, "B");
  EXPECT_EQ(pl2.peers[1].port, 2);

  EXPECT_EQ(round_trip(genie::msg_link_hello{9}).peer_id, 9);
  EXPECT_EQ(round_trip(genie::msg_link_status{{1, 3, 4}}).direct, (std::vector<uint8_t>{1, 3, 4}));
}

TEST_F(NetProtocolTest, SceneAndSnapshotMessagesRoundTrip) {
  auto sl = round_trip(genie::msg_scene_load{5, "scenes/a.scene", "Main"});
  EXPECT_EQ(sl.load_id, 5u);
  EXPECT_EQ(sl.path, "scenes/a.scene");
  EXPECT_EQ(sl.name, "Main");
  for (auto kind : {genie::msg_kind::scene_loaded, genie::msg_kind::snapshot_begin, genie::msg_kind::snapshot_end}) {
    genie::msg_load_ref out;
    ASSERT_TRUE(genie::decode(genie::encode(kind, genie::msg_load_ref{77}), kind, out));
    EXPECT_EQ(out.load_id, 77u);
    // Read as another kind, it does not decode.
    genie::msg_load_ref other;
    const auto wrong = kind == genie::msg_kind::scene_loaded ? genie::msg_kind::snapshot_end : genie::msg_kind::scene_loaded;
    EXPECT_FALSE(genie::decode(genie::encode(kind, genie::msg_load_ref{77}), wrong, other));
  }
}

TEST_F(NetProtocolTest, ObjectMessagesRoundTrip) {
  auto obj = genie::object::create("Bullet");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(3.0f, 4.0f);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

  genie::msg_spawn sp;
  sp.id = {2, 9};
  sp.owner = 2;
  sp.where = {true, {0, 555}, bdg::bison::key_t{0U}, "Bullet"_key};
  sp.subtree_ids = {{2, 9}, {2, 10}};
  sp.subtree = dynamic_ptr{std::static_pointer_cast<dynamic>(obj)};
  auto sp2 = round_trip(sp);
  EXPECT_EQ(sp2.id, (genie::net_id{2, 9}));
  EXPECT_EQ(sp2.owner, 2);
  EXPECT_TRUE(sp2.where.has_parent);
  EXPECT_EQ(sp2.where.parent, (genie::net_id{0, 555}));
  EXPECT_EQ(sp2.where.entry.id, "Bullet"_key.id);
  EXPECT_EQ(sp2.subtree_ids.size(), 2u);
  auto* back = dynamic_cast<genie::object*>(sp2.subtree.get());
  ASSERT_NE(back, nullptr) << "the subtree comes back as its registered class";
  EXPECT_EQ(back->get_as<std::string>("name"_key), "Bullet");
  auto* bpose = dynamic_cast<genie::pose_component*>(back->find_component("PoseComponent"_key));
  ASSERT_NE(bpose, nullptr);
  EXPECT_EQ(bpose->as<std::vector<float>>("position"_key), (std::vector<float>{3.0f, 4.0f, 0.0f}));

  genie::msg_reparent rp;
  rp.id = {1, 2};
  rp.where = {false, {}, "Game"_key, "X"_key};
  auto rp2 = round_trip(rp);
  EXPECT_FALSE(rp2.where.has_parent);
  EXPECT_EQ(rp2.where.layer.id, "Game"_key.id);

  for (auto kind : {genie::msg_kind::spawned, genie::msg_kind::destroy, genie::msg_kind::ownership_request}) {
    genie::msg_object_ref out;
    ASSERT_TRUE(genie::decode(genie::encode(kind, genie::msg_object_ref{{7, 8}}), kind, out));
    EXPECT_EQ(out.id, (genie::net_id{7, 8}));
  }
  auto oc = round_trip(genie::msg_ownership_changed{{0, 3}, 5});
  EXPECT_EQ(oc.owner, 5);

  genie::msg_component_added ca;
  ca.id = {1, 1};
  ca.entry = "PoseComponent"_key;
  ca.component = dynamic_ptr{std::static_pointer_cast<dynamic>(pose)};
  auto ca2 = round_trip(ca);
  EXPECT_NE(dynamic_cast<genie::pose_component*>(ca2.component.get()), nullptr);
  EXPECT_EQ(round_trip(genie::msg_component_removed{{1, 1}, "TextComponent"_key}).entry.id, "TextComponent"_key.id);
}

TEST_F(NetProtocolTest, RpcTimeAndStateRoundTrip) {
  genie::msg_rpc rpc;
  rpc.target = {0, 99};
  rpc.dest = 1;
  rpc.sender = 3;
  rpc.name = "try_open";
  rpc.args = dynamic_ptr{std::make_shared<dynamic>()};
  (*rpc.args)["key_id"_key] = int32_t{12};
  auto rpc2 = round_trip(rpc);
  EXPECT_EQ(rpc2.name, "try_open");
  EXPECT_EQ(rpc2.sender, 3);
  EXPECT_EQ(rpc2.args->get_as<int32_t>("key_id"_key), 12);

  EXPECT_EQ(round_trip(genie::msg_time_ping{1000}).client_time, 1000u);
  auto pong = round_trip(genie::msg_time_pong{1000, 98765});
  EXPECT_EQ(pong.host_time, 98765u);

  genie::msg_state st;
  st.seq = 65535;
  st.ack = 3;
  st.ack_bits = 0x80000001u;
  st.host_time = 1u << 30;
  st.objects = {sample_values(), sample_values()};
  auto st2 = round_trip(st);
  EXPECT_EQ(st2.seq, 65535);
  EXPECT_EQ(st2.ack, 3);
  EXPECT_EQ(st2.ack_bits, 0x80000001u);
  EXPECT_EQ(st2.host_time, 1u << 30);
  ASSERT_EQ(st2.objects.size(), 2u);
  expect_values_equal(st.objects[0], st2.objects[0]);

  genie::msg_field_values fv;
  fv.objects = {sample_values()};
  auto fv2 = round_trip(fv);
  ASSERT_EQ(fv2.objects.size(), 1u);
  expect_values_equal(fv.objects[0], fv2.objects[0]);
}

TEST_F(NetProtocolTest, EncodedSizeMatchesTheBytesAPacketUses) {
  genie::msg_state st;
  auto empty = genie::encode(st).size();
  st.objects = {sample_values()};
  EXPECT_EQ(genie::encode(st).size(), empty + genie::encoded_size(st.objects[0]));
}

// ── Malformed input ─────────────────────────────────────────────────────────

TEST_F(NetProtocolTest, WrongVersionOrKindIsRejected) {
  auto bytes = genie::encode(genie::msg_bye{"x"});
  genie::msg_reject rj;
  EXPECT_FALSE(genie::decode(bytes, rj));
  bytes[0] = std::byte{static_cast<uint8_t>(genie::kNetProtocolVersion + 1)};
  genie::msg_bye bye;
  EXPECT_FALSE(genie::decode(bytes, bye));
  EXPECT_FALSE(genie::peek_kind(bytes).has_value());
  // Trailing garbage is rejected too.
  auto ok = genie::encode(genie::msg_bye{"x"});
  ok.push_back(std::byte{0});
  EXPECT_FALSE(genie::decode(ok, bye));
}

TEST_F(NetProtocolTest, EveryTruncationIsRejected) {
  genie::msg_state st;
  st.objects = {sample_values()};
  const auto full = genie::encode(st);
  for (size_t n = 0; n < full.size(); ++n) {
    genie::msg_state out;
    EXPECT_FALSE(genie::decode(std::span<const std::byte>(full.data(), n), out)) << n;
  }
}

TEST_F(NetProtocolTest, HugeCountsDoNotAllocate) {
  // A state packet claiming 2^60 objects in a few bytes.
  genie::net_writer w;
  w.u8(genie::kNetProtocolVersion);
  w.u8(static_cast<uint8_t>(genie::msg_kind::state));
  w.u16(1);
  w.u16(0);
  w.u32(0);
  w.varint(0);
  w.varint(1ull << 60);
  genie::msg_state out;
  EXPECT_FALSE(genie::decode(w.buffer(), out));
  // A field vector claiming 2^40 floats.
  genie::net_writer f;
  f.u8(bdg::bison::field::tag_of<std::vector<float>>());
  f.varint(1ull << 40);
  genie::net_reader r{f.buffer()};
  bdg::bison::field value;
  EXPECT_FALSE(r.field(value));
}

TEST_F(NetProtocolTest, RandomBytesNeverCrash) {
  std::mt19937 rng(2026);
  std::uniform_int_distribution<int> byte(0, 255);
  std::uniform_int_distribution<int> len(0, 300);
  const auto kinds = static_cast<int>(genie::msg_kind::kind_count);
  for (int iter = 0; iter < 20000; ++iter) {
    std::vector<std::byte> data(static_cast<size_t>(len(rng)));
    for (auto& b : data)
      b = std::byte{static_cast<uint8_t>(byte(rng))};
    if (data.size() >= 2) {
      data[0] = std::byte{genie::kNetProtocolVersion};
      data[1] = std::byte{static_cast<uint8_t>(1 + iter % (kinds - 1))};
    }
    genie::msg_state s;
    genie::msg_spawn sp;
    genie::msg_rpc rpc;
    genie::msg_hello h;
    genie::msg_peer_list pl;
    genie::msg_field_values fv;
    genie::msg_component_added ca;
    (void)genie::decode(data, s);
    (void)genie::decode(data, sp);
    (void)genie::decode(data, rpc);
    (void)genie::decode(data, h);
    (void)genie::decode(data, pl);
    genie::msg_input in;
    (void)genie::decode(data, in);
    (void)genie::decode(data, fv);
    (void)genie::decode(data, ca);
  }
  SUCCEED();
}

// ── Ack window ──────────────────────────────────────────────────────────────

TEST(NetAckWindow, TracksLatestAndBits) {
  genie::ack_window w;
  EXPECT_FALSE(w.any());
  w.receive(10);
  w.receive(12);
  w.receive(11);
  w.receive(8);
  EXPECT_EQ(w.latest(), 12);
  EXPECT_TRUE(w.contains(12));
  EXPECT_TRUE(w.contains(11));
  EXPECT_TRUE(w.contains(10));
  EXPECT_FALSE(w.contains(9));
  EXPECT_TRUE(w.contains(8));
  auto acked = genie::ack_window::acknowledged(w.latest(), w.bits());
  EXPECT_EQ(acked, (std::vector<uint16_t>{12, 11, 10, 8}));
}

TEST(NetAckWindow, HandlesWrapAround) {
  genie::ack_window w;
  w.receive(65534);
  w.receive(65535);
  w.receive(1);
  w.receive(0);
  EXPECT_EQ(w.latest(), 1);
  EXPECT_TRUE(w.contains(0));
  EXPECT_TRUE(w.contains(65535));
  EXPECT_TRUE(w.contains(65534));
  EXPECT_FALSE(w.contains(65533));
  EXPECT_TRUE(genie::seq_newer(1, 65535));
  EXPECT_FALSE(genie::seq_newer(65535, 1));
  // Old sequences outside the window are forgotten, big jumps reset.
  w.receive(100);
  EXPECT_FALSE(w.contains(1));
  EXPECT_TRUE(w.contains(100));
  auto acked = genie::ack_window::acknowledged(1, 0b11);
  EXPECT_EQ(acked, (std::vector<uint16_t>{1, 0, 65535}));
}
