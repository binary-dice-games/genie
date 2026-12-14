genie_add_test(genie_net_tests
  test_network_component.cpp
  test_loopback_driver.cpp
  test_net_protocol.cpp
  test_replication.cpp
  test_net_session.cpp
  test_net_spawn.cpp
  test_net_authority.cpp
  test_interpolation.cpp
  test_net_scripts.cpp
  test_net_vars.cpp
  test_net_p2p.cpp
  test_prediction.cpp
)

# The UDP driver exists only with GENIE_ENABLE_NET.
if(GENIE_ENABLE_NET)
  target_sources(genie_net_tests PRIVATE test_udp_driver.cpp)
endif()

# test_net_demo.cpp runs the demo project's multiplayer script.
target_sources(genie_net_tests PRIVATE test_net_demo.cpp)
target_compile_definitions(genie_net_tests PRIVATE
  GENIE_DEMO_MULTIPLAYER_SCRIPT="${CMAKE_SOURCE_DIR}/projects/demo/assets/scripts/demos/multiplayer.py")

# Replication cost benchmark (PLAN step 13). ctest runs it as a smoke run
# (GENIE_NET_BENCH_OBJECTS unset: 20 objects); set it for real numbers.
genie_add_test(genie_net_bench net_bench.cpp)
