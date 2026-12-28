// RPC micro-benchmark: rmi::client + rmi::server over memory_transport, with
// each serializer the bison under test has, and rmi::standalone; the pieces
// (codec, copy, std::async) are timed apart.
// Prints medians in microseconds.
#include "src/rmi/rmi.hpp"
#include "src/rmi/shared/schemas.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <future>
#include <string>
#include <vector>

using namespace bdg::bison;
using clk = std::chrono::steady_clock;

template <typename Fn>
static double median_us(int n, Fn&& fn) {
  std::vector<double> t;
  t.reserve(n);
  for (int i = 0; i < n; ++i) {
    auto a = clk::now();
    fn(i);
    t.push_back(std::chrono::duration<double, std::micro>(clk::now() - a).count());
  }
  std::sort(t.begin(), t.end());
  return t[t.size() / 2];
}

static dynamic small_args(int i) {
  dynamic d;
  d["x"_key] = float(i);
  d["y"_key] = 2.0f;
  return d;
}

// A UI template like the ones wish registers: a tree of `n` widgets.
static dynamic tree(int n) {
  dynamic root;
  root["type"_key] = std::string{"VerticalLayout"};
  dynamic kids;
  for (int i = 0; i < n; ++i) {
    dynamic w;
    w["type"_key] = std::string{"Button"};
    w["name"_key] = "button_" + std::to_string(i);
    w["label"_key] = std::string{"A button label"};
    w["width"_key] = -1.0f;
    w["visible"_key] = true;
    kids[size_t(i)] = dynamic_ptr{std::move(w)};
  }
  root["children"_key] = dynamic_ptr{std::move(kids)};
  return root;
}

template <typename Backend>
static void run(const char* name, Backend& c) {
  auto p = c.instantiate(0U, "Bench"_key, dynamic{}).get();
  auto echo_blob = [&](size_t bytes, int n) {
    return median_us(n, [&](int) {
      dynamic d;
      d["data"_key] = std::vector<uint8_t>(bytes, 7);
      p.call("sink"_key, std::move(d)).get();
    });
  };
  for (int i = 0; i < 500; ++i)
    p.call("sink"_key, small_args(i)).get();
  std::printf("%-12s call small args      %9.1f us\n", name, median_us(5000, [&](int i) { p.call("sink"_key, small_args(i)).get(); }));
  std::printf("%-12s set 2 fields         %9.1f us\n", name, median_us(3000, [&](int i) { p.set(small_args(i)).get(); }));
  std::printf("%-12s get all              %9.1f us\n", name, median_us(3000, [&](int) { p.get().get(); }));
  std::printf("%-12s instantiate+destroy  %9.1f us\n", name, median_us(1500, [&](int) {
                auto q = c.instantiate(0U, "Bench"_key, dynamic{}).get();
                c.destroy(std::move(q));
              }));
  std::printf("%-12s call tree 200 nodes  %9.1f us\n", name, median_us(300, [&](int) { p.call("sink"_key, tree(200)).get(); }));
  std::printf("%-12s call blob 1 MiB      %9.1f us\n", name, echo_blob(1u << 20, 200));
  // Pipelined, no round trip wait: throughput of the path itself.
  std::printf("%-12s 1000 oneway + 1 call %9.1f us/call\n", name, median_us(20, [&](int) {
                for (int i = 0; i < 1000; ++i)
                  p.call("sink"_key, small_args(i), true).get();
                p.call("sink"_key, small_args(0)).get();
              }) / 1000.0);
  c.destroy(std::move(p));
}

int main() {
  auto proto = dynamic_ptr{"Bench"_key, {{"x"_key, 0.0f}, {"y"_key, 0.0f}, {"name"_key, std::string{"bench"}}}};
  proto->addMethod("sink"_key, method{[](dynamic&, const dynamic&) -> dynamic { return dynamic{}; }});
  dynamic::addClass(0U, proto);
  rmi::shared::register_all_schemas();

  std::printf("-- pieces --\n");
  auto codec = [](const dynamic& payload) {
    rmi::shared::envelope e;
    e.kind = rmi::shared::constants::KIND_REQUEST;
    e.op = rmi::shared::constants::OP_CALL;
    e.payload = payload.clone();
    auto f = e.encode();
    auto d = rmi::shared::envelope::decode(f);
    if (d.payload.empty())
      std::abort();
  };
  dynamic blob;
  blob["data"_key] = std::vector<uint8_t>(1u << 20, 7);
  const dynamic s = small_args(1), t200 = tree(200);
  auto clone_only = [](const dynamic& d) { auto c = d.clone(); if (c.empty()) std::abort(); };
  std::printf("%-33s %9.2f us (of which clone %.2f)\n", "encode+decode small", median_us(20000, [&](int) { codec(s); }), median_us(20000, [&](int) { clone_only(s); }));
  std::printf("%-33s %9.2f us (of which clone %.2f)\n", "encode+decode tree 200", median_us(500, [&](int) { codec(t200); }), median_us(500, [&](int) { clone_only(t200); }));
  std::printf("%-33s %9.2f us (of which clone %.2f)\n", "encode+decode blob 1 MiB", median_us(200, [&](int) { codec(blob); }), median_us(200, [&](int) { clone_only(blob); }));
  std::printf("%-33s %9.2f us\n", "std::async(launch::async).get()", median_us(5000, [&](int) { std::async(std::launch::async, [] { return true; }).get(); }));

  std::printf("-- end to end --\n");
  auto client_server = [](const char* name, auto... serializer) {
    rmi::transport::memory_server_transport mt;
    rmi::server srv{mt, serializer...};
    srv.listen(dynamic{});
    rmi::client c{mt.connect(), serializer...};
    c.connect();
    run(name, c);
    c.disconnect();
    srv.stop();
  };
  client_server("client"); // the default: bison_serializer once patch 02 is in
#if __has_include("src/rmi/shared/serializer.hpp")
  client_server("client, null", rmi::shared::serializer_ptr{std::make_shared<rmi::shared::null_serializer>()});
#endif
#ifndef NO_STANDALONE
  {
    rmi::standalone sa;
    sa.connect();
    run("standalone", sa);
    sa.disconnect();
  }
#endif
}
