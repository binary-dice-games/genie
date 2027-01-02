# Demo scene smoke tests (spec/26_genie_app_and_demos DESIGN.md section 7):
# every scene of the demo project runs 120 frames in the real app, in game
# mode with its scripts, and must log no error. Exit code 4 (no renderer in
# this environment) skips.
set(GENIE_DEMO_SCENES hub sprites lighting particles animation physics triggers audio input navigation
    scripting shapes prefabs camera text_ui video tilemap tilemap_platformer tilemap_volume
    tilemap_volume_perspective tilemap_isometric tilemap_perspective view_directions
    tilemap_ambient_occlusion tilemap_blocks tilemap_buildings
    persistence world_village world_forest world_shore cull_volumes)
foreach(scene IN LISTS GENIE_DEMO_SCENES)
  add_test(NAME demo_scene_${scene}
      COMMAND $<TARGET_FILE:genie> --mode=game --scene=scenes/${scene}.scene --exit_after_frames=120
              --log_level=error)
  set_tests_properties(demo_scene_${scene} PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=offscreen;SDL_AUDIODRIVER=dummy"
      FAIL_REGULAR_EXPRESSION "\\[genie\\] error"
      SKIP_RETURN_CODE 4 TIMEOUT 120 RESOURCE_LOCK genie_window)
endforeach()
