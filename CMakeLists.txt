cmake_minimum_required(VERSION 3.25)
project(VanillaPlusControls VERSION 2.3.6.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

set(VPC_COMMONLIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/extern/CommonLibSSE-NG" CACHE PATH "CommonLibSSE-NG checkout")

if(MSVC)
  file(TO_NATIVE_PATH "${VPC_COMMONLIB_DIR}" VPC_CLIB_NATIVE)
  file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}" VPC_SRC_NATIVE)
  add_compile_options(
    "/d1trimfile:${VPC_CLIB_NATIVE}\\"
    "/d1trimfile:${VPC_COMMONLIB_DIR}/"
    "/d1trimfile:${VPC_SRC_NATIVE}\\"
    "/d1trimfile:${CMAKE_CURRENT_SOURCE_DIR}/"
  )
endif()

  set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
  set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
  set(ENABLE_SKYRIM_VR ON CACHE BOOL "" FORCE)
  set(COMMONLIB_ENABLE_IPO OFF CACHE BOOL "" FORCE)
  set(SKSE_SUPPORT_PATCH_SAFETY OFF CACHE BOOL "" FORCE)
  add_subdirectory("${VPC_COMMONLIB_DIR}" CommonLib EXCLUDE_FROM_ALL)

set(SOURCES
    src/main.cpp
    src/frame_cost.cpp
    src/inject/hkx_packfile.cpp
    src/inject/graph_graft.cpp
    src/inject/behavior_inject.cpp
    src/inject/beast_graft.cpp
    src/config.cpp
    src/custom_keys.cpp
    src/settings_menu.cpp
    src/havok_clip_replacer.cpp
    src/havok_ctx_call.cpp
    src/havok_pose_engine.cpp
    src/movement_sprint_jump.cpp
    src/tdm_builtin.cpp
    src/dodge_sneak.cpp
    src/player_step.cpp
    src/afterimage.cpp
    src/landing_trace.cpp
    src/blocking_combat.cpp
    src/dual_mounted.cpp
    src/water_swimming.cpp
    src/bow_graph_patch.cpp
    src/beast_first_person.cpp
    src/equip_trace.cpp
    src/beast_hands.cpp
    src/hold_gate.cpp
    src/air_jump.cpp
    src/plain_jumps.cpp
    src/sneak_roll.cpp
    src/staff_clear.cpp
    src/grip.cpp
    src/beast_combat.cpp
    src/attack_compat.cpp
    src/beast_attack.cpp
    src/beast_moves.cpp
    src/hold_clip.cpp
    src/mounted_left_swing.cpp
    src/pack_order.cpp
    src/beast_jump.cpp
    src/beast_arms.cpp
    src/mounted_first_person.cpp
    src/mounted_block.cpp
    src/mounted_casting.cpp
    src/mounted_hood_palette.cpp
)

add_library(${PROJECT_NAME} SHARED ${SOURCES})

target_precompile_headers(${PROJECT_NAME} PRIVATE src/pch.h)
target_include_directories(${PROJECT_NAME} PRIVATE src)

target_link_libraries(${PROJECT_NAME} PRIVATE
    CommonLibSSE::CommonLibSSE
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
)

if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        /W4
        /EHsc
        /permissive-
        /Zc:preprocessor
        /Zc:__cplusplus
        /utf-8
        /wd4100
        /wd4201
    )
    target_link_options(${PROJECT_NAME} PRIVATE "/PDBALTPATH:${PROJECT_NAME}.pdb")
endif()
