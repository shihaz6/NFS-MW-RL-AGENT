# nfsrl plugin: 32-bit ASI for NFS Most Wanted v1.3 (speed.exe) + offline tests.
#
# Build (see build.ps1, which does exactly this):
#   $env:PATH = "C:\mw\x32\mingw32\bin;$env:PATH"      # i686 MinGW g++, cmake, ninja
#   cmake -S plugin -B plugin\build -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build plugin\build
#   ctest --test-dir plugin\build --output-on-failure
# Outputs (not committed): build\nfsrl.asi, build\nfsrl_wronghash.asi (self-test
# build that must always refuse), test executables.
# Install: copy build\nfsrl.asi to game\scripts\ (Ultimate ASI Loader loads it).
cmake_minimum_required(VERSION 3.20)
project(nfsrl CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "nfsrl must be built 32-bit (speed.exe is i386). Use C:/mw/x32/mingw32/bin.")
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra)
add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
# Self-contained binaries: no libgcc/libstdc++/winpthread DLLs next to the game.
add_link_options(-static -static-libgcc -static-libstdc++)

add_library(nfsrl_core STATIC
  src/protocol.cpp src/mem.cpp src/log.cpp src/game_state.cpp src/server.cpp
  src/hook.cpp src/version_check.cpp src/controls.cpp src/input_hook.cpp src/plugin.cpp)
target_link_libraries(nfsrl_core PUBLIC ws2_32)

function(nfsrl_asi name)
  add_library(${name} SHARED src/dllmain.cpp)
  target_link_libraries(${name} PRIVATE nfsrl_core)
  set_target_properties(${name} PROPERTIES PREFIX "" SUFFIX ".asi")
  # An ASI needs no exports; also keeps the asm stub symbols private.
  target_link_options(${name} PRIVATE -s -Wl,--exclude-all-symbols)
endfunction()
nfsrl_asi(nfsrl)
nfsrl_asi(nfsrl_wronghash)
target_compile_definitions(nfsrl_wronghash PRIVATE NFSRL_FORCE_WRONG_HASH)

enable_testing()
foreach(t protocol_test game_state_test server_test hook_test version_test plugin_e2e_test controls_test input_hook_test)
  add_executable(${t} tests/${t}.cpp)
  target_link_libraries(${t} PRIVATE nfsrl_core)
  if(NOT t STREQUAL "version_test")
    add_test(NAME ${t} COMMAND ${t})
  endif()
endforeach()
# version_test also hashes the real game\speed.exe when it is present.
set(NFSRL_SPEED_EXE "${CMAKE_CURRENT_SOURCE_DIR}/../game/speed.exe")
if(EXISTS "${NFSRL_SPEED_EXE}")
  add_test(NAME version_test COMMAND version_test "${NFSRL_SPEED_EXE}")
else()
  add_test(NAME version_test COMMAND version_test)
endif()

add_executable(load_host tests/load_host.cpp)
target_link_libraries(load_host PRIVATE ws2_32)
add_test(NAME load_host_nfsrl COMMAND load_host $<TARGET_FILE:nfsrl>)
add_test(NAME load_host_wronghash COMMAND load_host $<TARGET_FILE:nfsrl_wronghash>)
set_tests_properties(load_host_nfsrl load_host_wronghash PROPERTIES RUN_SERIAL TRUE)
