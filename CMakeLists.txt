cmake_minimum_required(VERSION 3.21)

project(QNXSignalLab
    VERSION 2.0.0
    DESCRIPTION "Design, deploy and monitor predictive-maintenance pipelines on QNX"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The Qt desktop app only exists on the host. The QNX build is headless.
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    set(_signallab_desktop_default OFF)
else()
    set(_signallab_desktop_default ON)
endif()
option(SIGNALLAB_BUILD_DESKTOP "Build the Qt desktop application" ${_signallab_desktop_default})
option(SIGNALLAB_BUILD_TESTS "Build unit tests" ON)

# Common warning / floating-point settings, applied per target.
add_library(signallab_options INTERFACE)
if(MSVC)
    # /fp:precise is MSVC's default; stated explicitly because parity depends on it.
    target_compile_options(signallab_options INTERFACE /W4 /permissive- /utf-8 /fp:precise)
else()
    target_compile_options(signallab_options INTERFACE -Wall -Wextra -Wpedantic)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    # Strict -std=c++17 hides POSIX/QNX declarations (isatty, timers, pulses) unless the
    # QNX feature macro is set.
    target_compile_definitions(signallab_options INTERFACE _QNX_SOURCE)
endif()

# --- Vendored header-only libraries (see third_party/README.md) ---
# SYSTEM includes keep their warnings out of our /W4 and -Wall builds.
add_library(tp_pocketfft INTERFACE)
target_include_directories(tp_pocketfft SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pocketfft)
# Single-threaded FFT: no hidden worker threads in the measured region.
target_compile_definitions(tp_pocketfft INTERFACE POCKETFFT_NO_MULTITHREADING)

add_library(tp_json INTERFACE)
target_include_directories(tp_json SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann_json)

add_library(tp_doctest INTERFACE)
target_include_directories(tp_doctest SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/doctest)
# QNX uses libc++ (inline namespace std::__2); doctest's own forward declarations of
# std::ostream clash with it, so let doctest include the real standard headers.
target_compile_definitions(tp_doctest INTERFACE DOCTEST_CONFIG_USE_STD_HEADERS)

# --- Qt-independent core (shared by host and QNX runners) ---
configure_file(src/core/build_config.hpp.in
               ${CMAKE_CURRENT_BINARY_DIR}/generated/signallab/build_config.hpp @ONLY)

add_library(signallab_core STATIC
    src/core/build_info.cpp
    src/core/log.cpp
    src/dsp/dsp.cpp
    src/dsp/filters.cpp
    src/dsp/fft.cpp
    src/dsp/linalg.cpp
    src/sdk/sdk.cpp
    src/engine/engine.cpp
    src/blocks/builtin.cpp
    src/blocks/sources.cpp
    src/blocks/filters.cpp
    src/blocks/analysis.cpp
    src/blocks/features.cpp
    src/blocks/formula.cpp
    src/blocks/detect.cpp
    src/blocks/outputs.cpp
    src/blocks/prognosis.cpp
    src/blocks/hardware.cpp
    src/blocks/network.cpp
    src/blocks/rotating.cpp
    src/blocks/ml.cpp
    src/ml/model.cpp
    src/ml/onnx.cpp
    src/ml/onnx_proto.cpp
    src/ml/onnx_ops.cpp
    src/ml/onnx_ml.cpp
    src/plant/fan_model.cpp
    src/plant/virtual_board.cpp
    src/io/backend.cpp
    src/io/vboard_backend.cpp)
target_include_directories(signallab_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_BINARY_DIR}/generated)
# nlohmann/json appears in public SDK headers.
target_link_libraries(signallab_core PUBLIC tp_json PRIVATE signallab_options tp_pocketfft)
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    target_link_libraries(signallab_core PUBLIC slog2 socket)  # system log (slog2info); source.udp
elseif(WIN32)
    target_link_libraries(signallab_core PUBLIC ws2_32)  # source.udp
endif()

# --- Headless runtime (Windows and QNX) ---
# QNX has threads in libc; -pthread is only needed elsewhere.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "QNX")
    find_package(Threads REQUIRED)
    set(SIGNALLAB_THREADS Threads::Threads)
endif()
add_executable(signallab-runtime apps/runtime/main.cpp apps/runtime/live.cpp apps/runtime/net.cpp apps/runtime/device.cpp apps/runtime/paths.cpp)
target_link_libraries(signallab-runtime PRIVATE signallab_core signallab_options ${SIGNALLAB_THREADS})
if(WIN32)
    target_link_libraries(signallab-runtime PRIVATE ws2_32)
elseif(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    target_link_libraries(signallab-runtime PRIVATE socket)
endif()

# --- Load generator for priority experiments (Windows and QNX) ---
add_executable(signallab-load apps/load/main.cpp)
target_link_libraries(signallab-load PRIVATE signallab_options ${SIGNALLAB_THREADS})

# --- Block benchmark for the algorithm analysis (Windows and QNX; not packaged) ---
add_executable(signallab-bench tests/bench/bench_blocks.cpp)
target_link_libraries(signallab-bench PRIVATE signallab_core signallab_options tp_json tp_pocketfft)

# --- QNX-only programs ---
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    # Client of the runtime's /dev/signallab (devctl)
    add_executable(signallab-ctl apps/ctl/main.cpp)
    target_include_directories(signallab-ctl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(signallab-ctl PRIVATE signallab_options)
    # Simulated Raspberry Pi + fan as a resource manager (/dev/gpio, /dev/vboard).
    add_executable(signallab-vboard apps/vboard/main.cpp)
    target_link_libraries(signallab-vboard PRIVATE signallab_core signallab_options)
endif()

# --- SignalLab Studio (Qt, host only) ---
if(SIGNALLAB_BUILD_DESKTOP)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network Concurrent Svg)
    qt_add_executable(signallab-studio
        apps/studio/main.cpp
        apps/studio/mainwindow.cpp apps/studio/mainwindow.h
        apps/studio/theme.cpp apps/studio/theme.h
        apps/studio/project.cpp apps/studio/project.h
        apps/studio/plotwidget.cpp apps/studio/plotwidget.h
        apps/studio/pinheader.cpp apps/studio/pinheader.h
        apps/studio/paramform.cpp apps/studio/paramform.h
        apps/studio/workspacepage.cpp apps/studio/workspacepage.h
        apps/studio/pipelinepage.cpp apps/studio/pipelinepage.h
        apps/studio/targetlink.cpp apps/studio/targetlink.h
        apps/studio/targetpage.cpp apps/studio/targetpage.h
        apps/studio/targetwizard.cpp apps/studio/targetwizard.h
        apps/studio/livepage.cpp apps/studio/livepage.h
        apps/studio/datafeed.cpp apps/studio/datafeed.h
        apps/studio/analysis.cpp apps/studio/analysis.h
        apps/studio/filterpage.cpp apps/studio/filterpage.h
        apps/studio/pinspage.cpp apps/studio/pinspage.h
        apps/studio/comparepage.cpp apps/studio/comparepage.h
        apps/studio/qnxpage.cpp apps/studio/qnxpage.h
        apps/studio/kevtrace.cpp apps/studio/kevtrace.h
        apps/studio/accessibility.cpp apps/studio/accessibility.h
        apps/studio/traceview.cpp apps/studio/traceview.h
        apps/studio/flowview.cpp apps/studio/flowview.h
        apps/studio/startpage.cpp apps/studio/startpage.h
        apps/studio/shell.cpp apps/studio/shell.h
        apps/studio/icons.cpp apps/studio/icons.h
        apps/studio/widgets.cpp apps/studio/widgets.h
        apps/studio/console.cpp apps/studio/console.h
        apps/studio/applog.cpp apps/studio/applog.h
        apps/studio/preferences.cpp apps/studio/preferences.h
        apps/studio/importer.cpp apps/studio/importer.h
        apps/studio/batch.cpp apps/studio/batch.h
        apps/studio/report.cpp apps/studio/report.h
        apps/studio/projectbrowser.cpp apps/studio/projectbrowser.h
        apps/studio/pythonblocks.cpp apps/studio/pythonblocks.h
        apps/studio/pythoneditor.cpp apps/studio/pythoneditor.h
        apps/studio/learner.cpp apps/studio/learner.h
        apps/studio/learnerpage.cpp apps/studio/learnerpage.h
        apps/studio/tutorial.cpp apps/studio/tutorial.h
        apps/studio/linkview.cpp apps/studio/linkview.h
        apps/studio/spectrogram.cpp apps/studio/spectrogram.h
        apps/studio/demo.cpp apps/studio/demo.h
        apps/studio/selftest.cpp apps/studio/selftest.h
        apps/studio/story.cpp apps/studio/story.h
        apps/studio/ui.h
        apps/studio/studio.qrc
        apps/studio/studio.rc)
    target_link_libraries(signallab-studio PRIVATE signallab_core signallab_options
        Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Svg)
    if(WIN32)
        target_link_libraries(signallab-studio PRIVATE Dbghelp)  # crash minidumps (applog.cpp)
    endif()
    # AUTOMOC only on the Qt target; the core and runtime stay Qt-free.
    set_target_properties(signallab-studio PROPERTIES WIN32_EXECUTABLE ON AUTOMOC ON AUTORCC ON)
endif()

# --- Windows: UTF-8 code page and long paths for every program (docs/ENVIRONMENT.md) ---
# Files are opened with narrow (UTF-8) paths; the manifest makes Windows read them, and the
# command-line arguments, as UTF-8, so paths with letters such as ç ğ ı ö ş ü work.
if(WIN32 AND MSVC)
    foreach(t signallab-runtime signallab-load signallab-bench)
        target_sources(${t} PRIVATE cmake/windows-utf8.manifest)
    endforeach()
    if(SIGNALLAB_BUILD_DESKTOP)
        target_sources(signallab-studio PRIVATE cmake/windows-utf8.manifest)
    endif()
endif()

# --- Tests ---
if(SIGNALLAB_BUILD_TESTS)
    enable_testing()
    add_executable(signallab_tests
        tests/unit/test_main.cpp
        tests/unit/test_build_info.cpp
        tests/unit/test_dsp.cpp
        tests/unit/test_sdk_engine.cpp
        tests/unit/test_blocks.cpp
        tests/unit/test_plant_io.cpp
        tests/unit/test_predictive.cpp
        tests/unit/test_ml.cpp
        tests/unit/test_onnx.cpp
        tests/unit/test_fuzz.cpp
        tests/unit/test_alloc.cpp
        tests/unit/test_network.cpp
        tests/unit/test_rotating.cpp
        tests/parity/test_dsp_parity.cpp
        tests/parity/test_filter_parity.cpp)
    target_link_libraries(signallab_tests PRIVATE signallab_core signallab_options tp_doctest tp_json ${SIGNALLAB_THREADS})
    target_compile_definitions(signallab_tests PRIVATE
        SIGNALLAB_DEFAULT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
        SIGNALLAB_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/test_tmp"
        $<$<CXX_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/test_tmp)
    add_test(NAME unit_and_parity COMMAND signallab_tests)
    add_test(NAME runtime_info COMMAND signallab-runtime info)
    if(SIGNALLAB_BUILD_DESKTOP)
        add_test(NAME studio_smoke COMMAND signallab-studio --smoke)
        set_tests_properties(studio_smoke PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        add_test(NAME studio_selftest COMMAND signallab-studio --selftest)
        set_tests_properties(studio_selftest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 900)
    endif()
    add_test(NAME runtime_example
        COMMAND signallab-runtime run ${CMAKE_CURRENT_SOURCE_DIR}/examples/fan_basic.slpipe.json
                --out ${CMAKE_CURRENT_BINARY_DIR}/example_run)
endif()
