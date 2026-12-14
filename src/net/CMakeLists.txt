# Networking (spec/39_networking): replication, sessions, drivers. Part of
# genie_core (the manager lives in genie::context); this file only lists the
# sources. The loopback driver is always built; the UDP (ENet) driver only
# with GENIE_ENABLE_NET (top-level CMakeLists.txt).
target_sources(genie_core PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/net_attributes.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/net_config.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/net_config.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/net_driver.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/loopback_driver.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/loopback_driver.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/net_protocol.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/net_protocol.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/replicator.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/replicator.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/interpolator.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/interpolator.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/net_session.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/net_session.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/network_manager.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/network_manager.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/prediction.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/prediction.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/sim_clock.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/net_prediction.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/lag_history.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/lag_history.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/delayed_driver.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/delayed_driver.cpp
  ${CMAKE_SOURCE_DIR}/src/scene/network_component.hpp
  ${CMAKE_SOURCE_DIR}/src/scene/network_component.cpp
)

# The default driver (make_default_net_driver): UDP over ENet, or none.
if(GENIE_ENABLE_NET)
  target_sources(genie_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/udp_driver.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/udp_driver.cpp
  )
  target_link_libraries(genie_core PRIVATE enet)
else()
  target_sources(genie_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/no_udp_driver.cpp)
endif()
