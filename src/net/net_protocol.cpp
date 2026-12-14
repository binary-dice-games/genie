// MIT License © 2026 Binary Dice Games
/// @file net_protocol.cpp
/// @brief Wire encoding of genie network messages
///        (spec/39_networking/DESIGN.md section 9.4, docs/networking.md).
#include "src/net/net_protocol.hpp"
#include "src/net/prediction.hpp"

#include "src/bison/bison_serialization.hpp"

#include <cstring>

namespace bdg::genie {

using namespace bdg::bison;

// ── net_writer ─────────────────────────────────────────────────────────────

void net_writer::u16(uint16_t v) {
  u8(static_cast<uint8_t>(v >> 8));
  u8(static_cast<uint8_t>(v));
}

void net_writer::u32(uint32_t v) {
  u8(static_cast<uint8_t>(v >> 24));
  u8(static_cast<uint8_t>(v >> 16));
  u8(static_cast<uint8_t>(v >> 8));
  u8(static_cast<uint8_t>(v));
}

void net_writer::varint(uint64_t v) {
  do {
    uint8_t b = static_cast<uint8_t>(v & 0x7Fu);
    v >>= 7;
    if (v != 0)
      b |= 0x80u;
    u8(b);
  } while (v != 0);
}

void net_writer::str(const std::string& s) {
  varint(s.size());
  const auto* p = reinterpret_cast<const std::byte*>(s.data());
  buf_.insert(buf_.end(), p, p + s.size());
}

void net_writer::bytes(std::span<const std::byte> b) {
  varint(b.size());
  raw(b);
}

void net_writer::field(const bison::field& f) {
  buffer_serializer out(32);
  f.serialize(out);
  const auto& b = out.buffer();
  const auto* p = reinterpret_cast<const std::byte*>(b.data());
  buf_.insert(buf_.end(), p, p + b.size());
}

void net_writer::object(const dynamic& d) {
  buffer_serializer out(256);
  d.serialize(out);
  const auto& b = out.buffer();
  bytes(std::span<const std::byte>(reinterpret_cast<const std::byte*>(b.data()), b.size()));
}

// ── net_reader ─────────────────────────────────────────────────────────────

bool net_reader::need(size_t n) {
  if (!ok_ || remaining() < n) {
    ok_ = false;
    return false;
  }
  return true;
}

uint8_t net_reader::u8() {
  if (!need(1))
    return 0;
  return static_cast<uint8_t>(data_[pos_++]);
}

uint16_t net_reader::u16() {
  if (!need(2))
    return 0;
  uint16_t v = static_cast<uint16_t>(static_cast<uint8_t>(data_[pos_]) << 8 | static_cast<uint8_t>(data_[pos_ + 1]));
  pos_ += 2;
  return v;
}

uint32_t net_reader::u32() {
  if (!need(4))
    return 0;
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i)
    v = (v << 8) | static_cast<uint8_t>(data_[pos_ + i]);
  pos_ += 4;
  return v;
}

uint64_t net_reader::varint() {
  uint64_t result = 0;
  for (unsigned shift = 0; shift < 64; shift += 7) {
    if (!need(1))
      return 0;
    const uint8_t b = static_cast<uint8_t>(data_[pos_++]);
    result |= static_cast<uint64_t>(b & 0x7Fu) << shift;
    if ((b & 0x80u) == 0)
      return result;
  }
  ok_ = false;
  return 0;
}

net_id net_reader::id() {
  net_id out;
  const uint64_t origin = varint();
  const uint64_t serial = varint();
  if (origin > 0xFFFFFFFFull || serial > 0xFFFFFFFFull) {
    ok_ = false;
    return {};
  }
  out.origin = static_cast<uint32_t>(origin);
  out.serial = static_cast<uint32_t>(serial);
  return out;
}

size_t net_reader::count(size_t min_item_bytes) {
  const uint64_t n = varint();
  if (!ok_)
    return 0;
  if (min_item_bytes == 0)
    min_item_bytes = 1;
  if (n > remaining() / min_item_bytes) {
    ok_ = false;
    return 0;
  }
  return static_cast<size_t>(n);
}

std::string net_reader::str() {
  const size_t n = count(1);
  if (!need(n))
    return {};
  std::string s(reinterpret_cast<const char*>(data_.data() + pos_), n);
  pos_ += n;
  return s;
}

std::vector<std::byte> net_reader::bytes() {
  const size_t n = count(1);
  if (!need(n))
    return {};
  std::vector<std::byte> b(data_.begin() + static_cast<std::ptrdiff_t>(pos_),
      data_.begin() + static_cast<std::ptrdiff_t>(pos_ + n));
  pos_ += n;
  return b;
}

bool net_reader::read_dynamic_fields(dynamic& out, int depth) {
  const size_t n = count(5); // key (4) + tag (1)
  for (size_t i = 0; i < n && ok_; ++i) {
    const key_t k = key();
    bison::field f;
    if (!field(f, depth - 1))
      return false;
    out[k] = std::move(f);
  }
  return ok_;
}

bool net_reader::field(bison::field& out, int depth) {
  if (depth <= 0) {
    ok_ = false;
    return false;
  }
  const uint8_t tag = u8();
  if (!ok_)
    return false;
  auto read_float = [this] {
    uint32_t bits = u32();
    float f = 0.0f;
    std::memcpy(&f, &bits, 4);
    return f;
  };
  if (tag == bison::field::tag_of<std::monostate>()) {
    out = bison::field{std::monostate{}};
  } else if (tag == bison::field::tag_of<hash_t>()) {
    out = bison::field{static_cast<hash_t>(u32())};
  } else if (tag == bison::field::tag_of<key_t>()) {
    out = bison::field{key_t{u32()}};
  } else if (tag == bison::field::tag_of<bool>()) {
    out = bison::field{u8() != 0};
  } else if (tag == bison::field::tag_of<int32_t>()) {
    out = bison::field{static_cast<int32_t>(u32())};
  } else if (tag == bison::field::tag_of<float>()) {
    out = bison::field{read_float()};
  } else if (tag == bison::field::tag_of<std::string>()) {
    out = bison::field{str()};
  } else if (tag == bison::field::tag_of<std::vector<bool>>()) {
    const size_t n = count(1);
    std::vector<bool> v(n);
    for (size_t i = 0; i < n; ++i)
      v[i] = u8() != 0;
    out = bison::field{std::move(v)};
  } else if (tag == bison::field::tag_of<std::vector<int32_t>>()) {
    const size_t n = count(4);
    std::vector<int32_t> v(n);
    for (size_t i = 0; i < n; ++i)
      v[i] = static_cast<int32_t>(u32());
    out = bison::field{std::move(v)};
  } else if (tag == bison::field::tag_of<std::vector<float>>()) {
    const size_t n = count(4);
    std::vector<float> v(n);
    for (size_t i = 0; i < n; ++i)
      v[i] = read_float();
    out = bison::field{std::move(v)};
  } else if (tag == bison::field::tag_of<std::vector<uint8_t>>()) {
    const size_t n = count(1);
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i)
      v[i] = u8();
    out = bison::field{std::move(v)};
  } else if (tag == bison::field::tag_of<dynamic_ptr>()) {
    if (u8() == 0) {
      out = bison::field{std::shared_ptr<dynamic>{}};
    } else {
      dynamic plain;
      if (!read_dynamic_fields(plain, depth))
        return false;
      const key_t ns = plain.get_as<key_t>(key_t{dynamic::NAMESPACE}, key_t{0U});
      const key_t klass = plain.get_as<key_t>(key_t{dynamic::CLASS}, key_t{0U});
      dynamic_ptr inst = klass.id != 0 ? dynamic::create_instance(ns, klass) : dynamic_ptr{nullptr};
      if (!inst)
        inst = dynamic_ptr{std::make_shared<dynamic>()};
      plain.forEach([&](key_t k, const bison::field& f) { (*inst)[k] = f; });
      out = bison::field{inst};
    }
  } else {
    ok_ = false;
  }
  return ok_;
}

dynamic_ptr net_reader::object() {
  const std::vector<std::byte> blob = bytes();
  if (!ok_)
    return dynamic_ptr{nullptr};
  // The blob is a dynamic's field list: re-read it as a dynamic_ptr field.
  std::vector<std::byte> framed;
  framed.reserve(blob.size() + 2);
  framed.push_back(static_cast<std::byte>(bison::field::tag_of<dynamic_ptr>()));
  framed.push_back(std::byte{1});
  framed.insert(framed.end(), blob.begin(), blob.end());
  net_reader inner{framed};
  bison::field f;
  if (!inner.field(f) || !inner.at_end() || !f.is<dynamic_ptr>()) {
    ok_ = false;
    return dynamic_ptr{nullptr};
  }
  return f.as<dynamic_ptr>();
}

// ── Messages ───────────────────────────────────────────────────────────────

namespace {

net_writer begin(msg_kind kind) {
  net_writer w;
  w.u8(kNetProtocolVersion);
  w.u8(static_cast<uint8_t>(kind));
  return w;
}

/// Opens @p data as @p kind; false on a version/kind mismatch.
bool open(std::span<const std::byte> data, msg_kind kind, net_reader& r) {
  if (data.size() > kNetMaxMessageBytes)
    return false;
  return r.u8() == kNetProtocolVersion && r.u8() == static_cast<uint8_t>(kind) && r.ok();
}

bool finish(const net_reader& r) {
  return r.ok() && r.at_end();
}

void write_values(net_writer& w, const net_object_values& o) {
  w.id(o.id);
  w.u8(o.epoch);
  w.varint(o.fields.size());
  for (const auto& f : o.fields) {
    w.key(f.component);
    w.key(f.key);
    w.varint(f.change_seq);
    w.field(f.value);
  }
}

bool read_values(net_reader& r, net_object_values& o) {
  o.id = r.id();
  o.epoch = r.u8();
  const size_t n = r.count(10);
  o.fields.resize(n);
  for (size_t i = 0; i < n && r.ok(); ++i) {
    auto& f = o.fields[i];
    f.component = r.key();
    f.key = r.key();
    const uint64_t seq = r.varint();
    if (seq > 0xFFFFFFFFull)
      r.fail();
    f.change_seq = static_cast<uint32_t>(seq);
    r.field(f.value);
  }
  return r.ok();
}

void write_objects(net_writer& w, const std::vector<net_object_values>& objs) {
  w.varint(objs.size());
  for (const auto& o : objs)
    write_values(w, o);
}

bool read_objects(net_reader& r, std::vector<net_object_values>& objs) {
  const size_t n = r.count(4);
  objs.resize(n);
  for (size_t i = 0; i < n && r.ok(); ++i)
    read_values(r, objs[i]);
  return r.ok();
}

void write_where(net_writer& w, const net_parent_ref& p) {
  w.u8(p.has_parent ? 1 : 0);
  if (p.has_parent)
    w.id(p.parent);
  else
    w.key(p.layer);
  w.key(p.entry);
}

void read_where(net_reader& r, net_parent_ref& p) {
  p.has_parent = r.u8() != 0;
  if (p.has_parent)
    p.parent = r.id();
  else
    p.layer = r.key();
  p.entry = r.key();
}

uint8_t read_mode(net_reader& r, net_mode& mode) {
  const uint8_t m = r.u8();
  if (m > 1)
    r.fail();
  mode = static_cast<net_mode>(m);
  return m;
}

} // namespace

std::optional<msg_kind> peek_kind(std::span<const std::byte> data) {
  if (data.size() < 2 || static_cast<uint8_t>(data[0]) != kNetProtocolVersion)
    return std::nullopt;
  const uint8_t k = static_cast<uint8_t>(data[1]);
  if (k == 0 || k >= static_cast<uint8_t>(msg_kind::kind_count))
    return std::nullopt;
  return static_cast<msg_kind>(k);
}

std::vector<std::byte> encode(const msg_hello& m) {
  auto w = begin(msg_kind::hello);
  w.str(m.project_id);
  w.varint(m.content_hash);
  w.str(m.name);
  w.str(m.listen_address);
  w.varint(m.listen_port);
  w.varint(m.sim_rate);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_hello& m) {
  net_reader r{data};
  if (!open(data, msg_kind::hello, r))
    return false;
  m.project_id = r.str();
  m.content_hash = r.varint();
  m.name = r.str();
  m.listen_address = r.str();
  const uint64_t port = r.varint();
  if (port > 0xFFFF)
    r.fail();
  m.listen_port = static_cast<uint16_t>(port);
  const uint64_t rate = r.varint();
  if (rate > 0xFFFFFFFFull)
    r.fail();
  m.sim_rate = static_cast<uint32_t>(rate);
  return finish(r);
}

std::vector<std::byte> encode(const msg_welcome& m) {
  auto w = begin(msg_kind::welcome);
  w.u8(m.peer_id);
  w.u8(static_cast<uint8_t>(m.mode));
  w.varint(m.host_time);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_welcome& m) {
  net_reader r{data};
  if (!open(data, msg_kind::welcome, r))
    return false;
  m.peer_id = r.u8();
  read_mode(r, m.mode);
  m.host_time = r.varint();
  return finish(r);
}

std::vector<std::byte> encode(const msg_reject& m) {
  auto w = begin(msg_kind::reject);
  w.str(m.reason);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_reject& m) {
  net_reader r{data};
  if (!open(data, msg_kind::reject, r))
    return false;
  m.reason = r.str();
  return finish(r);
}

std::vector<std::byte> encode(const msg_peer_list& m) {
  auto w = begin(msg_kind::peer_list);
  w.u8(static_cast<uint8_t>(m.mode));
  w.varint(m.peers.size());
  for (const auto& p : m.peers) {
    w.u8(p.peer_id);
    w.str(p.name);
    w.str(p.address);
    w.varint(p.port);
  }
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_peer_list& m) {
  net_reader r{data};
  if (!open(data, msg_kind::peer_list, r))
    return false;
  read_mode(r, m.mode);
  const size_t n = r.count(4);
  m.peers.resize(n);
  for (size_t i = 0; i < n && r.ok(); ++i) {
    m.peers[i].peer_id = r.u8();
    m.peers[i].name = r.str();
    m.peers[i].address = r.str();
    const uint64_t port = r.varint();
    if (port > 0xFFFF)
      r.fail();
    m.peers[i].port = static_cast<uint16_t>(port);
  }
  return finish(r);
}

std::vector<std::byte> encode(const msg_scene_load& m) {
  auto w = begin(msg_kind::scene_load);
  w.varint(m.load_id);
  w.str(m.path);
  w.str(m.name);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_scene_load& m) {
  net_reader r{data};
  if (!open(data, msg_kind::scene_load, r))
    return false;
  m.load_id = static_cast<uint32_t>(r.varint());
  m.path = r.str();
  m.name = r.str();
  return finish(r);
}

std::vector<std::byte> encode(msg_kind kind, const msg_load_ref& m) {
  auto w = begin(kind);
  w.varint(m.load_id);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_kind kind, msg_load_ref& m) {
  if (kind != msg_kind::scene_loaded && kind != msg_kind::snapshot_begin && kind != msg_kind::snapshot_end)
    return false;
  net_reader r{data};
  if (!open(data, kind, r))
    return false;
  m.load_id = static_cast<uint32_t>(r.varint());
  return finish(r);
}

std::vector<std::byte> encode(const msg_spawn& m) {
  auto w = begin(msg_kind::spawn);
  w.id(m.id);
  w.u8(m.owner);
  write_where(w, m.where);
  w.varint(m.subtree_ids.size());
  for (const auto& id : m.subtree_ids)
    w.id(id);
  if (m.subtree)
    w.object(*m.subtree);
  else
    w.object(dynamic{});
  w.u8(m.key.owner);
  w.varint(m.key.tick);
  w.u8(m.key.index);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_spawn& m) {
  net_reader r{data};
  if (!open(data, msg_kind::spawn, r))
    return false;
  m.id = r.id();
  m.owner = r.u8();
  read_where(r, m.where);
  const size_t n = r.count(2);
  m.subtree_ids.resize(n);
  for (size_t i = 0; i < n && r.ok(); ++i)
    m.subtree_ids[i] = r.id();
  m.subtree = r.object();
  m.key.owner = r.u8();
  const uint64_t tick = r.varint();
  if (tick > 0xFFFFFFFFull)
    r.fail();
  m.key.tick = static_cast<uint32_t>(tick);
  m.key.index = r.u8();
  return finish(r) && m.subtree != nullptr;
}

std::vector<std::byte> encode(msg_kind kind, const msg_object_ref& m) {
  auto w = begin(kind);
  w.id(m.id);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_kind kind, msg_object_ref& m) {
  if (kind != msg_kind::spawned && kind != msg_kind::destroy && kind != msg_kind::ownership_request)
    return false;
  net_reader r{data};
  if (!open(data, kind, r))
    return false;
  m.id = r.id();
  return finish(r);
}

std::vector<std::byte> encode(const msg_component_added& m) {
  auto w = begin(msg_kind::component_added);
  w.id(m.id);
  w.key(m.entry);
  w.object(m.component ? *m.component : dynamic{});
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_component_added& m) {
  net_reader r{data};
  if (!open(data, msg_kind::component_added, r))
    return false;
  m.id = r.id();
  m.entry = r.key();
  m.component = r.object();
  return finish(r) && m.component != nullptr;
}

std::vector<std::byte> encode(const msg_component_removed& m) {
  auto w = begin(msg_kind::component_removed);
  w.id(m.id);
  w.key(m.entry);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_component_removed& m) {
  net_reader r{data};
  if (!open(data, msg_kind::component_removed, r))
    return false;
  m.id = r.id();
  m.entry = r.key();
  return finish(r);
}

std::vector<std::byte> encode(const msg_reparent& m) {
  auto w = begin(msg_kind::reparent);
  w.id(m.id);
  write_where(w, m.where);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_reparent& m) {
  net_reader r{data};
  if (!open(data, msg_kind::reparent, r))
    return false;
  m.id = r.id();
  read_where(r, m.where);
  return finish(r);
}

std::vector<std::byte> encode(const msg_ownership_changed& m) {
  auto w = begin(msg_kind::ownership_changed);
  w.id(m.id);
  w.u8(m.owner);
  w.u8(m.epoch);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_ownership_changed& m) {
  net_reader r{data};
  if (!open(data, msg_kind::ownership_changed, r))
    return false;
  m.id = r.id();
  m.owner = r.u8();
  m.epoch = r.u8();
  return finish(r);
}

std::vector<std::byte> encode(const msg_rpc& m) {
  auto w = begin(msg_kind::rpc);
  w.id(m.target);
  w.u8(m.dest);
  w.u8(m.sender);
  w.str(m.name);
  w.object(m.args ? *m.args : dynamic{});
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_rpc& m) {
  net_reader r{data};
  if (!open(data, msg_kind::rpc, r))
    return false;
  m.target = r.id();
  m.dest = r.u8();
  m.sender = r.u8();
  m.name = r.str();
  m.args = r.object();
  return finish(r) && m.args != nullptr;
}

std::vector<std::byte> encode(const msg_time_ping& m) {
  auto w = begin(msg_kind::time_ping);
  w.varint(m.client_time);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_time_ping& m) {
  net_reader r{data};
  if (!open(data, msg_kind::time_ping, r))
    return false;
  m.client_time = r.varint();
  return finish(r);
}

std::vector<std::byte> encode(const msg_time_pong& m) {
  auto w = begin(msg_kind::time_pong);
  w.varint(m.client_time);
  w.varint(m.host_time);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_time_pong& m) {
  net_reader r{data};
  if (!open(data, msg_kind::time_pong, r))
    return false;
  m.client_time = r.varint();
  m.host_time = r.varint();
  return finish(r);
}

std::vector<std::byte> encode(const msg_bye& m) {
  auto w = begin(msg_kind::bye);
  w.str(m.reason);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_bye& m) {
  net_reader r{data};
  if (!open(data, msg_kind::bye, r))
    return false;
  m.reason = r.str();
  return finish(r);
}

std::vector<std::byte> encode(const msg_state& m) {
  auto w = begin(msg_kind::state);
  w.u16(m.seq);
  w.u16(m.ack);
  w.u32(m.ack_bits);
  w.varint(m.host_time);
  write_objects(w, m.objects);
  w.varint(m.predicted.size());
  for (const auto& p : m.predicted) {
    w.id(p.id);
    w.u8(p.epoch);
    w.varint(p.tick);
    w.bytes(p.state);
  }
  return w.release();
}

std::vector<std::byte> encode(const msg_input& m) {
  auto w = begin(msg_kind::input);
  w.id(m.id);
  w.varint(m.commands.size());
  for (const auto& c : m.commands) {
    w.varint(c.tick);
    w.varint(c.view_time);
    w.bytes(c.data);
  }
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_input& m) {
  net_reader r{data};
  if (!open(data, msg_kind::input, r))
    return false;
  m.id = r.id();
  const size_t n = r.count(3);
  if (n > kMaxInputCommands)
    return false;
  m.commands.resize(n);
  for (size_t i = 0; i < n && r.ok(); ++i) {
    auto& c = m.commands[i];
    const uint64_t tick = r.varint();
    if (tick == 0 || tick > 0xFFFFFFFFull)
      r.fail();
    c.tick = static_cast<uint32_t>(tick);
    c.view_time = r.varint();
    c.data = r.bytes();
    if (c.data.size() > kMaxCommandBytes)
      r.fail();
  }
  return finish(r);
}

bool decode(std::span<const std::byte> data, msg_state& m) {
  net_reader r{data};
  if (!open(data, msg_kind::state, r))
    return false;
  m.seq = r.u16();
  m.ack = r.u16();
  m.ack_bits = r.u32();
  m.host_time = r.varint();
  read_objects(r, m.objects);
  const size_t n = r.count(5);
  m.predicted.resize(n);
  for (size_t i = 0; i < n && r.ok(); ++i) {
    auto& p = m.predicted[i];
    p.id = r.id();
    p.epoch = r.u8();
    const uint64_t tick = r.varint();
    if (tick > 0xFFFFFFFFull)
      r.fail();
    p.tick = static_cast<uint32_t>(tick);
    p.state = r.bytes();
    if (p.state.size() > kMaxStateBytes)
      r.fail();
  }
  return finish(r);
}

std::vector<std::byte> encode(const msg_field_values& m) {
  auto w = begin(msg_kind::field_values);
  write_objects(w, m.objects);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_field_values& m) {
  net_reader r{data};
  if (!open(data, msg_kind::field_values, r))
    return false;
  read_objects(r, m.objects);
  return finish(r);
}

std::vector<std::byte> encode(const msg_link_hello& m) {
  auto w = begin(msg_kind::link_hello);
  w.u8(m.peer_id);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_link_hello& m) {
  net_reader r{data};
  if (!open(data, msg_kind::link_hello, r))
    return false;
  m.peer_id = r.u8();
  return finish(r);
}

std::vector<std::byte> encode(const msg_link_status& m) {
  auto w = begin(msg_kind::link_status);
  w.varint(m.direct.size());
  for (uint8_t p : m.direct)
    w.u8(p);
  return w.release();
}

bool decode(std::span<const std::byte> data, msg_link_status& m) {
  net_reader r{data};
  if (!open(data, msg_kind::link_status, r))
    return false;
  const size_t n = r.count(1);
  m.direct.resize(n);
  for (size_t i = 0; i < n; ++i)
    m.direct[i] = r.u8();
  return finish(r);
}

size_t encoded_size(const net_object_values& v) {
  net_writer w;
  write_values(w, v);
  return w.size();
}

// ── ack_window ─────────────────────────────────────────────────────────────

void ack_window::receive(uint16_t seq) {
  if (!any_) {
    any_ = true;
    latest_ = seq;
    bits_ = 0;
    return;
  }
  if (seq == latest_)
    return;
  if (seq_newer(seq, latest_)) {
    const uint16_t shift = static_cast<uint16_t>(seq - latest_);
    if (shift > 32)
      bits_ = 0;
    else if (shift == 32)
      bits_ = 1u << 31;
    else
      bits_ = (bits_ << shift) | (1u << (shift - 1));
    latest_ = seq;
    return;
  }
  const uint16_t back = static_cast<uint16_t>(latest_ - seq);
  if (back >= 1 && back <= 32)
    bits_ |= 1u << (back - 1);
}

bool ack_window::contains(uint16_t seq) const {
  if (!any_)
    return false;
  if (seq == latest_)
    return true;
  if (seq_newer(seq, latest_))
    return false;
  const uint16_t back = static_cast<uint16_t>(latest_ - seq);
  return back >= 1 && back <= 32 && (bits_ & (1u << (back - 1))) != 0;
}

std::vector<uint16_t> ack_window::acknowledged(uint16_t ack, uint32_t ack_bits) {
  std::vector<uint16_t> out{ack};
  for (uint16_t i = 0; i < 32; ++i)
    if (ack_bits & (1u << i))
      out.push_back(static_cast<uint16_t>(ack - 1 - i));
  return out;
}

} // namespace bdg::genie
