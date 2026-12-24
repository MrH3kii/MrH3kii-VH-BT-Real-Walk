# The tests and the analysis tool run on the host, so they are not built when cross-compiling.
if(NOT CMAKE_CROSSCOMPILING)
  enable_testing()

  add_executable(freewalk_tests
    tests/test_main.cpp
    tests/test_vec.cpp
    tests/test_coords.cpp
    tests/test_config.cpp
    tests/test_keys.cpp
    tests/test_walker.cpp
    tests/test_walk_session.cpp
    tests/test_key_filter.cpp
    tests/test_pe_image.cpp
    tests/test_locator.cpp
    tests/test_recovery.cpp
    tests/test_settings.cpp
    tests/test_motion.cpp
    tests/test_scene_offset.cpp
    tests/test_object_check.cpp
    tests/test_focus_schedule.cpp
    tests/test_door_path.cpp
    tests/test_door_animation.cpp
    tests/test_hint.cpp
  )

  target_include_directories(freewalk_tests PRIVATE tests)
  target_compile_definitions(freewalk_tests PRIVATE FREEWALK_INI_PATH="${CMAKE_CURRENT_SOURCE_DIR}/VH-BT-Real-Walk.ini")
  target_link_libraries(freewalk_tests PRIVATE freewalk_core)
  add_test(NAME freewalk_tests COMMAND freewalk_tests)

  add_executable(freewalk_probe tools/probe.cpp)
  target_link_libraries(freewalk_probe PRIVATE freewalk_core)

  add_executable(freewalk_generate_ini tools/generate_ini.cpp)
  target_link_libraries(freewalk_generate_ini PRIVATE freewalk_core)
endif()
