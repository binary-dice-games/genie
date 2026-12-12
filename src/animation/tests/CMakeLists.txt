genie_add_test(genie_animation_tests
  test_animation_manager.cpp
  test_animatable.cpp
  test_animation_data.cpp
  test_property_animation.cpp
)
target_link_libraries(genie_animation_tests PRIVATE genie_toolchains)
