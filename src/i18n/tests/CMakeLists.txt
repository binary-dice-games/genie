# genie_i18n depends on wish_client only: wired in directly, like the
# toolchains (spec/44_game_ui).
add_executable(genie_i18n_tests test_i18n_text.cpp)
target_include_directories(genie_i18n_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_i18n_tests PRIVATE genie_i18n gtest gtest_main)
gtest_discover_tests(genie_i18n_tests)
set_target_properties(genie_i18n_tests PROPERTIES FOLDER tests)

# localization_manager needs the engine (file system, events, registry).
genie_add_test(genie_localization_tests test_localization_manager.cpp)
