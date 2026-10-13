# The browser build: wr.wasm (the engine, parameters and presets behind a small C API, web/wr_web.cpp)
# and the demo folder around it (web/*, plus the editor page from ui/index.html).
add_executable(wr-web web/wr_web.cpp)
target_link_libraries(wr-web PRIVATE wr_core)
target_compile_options(wr-web PRIVATE ${WR_WARNINGS})
set_target_properties(wr-web PROPERTIES OUTPUT_NAME wr SUFFIX .wasm)
# Standalone WebAssembly: no Emscripten JavaScript, only WASI imports, which the page stubs out.
target_link_options(wr-web PRIVATE -sSTANDALONE_WASM --no-entry -sALLOW_MEMORY_GROWTH -sINITIAL_MEMORY=8MB)

set(WR_DEMO_DIR ${CMAKE_BINARY_DIR}/demo)
set(WR_DEMO_INPUTS
  ${CMAKE_SOURCE_DIR}/ui/index.html
  ${CMAKE_SOURCE_DIR}/web/shell.html
  ${CMAKE_SOURCE_DIR}/web/host.js
  ${CMAKE_SOURCE_DIR}/web/worklet.js
  ${CMAKE_SOURCE_DIR}/web/editor-shim.js
  ${CMAKE_SOURCE_DIR}/cmake/web-demo.cmake)
add_custom_command(
  OUTPUT ${WR_DEMO_DIR}/index.html
  COMMAND ${CMAKE_COMMAND} -DSOURCE=${CMAKE_SOURCE_DIR} -DWASM=$<TARGET_FILE:wr-web> -DOUT=${WR_DEMO_DIR}
          -DVERSION=${PROJECT_VERSION} -P ${CMAKE_SOURCE_DIR}/cmake/web-demo.cmake
  DEPENDS wr-web ${WR_DEMO_INPUTS}
  COMMENT "Assembling the browser demo")
add_custom_target(wr-demo ALL DEPENDS ${WR_DEMO_DIR}/index.html)
