# Standalone benchmarks (spec/59_main_loop_performance/DESIGN.md section 6).
# Built only with -DGENIE_BUILD_BENCHMARKS=ON and never registered with ctest:
# their output is timing, not pass/fail. (test_frame_counts.cpp here is the
# exception: counts, registered with ctest by tests/CMakeLists.txt.)
add_executable(genie_bench_spatial_nav bench_spatial_nav.cpp)
target_link_libraries(genie_bench_spatial_nav PRIVATE genie_navigation genie_spatial)
set_target_properties(genie_bench_spatial_nav PROPERTIES FOLDER tests)

add_executable(genie_bench_transforms bench_transforms.cpp)
target_include_directories(genie_bench_transforms PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_bench_transforms PRIVATE genie_engine)
set_target_properties(genie_bench_transforms PROPERTIES FOLDER tests)

add_executable(genie_bench_physics bench_physics.cpp)
target_include_directories(genie_bench_physics PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_bench_physics PRIVATE genie_engine)
set_target_properties(genie_bench_physics PROPERTIES FOLDER tests)

add_executable(genie_bench_sprites bench_sprites.cpp)
target_include_directories(genie_bench_sprites PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_bench_sprites PRIVATE genie_engine genie_toolchains GTest::gtest)
set_target_properties(genie_bench_sprites PROPERTIES FOLDER tests)

add_executable(genie_bench_cull_volumes bench_cull_volumes.cpp)
target_include_directories(genie_bench_cull_volumes PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_bench_cull_volumes PRIVATE genie_engine genie_toolchains GTest::gtest)
set_target_properties(genie_bench_cull_volumes PROPERTIES FOLDER tests)

add_executable(genie_bench_blocks bench_blocks.cpp)
target_include_directories(genie_bench_blocks PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_bench_blocks PRIVATE genie_engine genie_toolchains GTest::gtest)
set_target_properties(genie_bench_blocks PROPERTIES FOLDER tests)
