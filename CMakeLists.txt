cmake_minimum_required(VERSION 3.22)

project(disk-write-watch VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(DWW_BUILD_APP "Build the Qt 6 desktop application (needs Qt 6 Widgets)" ON)
option(DWW_BUILD_TESTS "Build the tests" ON)
option(DWW_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)

# Shared warning flags. The core and the platform adapters also get -Wconversion and
# -Wsign-conversion; the Qt code does not, because Qt's int/qsizetype APIs make them noisy.
add_library(dww_warnings INTERFACE)
add_library(dww_strict_warnings INTERFACE)
if(MSVC)
  target_compile_options(dww_warnings INTERFACE /W4 /permissive- /utf-8 /EHsc /Zc:__cplusplus)
  if(DWW_WARNINGS_AS_ERRORS)
    target_compile_options(dww_warnings INTERFACE /WX)
  endif()
  target_compile_definitions(dww_warnings INTERFACE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  target_compile_options(dww_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow)
  target_compile_options(dww_strict_warnings INTERFACE -Wconversion -Wsign-conversion)
  if(DWW_WARNINGS_AS_ERRORS)
    target_compile_options(dww_warnings INTERFACE -Werror)
  endif()
endif()
target_link_libraries(dww_strict_warnings INTERFACE dww_warnings)

# Core: sampling model, deltas, process identity, alerts, bounded history, CSV. No UI dependency
# and no operating-system calls.
add_library(dww_core STATIC
  src/core/alerts.cpp
  src/core/collector.cpp
  src/core/csv.cpp
  src/core/format.cpp
  src/core/tracker.cpp
)
target_include_directories(dww_core PUBLIC src/core)
target_link_libraries(dww_core PRIVATE dww_strict_warnings)

# Platform adapters behind the IoCollector interface. The procfs parser is built everywhere so its
# tests run against fake /proc trees on every platform; the Windows adapter only on Windows.
add_library(dww_platform STATIC
  src/platform/platform_collector.cpp
  src/platform/procfs.cpp
  src/platform/self_usage.cpp
  src/platform/windows_collector.cpp
)
target_include_directories(dww_platform PUBLIC src/platform)
target_link_libraries(dww_platform PUBLIC dww_core PRIVATE dww_strict_warnings)
if(WIN32)
  target_link_libraries(dww_platform PRIVATE psapi)
endif()

# Demo workload: writes a controlled amount to a temporary file, then deletes it.
add_executable(dww-workload tools/demo_workload.cpp)
target_link_libraries(dww-workload PRIVATE dww_strict_warnings)

# Overhead benchmark (time per sample, CPU share, memory over a long synthetic session).
add_executable(dww-overhead tools/overhead_bench.cpp)
target_link_libraries(dww-overhead PRIVATE dww_platform dww_strict_warnings)

if(DWW_BUILD_APP)
  find_package(Qt6 6.2 REQUIRED COMPONENTS Widgets)

  # User interface: presents what the core computes. Built as a library so the UI tests and the
  # screenshot tool use exactly the same windows as the application.
  add_library(dww_ui STATIC
    src/app/chart_widget.cpp
    src/app/chart_widget.hpp
    src/app/main_window.cpp
    src/app/main_window.hpp
    src/app/process_table_model.cpp
    src/app/process_table_model.hpp
  )
  set_target_properties(dww_ui PROPERTIES AUTOMOC ON)
  target_include_directories(dww_ui PUBLIC src/app)
  target_link_libraries(dww_ui PUBLIC dww_platform Qt6::Widgets PRIVATE dww_warnings)
  # The one place the version is set: project() above.
  target_compile_definitions(dww_ui PUBLIC DWW_VERSION="${PROJECT_VERSION}")

  add_executable(disk-write-watch WIN32 MACOSX_BUNDLE src/app/main.cpp)
  target_link_libraries(disk-write-watch PRIVATE dww_ui dww_warnings)

  # Renders real screenshots of the running application while the demo workload writes.
  add_executable(dww-screenshots tools/screenshots.cpp)
  target_link_libraries(dww-screenshots PRIVATE dww_ui dww_warnings)

  include(GNUInstallDirs)
  install(TARGETS disk-write-watch dww-workload
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    BUNDLE DESTINATION .)
endif()

if(DWW_BUILD_TESTS)
  enable_testing()

  add_executable(dww_core_tests tests/core_tests.cpp)
  target_include_directories(dww_core_tests PRIVATE tests)
  target_link_libraries(dww_core_tests PRIVATE dww_core dww_warnings)
  add_test(NAME core COMMAND dww_core_tests)

  add_executable(dww_platform_tests tests/platform_tests.cpp)
  target_include_directories(dww_platform_tests PRIVATE tests)
  target_link_libraries(dww_platform_tests PRIVATE dww_platform dww_warnings)
  add_test(NAME platform COMMAND dww_platform_tests)

  add_executable(dww_acceptance tests/acceptance_test.cpp)
  target_link_libraries(dww_acceptance PRIVATE dww_platform dww_warnings)
  # The workload file goes into the build tree, which is disk-backed on CI (not tmpfs), so Linux
  # attributes storage-layer writes to it.
  add_test(NAME acceptance_demo_workload
    COMMAND dww_acceptance $<TARGET_FILE:dww-workload> ${CMAKE_BINARY_DIR}/acceptance-work)
  set_tests_properties(acceptance_demo_workload PROPERTIES TIMEOUT 120)

  add_test(NAME overhead COMMAND dww-overhead --samples 20 --interval-ms 100 --processes 300 --history 600)

  if(DWW_BUILD_APP)
    add_executable(dww_ui_tests tests/ui_tests.cpp)
    target_include_directories(dww_ui_tests PRIVATE tests)
    target_link_libraries(dww_ui_tests PRIVATE dww_ui dww_warnings)
    add_test(NAME ui COMMAND dww_ui_tests)
    set_tests_properties(ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    if(WIN32)
      # Let the tests find the Qt DLLs without deploying them next to the executables.
      set_tests_properties(ui PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    endif()
  endif()
endif()
