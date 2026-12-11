cmake_minimum_required(VERSION 3.21)

set(CMAKE_OSX_DEPLOYMENT_TARGET 11.0 CACHE STRING "Minimum macOS version")
project(wavelength-retro VERSION 0.1.2 LANGUAGES C CXX)
if (APPLE)
  enable_language(OBJC OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(WR_PLUGIN_NAME "Wavelength Retro")
set(WR_PLUGIN_ID "run.wavelength.retro")

include(FetchContent)
# choc (ISC): the embedded WebView the editor runs in, plus JSON for presets
FetchContent_Declare(choc
  GIT_REPOSITORY https://github.com/Tracktion/choc.git
  GIT_TAG 9606a6615b592605993d92733cdfd6ca6ecbd825
  SOURCE_SUBDIR wr-no-build)
FetchContent_MakeAvailable(choc)

# Windows builds are cross-compiled with llvm-mingw (scripts/build-release.sh): link the C++
# runtime in, name the modules without mingw's "lib" prefix, and give the VST3 SDK the <exception>
# include its threadchecker_win32.cpp leaves out (MSVC pulls it in through other headers).
if (MINGW)
  add_link_options(-static)
  set(CMAKE_SHARED_LIBRARY_PREFIX "")
  set(CMAKE_SHARED_MODULE_PREFIX "")
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-include$<SEMICOLON>exception>)
endif()

set(WR_WARNINGS -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare)

# The browser build (emcmake cmake -S . -B build-web): the engine as WebAssembly plus the demo page
# around the editor, and no plugin formats. See web/readme.md.
if (EMSCRIPTEN)
  add_compile_options(-fwasm-exceptions)
  add_link_options(-fwasm-exceptions)
endif()

# DSP, parameters and presets: no plugin API, so tools, tests and the browser build use it directly.
add_library(wr_core STATIC
  src/params.cpp
  src/engine.cpp
  src/voice.cpp
  src/presets.cpp
  src/factory_presets.cpp)
target_include_directories(wr_core PUBLIC src)
target_include_directories(wr_core SYSTEM PUBLIC ${choc_SOURCE_DIR})
target_compile_options(wr_core PRIVATE ${WR_WARNINGS})
target_compile_definitions(wr_core PUBLIC WR_VERSION="${PROJECT_VERSION}")

if (EMSCRIPTEN)
  include(cmake/web.cmake)
  return()
endif()

# CLAP: the plugin ABI (header-only, MIT)
FetchContent_Declare(clap
  GIT_REPOSITORY https://github.com/free-audio/clap.git
  GIT_TAG 1.2.10
  GIT_SHALLOW TRUE)
# VST3 SDK (MIT since 3.8): the tag clap-wrapper v0.16 is built against; only what clap-wrapper
# compiles, so no SDK targets of its own
FetchContent_Declare(vst3sdk
  GIT_REPOSITORY https://github.com/steinbergmedia/vst3sdk.git
  GIT_TAG v3.8.0_build_66
  GIT_SHALLOW TRUE
  GIT_SUBMODULES base pluginterfaces public.sdk
  SOURCE_SUBDIR wr-no-build)
# clap-wrapper (MIT): turns the CLAP into VST3, AUv2 and a standalone app
FetchContent_Declare(clap_wrapper
  GIT_REPOSITORY https://github.com/free-audio/clap-wrapper.git
  GIT_TAG v0.16.0
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR wr-no-build)
FetchContent_MakeAvailable(clap vst3sdk clap_wrapper)

set(VST3_SDK_ROOT ${vst3sdk_SOURCE_DIR} CACHE PATH "" FORCE)
# The standalone app's audio (RtAudio) on macOS is Core Audio only: Homebrew's PulseAudio or JACK would
# otherwise be picked up and linked in, and the app wouldn't run on Macs without them.
if (APPLE)
  set(RTAUDIO_API_PULSE OFF CACHE BOOL "" FORCE)
  set(RTAUDIO_API_JACK OFF CACHE BOOL "" FORCE)
endif()
set(CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES TRUE CACHE BOOL "" FORCE)
add_subdirectory(${clap_wrapper_SOURCE_DIR} ${CMAKE_BINARY_DIR}/clap-wrapper EXCLUDE_FROM_ALL)

# The editor's HTML is compiled into the binary.
set(WR_UI_SOURCE ${CMAKE_SOURCE_DIR}/ui/index.html)
set(WR_UI_GENERATED ${CMAKE_BINARY_DIR}/generated/ui_resources.cpp)
add_custom_command(
  OUTPUT ${WR_UI_GENERATED}
  COMMAND ${CMAKE_COMMAND} -DINPUT=${WR_UI_SOURCE} -DOUTPUT=${WR_UI_GENERATED} -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
  DEPENDS ${WR_UI_SOURCE} ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
  COMMENT "Embedding the editor UI")

# The CLAP itself, as a static library clap-wrapper links into every format.
add_library(wr_impl STATIC
  src/plugin.cpp
  src/gui/editor.cpp
  ${WR_UI_GENERATED})
target_link_libraries(wr_impl PUBLIC wr_core clap clap-wrapper-extensions)
target_compile_options(wr_impl PRIVATE ${WR_WARNINGS})
target_compile_definitions(wr_impl PUBLIC WR_PLUGIN_ID="${WR_PLUGIN_ID}" WR_PLUGIN_NAME="${WR_PLUGIN_NAME}")
if (APPLE)
  target_link_libraries(wr_impl PUBLIC "-framework WebKit" "-framework Cocoa" "-framework Foundation")
elseif (UNIX)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(WEBKIT REQUIRED IMPORTED_TARGET gtk+-3.0 webkit2gtk-4.1)
  target_link_libraries(wr_impl PUBLIC PkgConfig::WEBKIT)
endif()

# The standalone app: clap-wrapper's Windows host needs MSVC (WIL), so mingw builds go without it.
if (MINGW)
  set(WR_STANDALONE "")
else()
  set(WR_STANDALONE STANDALONE_CONFIGURATIONS standalone "${WR_PLUGIN_NAME}" "${WR_PLUGIN_ID}")
endif()

make_clapfirst_plugins(
  TARGET_NAME wavelength-retro
  IMPL_TARGET wr_impl
  OUTPUT_NAME "${WR_PLUGIN_NAME}"
  ENTRY_SOURCE src/entry.cpp
  BUNDLE_IDENTIFIER "${WR_PLUGIN_ID}"
  BUNDLE_VERSION ${PROJECT_VERSION}
  COPY_AFTER_BUILD FALSE
  PLUGIN_FORMATS CLAP VST3 AUV2
  ASSET_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/plugins
  AUV2_MANUFACTURER_NAME "Wavelength"
  AUV2_MANUFACTURER_CODE "Wvln"
  AUV2_SUBTYPE_CODE "WvRt"
  AUV2_INSTRUMENT_TYPE "aumu"
  ${WR_STANDALONE})

# clap-wrapper copies the AU's real Info.plist (with its AudioComponents entry) into the bundle only
# when the AU relinks, but every CMake configure rewrites the bundle's plist with a plain default. Copy
# it on every build so a reconfigure can't leave an AU that macOS doesn't see.
if (APPLE)
  add_custom_target(wr_auv2_plist ALL
    COMMAND ${CMAKE_COMMAND} -E copy
      ${CMAKE_BINARY_DIR}/wavelength-retro_auv2-build-helper-output/auv2_Info.plist
      "$<TARGET_BUNDLE_CONTENT_DIR:wavelength-retro_auv2>/Info.plist"
    DEPENDS wavelength-retro_auv2
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/assets/icon.icns
      "$<TARGET_BUNDLE_CONTENT_DIR:wavelength-retro_auv2>/Resources/Icon.icns"
    COMMAND plutil -replace CFBundleIconFile -string Icon "$<TARGET_BUNDLE_CONTENT_DIR:wavelength-retro_auv2>/Info.plist"
    COMMENT "Refreshing the AU's Info.plist and icon")
  # clap-wrapper names the standalone app "<name>.standalone", which isn't a valid bundle identifier
  add_custom_command(TARGET wavelength-retro_standalone POST_BUILD
    COMMAND plutil -replace CFBundleIdentifier -string "${WR_PLUGIN_ID}.standalone"
      "$<TARGET_BUNDLE_CONTENT_DIR:wavelength-retro_standalone>/Info.plist")
  include(cmake/icon.cmake)
  foreach(format clap vst3 standalone)
    add_bundle_icon(wavelength-retro_${format} ${CMAKE_SOURCE_DIR}/assets/icon.icns)
  endforeach()
endif()

# Tools: offline renderer (drives the CLAP in-process) and the parameter table as JSON.
add_executable(wr-render tools/render.cpp)
target_link_libraries(wr-render PRIVATE wr_impl)
target_compile_options(wr-render PRIVATE ${WR_WARNINGS})

add_executable(wr-params tools/params_json.cpp)
target_link_libraries(wr-params PRIVATE wr_core)

# Tests
add_executable(wr-test-state tests/state_roundtrip.cpp)
target_link_libraries(wr-test-state PRIVATE wr_impl)

add_executable(wr-test-editor tests/editor_json.cpp)
target_link_libraries(wr-test-editor PRIVATE wr_impl)

add_executable(wr-test-arp tests/arp_order.cpp)
target_link_libraries(wr-test-arp PRIVATE wr_core)
target_compile_options(wr-test-arp PRIVATE ${WR_WARNINGS})

add_executable(wr-test-text tests/text_roundtrip.cpp)
target_link_libraries(wr-test-text PRIVATE wr_core)

add_executable(wr-test-chorus tests/chorus_ensemble.cpp)
target_include_directories(wr-test-chorus PRIVATE src)

add_executable(wr-test-chips tests/chips.cpp)
target_link_libraries(wr-test-chips PRIVATE wr_core)
target_compile_options(wr-test-chips PRIVATE ${WR_WARNINGS})
