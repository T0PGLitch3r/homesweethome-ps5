# Home Sweet Home for PS5.
#   cmake -S . -B build/ps5 -DSHVI_PS5=<scripthook-vi-ps5 checkout, branch release/v15.5> \
#         -DCMAKE_TOOLCHAIN_FILE=<that checkout>/sdk/cmake/toolchains/ps5.cmake -DCMAKE_BUILD_TYPE=Release
#   cmake --build build/ps5            -> homesweethome.elf
# Without the toolchain file it builds the host tests instead (ctest).
cmake_minimum_required(VERSION 3.24)
project(homesweethome_ps5 LANGUAGES C CXX)
set(SHVI_PS5 "" CACHE PATH "scripthook-vi-ps5 checkout with vendor/scripthook-vi in place")
if(NOT EXISTS "${SHVI_PS5}/sdk/cmake/ShviModPs5.cmake")
  message(FATAL_ERROR "Set -DSHVI_PS5=<path to scripthook-vi-ps5>")
endif()
include(${SHVI_PS5}/sdk/cmake/ShviModPs5.cmake)

if(SHVI_PLATFORM STREQUAL "ps5")
  shvi_add_mod(homesweethome SOURCES src/main.cpp INCLUDES src)
  target_compile_options(homesweethome PRIVATE -Wall -Wextra)
  # hsh_finder.elf: a payload of its own, sent like the loader. Reads the game, writes a report (finder/).
  set(P ${SHVI_PS5_PAYLOAD_DIR})
  add_executable(hsh_finder finder/main_ps5.c finder/find_estate.c ${P}/proc.c ${P}/proc_select.c ${P}/target.c ${P}/profile.c
    ${P}/notify.c ${P}/klogfile.c ${P}/scan.c ${P}/resolve.c ${SHVI_PS5_RUNTIME_DIR}/native_call.c)
  set_target_properties(hsh_finder PROPERTIES SUFFIX ".elf" C_STANDARD 11)
  target_include_directories(hsh_finder PRIVATE finder ${P} ${SHVI_PS5_RUNTIME_DIR})
  target_compile_options(hsh_finder PRIVATE -Wall -Wextra -O2 -include ${P}/klogfile.h)
else()
  enable_testing()
  shvi_engine_library()
  find_package(Threads REQUIRED)
  # The house logic against a fake game.
  add_executable(house_test tests/house_test.cpp ${SHVI_PS5_RUNTIME_DIR}/natives_ps5.cpp)
  _shvi_target_defaults(house_test)
  target_include_directories(house_test PRIVATE src ${SHVI_PS5_RUNTIME_DIR})
  target_compile_options(house_test PRIVATE -Wall -Wextra -g -fsanitize=address,undefined)
  target_link_options(house_test PRIVATE -fsanitize=address,undefined)
  target_compile_definitions(house_test PRIVATE "HSH_PC_PRESET=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/HomeSweetHome.early.ini\"")
  target_link_libraries(house_test PRIVATE shvi_engine Threads::Threads)
  add_test(NAME house COMMAND house_test)
  # The whole mod inside the real PS5 runtime, on fake native handlers.
  set(runtime ${SHVI_PS5_RUNTIME_SOURCES})
  list(FILTER runtime EXCLUDE REGEX "runtime_main")
  add_executable(ingame_test tests/ingame_test.cpp src/main.cpp ${SHVI_ENGINE_SOURCES} ${runtime})
  _shvi_target_defaults(ingame_test)
  target_include_directories(ingame_test PRIVATE src ${SHVI_PS5_RUNTIME_DIR})
  target_compile_definitions(ingame_test PRIVATE "HSH_DATA_DIRS=\"/nonexistent/hsh\",\"./hsh_data\"")
  target_link_libraries(ingame_test PRIVATE Threads::Threads)
  add_test(NAME ingame COMMAND ingame_test)
  add_test(NAME finder COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_finder_test.sh ${SHVI_PS5})
endif()
