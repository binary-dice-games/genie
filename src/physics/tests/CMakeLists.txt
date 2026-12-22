genie_add_test(genie_physics_tests test_box2d_smoke.cpp test_physics_manager.cpp
               test_physics_task_pool.cpp)

# test_box2d_smoke.cpp includes <box2d/box2d.h> directly to test the
# vendored dependency itself, ahead of physics_manager existing to wrap it.
# box2d is linked PRIVATE into genie_core (physics_manager.hpp is
# pimpl'd, so no other consumer of genie_core needs the header) -- this
# test needs its own explicit link to see box2d's include directory.
target_link_libraries(genie_physics_tests PRIVATE box2d)
