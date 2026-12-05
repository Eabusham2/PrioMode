cmake_minimum_required(VERSION 3.20)
project(PrioMode VERSION 1.0.0 LANGUAGES C CXX)

# PrioMode = game-mode + MaxPrioGames + task-prio-memory in one native exe.
# originals/ holds the three repositories unchanged (with history). Files that
# PrioMode had to change were copied into src/ and edited there; everything
# else compiles straight from originals/.

set(PM_VERSION "${PROJECT_VERSION}" CACHE STRING "Release version (major.minor.patch)")
if(NOT PM_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
  message(FATAL_ERROR "PM_VERSION must be major.minor.patch")
endif()
string(REPLACE "." "," PM_VERSION_COMMA "${PM_VERSION}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 99)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(GM originals/game-mode/src)
set(MPG originals/MaxPrioGames/src)
set(MPG_TESTS originals/MaxPrioGames/tests)

# Portable parts: saved-rule model (Task Priority Memory port) and
# MaxPrioGames' matching policy, catalog and Steam cache parser.
add_library(pm_rules STATIC src/rules/rules.cpp)
target_include_directories(pm_rules PUBLIC src/rules)
add_library(mpg_policy STATIC ${MPG}/policy.cpp ${MPG}/catalog.cpp ${MPG}/steam_cache.cpp)
target_include_directories(mpg_policy PUBLIC ${MPG})

include(CTest)
if(BUILD_TESTING)
  add_executable(rules_test tests/rules_test.cpp)
  target_link_libraries(rules_test PRIVATE pm_rules)
  add_test(NAME saved_rules_format COMMAND rules_test)
  # MaxPrioGames' own tests, unchanged.
  add_executable(catalog_test ${MPG_TESTS}/catalog_test.cpp)
  target_link_libraries(catalog_test PRIVATE mpg_policy)
  add_test(NAME curated_catalog COMMAND catalog_test)
  add_executable(steam_cache_test ${MPG_TESTS}/steam_cache_test.cpp)
  target_link_libraries(steam_cache_test PRIVATE mpg_policy)
  add_test(NAME steam_appinfo_classification COMMAND steam_cache_test)
  add_executable(backend_test ${MPG_TESTS}/backend_test.cpp ${MPG}/discovery.cpp)
  target_link_libraries(backend_test PRIVATE mpg_policy)
  add_test(NAME process_matching_policy COMMAND backend_test)
  foreach(test_target rules_test catalog_test steam_cache_test backend_test)
    if(MSVC)
      target_compile_options(${test_target} PRIVATE /W4 /utf-8 /UNDEBUG)
    else()
      target_compile_options(${test_target} PRIVATE -Wall -Wextra -UNDEBUG)
    endif()
  endforeach()
endif()

if(WIN32)
  enable_language(RC)
  set(PM_CXX_DEFINITIONS UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000006)
  set(PM_WINDOWS_LIBS user32 gdi32 comctl32 comdlg32 shell32 shlwapi advapi32
    ole32 oleaut32 uuid psapi taskschd)

  # GameMode's engine (ANSI C, as in game-mode). src/gamemode comes first so
  # PrioMode's engine.h is used; config.h/known_lists come from originals.
  add_library(gamemode_core STATIC
    src/gamemode/engine.c src/gamemode/config.c ${GM}/known_lists.c ${GM}/modes.c)
  target_include_directories(gamemode_core PUBLIC src/gamemode ${GM})
  target_link_libraries(gamemode_core PUBLIC advapi32 psapi shell32)

  # C++ half: priority monitor (MaxPrioGames + saved rules) and the tab pages.
  add_library(priomode_cxx STATIC
    src/app/bridge.cpp src/app/storage.cpp src/app/games_page.cpp src/app/rules_page.cpp src/app/smoke.cpp
    src/priority/engine.cpp src/priority/config.cpp src/priority/startup.cpp ${MPG}/discovery.cpp)
  target_include_directories(priomode_cxx PUBLIC src/app src/priority ${MPG})
  target_compile_definitions(priomode_cxx PRIVATE ${PM_CXX_DEFINITIONS})
  target_link_libraries(priomode_cxx PUBLIC mpg_policy pm_rules ${PM_WINDOWS_LIBS})

  configure_file(resource.rc.in generated/resource.rc @ONLY)
  add_executable(PrioMode WIN32 src/gamemode/gui.c "${CMAKE_CURRENT_BINARY_DIR}/generated/resource.rc")
  target_include_directories(PrioMode PRIVATE src/gamemode ${GM} src/app)
  target_link_libraries(PrioMode PRIVATE gamemode_core priomode_cxx)

  if(MSVC)
    target_compile_options(priomode_cxx PRIVATE /W4 /utf-8 /permissive- /Zc:__cplusplus /EHsc /guard:cf)
    target_compile_options(mpg_policy PRIVATE /W4 /utf-8 /permissive-)
    target_compile_options(pm_rules PRIVATE /W4 /utf-8 /permissive-)
    target_compile_options(gamemode_core PRIVATE /W3 /guard:cf /D_CRT_SECURE_NO_WARNINGS)
    target_compile_options(PrioMode PRIVATE /W3 /guard:cf /D_CRT_SECURE_NO_WARNINGS)
    foreach(target PrioMode priomode_cxx mpg_policy pm_rules gamemode_core)
      target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:/O1> $<$<CONFIG:Release>:/GL> $<$<CONFIG:Release>:/Gy> $<$<CONFIG:Release>:/Gw>)
    endforeach()
    target_link_options(PrioMode PRIVATE /MANIFEST:NO /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /guard:cf
      $<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
  else()
    foreach(target PrioMode priomode_cxx mpg_policy pm_rules gamemode_core)
      target_compile_options(${target} PRIVATE -Wall -Wextra -Os -ffunction-sections -fdata-sections)
    endforeach()
    target_link_options(PrioMode PRIVATE -static -static-libgcc -static-libstdc++ -Wl,--gc-sections)
  endif()
  install(TARGETS PrioMode RUNTIME DESTINATION .)

  if(BUILD_TESTING)
    target_compile_definitions(backend_test PRIVATE ${PM_CXX_DEFINITIONS})
    target_link_libraries(backend_test PRIVATE advapi32 shell32 ole32 uuid)
    # MaxPrioGames' Windows tests, run against PrioMode's copies of the code.
    add_executable(backend_helper ${MPG_TESTS}/backend_helper.cpp)
    target_compile_definitions(backend_helper PRIVATE ${PM_CXX_DEFINITIONS})
    add_executable(config_test ${MPG_TESTS}/config_test.cpp src/priority/config.cpp)
    target_include_directories(config_test PRIVATE ${MPG})
    target_compile_definitions(config_test PRIVATE ${PM_CXX_DEFINITIONS})
    target_link_libraries(config_test PRIVATE mpg_policy shell32 ole32 advapi32 uuid)
    add_executable(backend_windows_test ${MPG_TESTS}/backend_windows_test.cpp src/priority/engine.cpp ${MPG}/discovery.cpp)
    target_include_directories(backend_windows_test PRIVATE src/priority ${MPG})
    target_compile_definitions(backend_windows_test PRIVATE ${PM_CXX_DEFINITIONS})
    target_link_libraries(backend_windows_test PRIVATE mpg_policy pm_rules advapi32 shell32 ole32 uuid)
    # New tests for the merge.
    add_executable(rules_windows_test tests/rules_windows_test.cpp src/priority/engine.cpp ${MPG}/discovery.cpp)
    target_include_directories(rules_windows_test PRIVATE src/priority ${MPG})
    target_compile_definitions(rules_windows_test PRIVATE ${PM_CXX_DEFINITIONS})
    target_link_libraries(rules_windows_test PRIVATE mpg_policy pm_rules advapi32 shell32 ole32 uuid)
    add_executable(gamemode_protect_test tests/gamemode_protect_test.c)
    target_link_libraries(gamemode_protect_test PRIVATE gamemode_core user32 gdi32)
    foreach(test_target config_test backend_windows_test backend_helper rules_windows_test)
      if(MSVC)
        target_compile_options(${test_target} PRIVATE /W4 /utf-8 /UNDEBUG /EHsc)
      else()
        target_link_options(${test_target} PRIVATE -municode -static)
      endif()
    endforeach()
    if(NOT MSVC)
      target_link_options(gamemode_protect_test PRIVATE -static)
    endif()
    add_dependencies(backend_windows_test backend_helper)
    add_dependencies(rules_windows_test backend_helper)
    add_dependencies(gamemode_protect_test backend_helper)
    add_test(NAME settings_persistence COMMAND config_test)
    add_test(NAME process_priority_affinity COMMAND backend_windows_test "$<TARGET_FILE:backend_helper>")
    add_test(NAME saved_rules_on_real_process COMMAND rules_windows_test "$<TARGET_FILE:backend_helper>")
    add_test(NAME game_mode_keeps_managed_programs COMMAND gamemode_protect_test "$<TARGET_FILE:backend_helper>")
    set_tests_properties(process_priority_affinity saved_rules_on_real_process game_mode_keeps_managed_programs
      PROPERTIES TIMEOUT 90)
  endif()
else()
  message(STATUS "Non-Windows host: building the portable tests only.")
endif()
