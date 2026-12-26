# RoboCup_HSL_GameController plugin: the official GameController, its C API built with cargo from the
# external/GameController submodule of the framework.
set(GC_ROOT "${CMAKE_SOURCE_DIR}/../GameController")
if(APPLE)
  set(GC_API_LIBRARY "${GC_ROOT}/target/release/libgame_controller_api.dylib")
else()
  set(GC_API_LIBRARY "${GC_ROOT}/target/release/libgame_controller_api.so")
endif()

find_program(CARGO_EXECUTABLE cargo REQUIRED)
file(GLOB_RECURSE GC_API_SOURCES CONFIGURE_DEPENDS
  "${GC_ROOT}/game_controller_api/src/*.rs"
  "${GC_ROOT}/game_controller_core/src/*.rs"
  "${GC_ROOT}/game_controller_msgs/src/*.rs"
  "${GC_ROOT}/game_controller_autoreferee/src/*.rs"
)
add_custom_command(
  OUTPUT "${GC_API_LIBRARY}"
  COMMAND ${CARGO_EXECUTABLE} build --release --package game_controller_api
  WORKING_DIRECTORY "${GC_ROOT}"
  DEPENDS ${GC_API_SOURCES}
  COMMENT "Building GameController C API"
  VERBATIM
)
add_custom_target(game_controller_api_build DEPENDS "${GC_API_LIBRARY}")
# cargo generates the C header into game_controller_api/headers (build.rs) when it first builds, but CMake
# checks that the include directories of the imported target exist already: create it on a fresh checkout.
file(MAKE_DIRECTORY "${GC_ROOT}/game_controller_api/headers")

add_library(game_controller_api SHARED IMPORTED GLOBAL)
set_target_properties(game_controller_api PROPERTIES
  IMPORTED_LOCATION "${GC_API_LIBRARY}"
  INTERFACE_INCLUDE_DIRECTORIES "${GC_ROOT}/game_controller_api/headers;${GC_ROOT}/game_controller_msgs/headers"
)
add_dependencies(game_controller_api game_controller_api_build)
add_compile_definitions(GC_CONFIG_DIR="${GC_ROOT}/config")
list(APPEND CIRCUS_PLUGIN_LIBS game_controller_api)
