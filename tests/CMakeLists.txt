cmake_minimum_required(VERSION 3.30)
project(nx3d_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
list(APPEND CMAKE_PREFIX_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../nexilis/nexilis/build")
include(../cmake/Nexilis.cmake)
find_package(Boost REQUIRED COMPONENTS json)
find_package(Bullet REQUIRED)
find_package(glm REQUIRED)
enable_testing()

add_executable(deathmatch_test deathmatch_test.cc
    ../server/gamemode/authority.cc
    ../server/gamemode/deathmatch_mode.cc
    ../server/gamemode/gungame_mode.cc
    ../server/gamemode/bomb_mode.cc
    ../server/gamemode/game_mode_registry.cc)
target_include_directories(deathmatch_test PRIVATE ..)
target_compile_definitions(deathmatch_test PRIVATE PROJECT_ROOT="${CMAKE_SOURCE_DIR}")
target_include_directories(deathmatch_test PRIVATE ${BULLET_INCLUDE_DIRS})
target_link_libraries(deathmatch_test PRIVATE Nexilis::nexilis Boost::json ${BULLET_LIBRARIES} glm::glm)
add_test(NAME deathmatch COMMAND deathmatch_test)

add_executable(player_roster_test player_roster_test.cc
    ../server/gamemode/authority.cc
    ../server/gamemode/deathmatch_mode.cc
    ../server/gamemode/gungame_mode.cc
    ../server/gamemode/bomb_mode.cc
    ../server/gamemode/game_mode_registry.cc)
target_include_directories(player_roster_test PRIVATE .. ${BULLET_INCLUDE_DIRS})
target_compile_definitions(player_roster_test PRIVATE PROJECT_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(player_roster_test PRIVATE Nexilis::nexilis Boost::json ${BULLET_LIBRARIES} glm::glm)
add_test(NAME player_roster COMMAND player_roster_test)

add_executable(bullet_hole_test bullet_hole_test.cc)
target_include_directories(bullet_hole_test PRIVATE ..)
target_link_libraries(bullet_hole_test PRIVATE glm::glm)
add_test(NAME bullet_hole COMMAND bullet_hole_test)

add_executable(room_admission_test room_admission_test.cc)
target_include_directories(room_admission_test PRIVATE ..)
target_link_libraries(room_admission_test PRIVATE Nexilis::nexilis Boost::json)
add_test(NAME room_admission COMMAND room_admission_test)

add_executable(chat_text_test chat_text_test.cc)
target_include_directories(chat_text_test PRIVATE ..)
add_test(NAME chat_text COMMAND chat_text_test)

add_executable(bomb_mode_test bomb_mode_test.cc
    ../server/gamemode/authority.cc
    ../server/gamemode/bomb_mode.cc
    ../server/gamemode/deathmatch_mode.cc
    ../server/gamemode/gungame_mode.cc
    ../server/gamemode/game_mode_registry.cc)
target_include_directories(bomb_mode_test PRIVATE ..)
target_compile_definitions(bomb_mode_test PRIVATE PROJECT_ROOT="${CMAKE_SOURCE_DIR}")
target_include_directories(bomb_mode_test PRIVATE ${BULLET_INCLUDE_DIRS})
target_link_libraries(bomb_mode_test PRIVATE Nexilis::nexilis Boost::json ${BULLET_LIBRARIES} glm::glm)
add_test(NAME bomb_mode COMMAND bomb_mode_test)

add_executable(bomb_player_state_test bomb_player_state_test.cc)
target_include_directories(bomb_player_state_test PRIVATE ..)
add_test(NAME bomb_player_state COMMAND bomb_player_state_test)

add_executable(economy_test economy_test.cc)
target_include_directories(economy_test PRIVATE ..)
target_compile_definitions(economy_test PRIVATE PROJECT_ROOT="${CMAKE_SOURCE_DIR}")
add_test(NAME economy COMMAND economy_test)

add_executable(ammunition_test ammunition_test.cc)
target_include_directories(ammunition_test PRIVATE ..)
add_test(NAME ammunition COMMAND ammunition_test)

add_executable(crosshair_test crosshair_test.cc)
target_include_directories(crosshair_test PRIVATE ..)
add_test(NAME crosshair COMMAND crosshair_test)

add_executable(scope_mask_test scope_mask_test.cc)
target_include_directories(scope_mask_test PRIVATE ..)
add_test(NAME scope_mask COMMAND scope_mask_test)

add_executable(smoke_visibility_test smoke_visibility_test.cc)
target_include_directories(smoke_visibility_test PRIVATE .. ../spear/engine/include)
target_link_libraries(smoke_visibility_test PRIVATE glm::glm)
add_test(NAME smoke_visibility COMMAND smoke_visibility_test)

add_executable(weapon_motion_test weapon_motion_test.cc)
target_include_directories(weapon_motion_test PRIVATE ..)
target_link_libraries(weapon_motion_test PRIVATE glm::glm)
add_test(NAME weapon_motion COMMAND weapon_motion_test)

add_executable(network_motion_test network_motion_test.cc)
target_include_directories(network_motion_test PRIVATE ..)
target_link_libraries(network_motion_test PRIVATE glm::glm)
add_test(NAME network_motion COMMAND network_motion_test)

add_executable(player_hit_test player_hit_test.cc)
target_include_directories(player_hit_test PRIVATE ..)
target_link_libraries(player_hit_test PRIVATE glm::glm)
add_test(NAME player_hit COMMAND player_hit_test)

add_executable(shoot_authority_test shoot_authority_test.cc
    ../server/gamemode/authority.cc
    ../server/gamemode/deathmatch_mode.cc
    ../server/gamemode/gungame_mode.cc
    ../server/gamemode/bomb_mode.cc
    ../server/gamemode/game_mode_registry.cc)
target_include_directories(shoot_authority_test PRIVATE .. ${BULLET_INCLUDE_DIRS})
target_compile_definitions(shoot_authority_test PRIVATE PROJECT_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(shoot_authority_test PRIVATE Nexilis::nexilis Boost::json ${BULLET_LIBRARIES} glm::glm)
add_test(NAME shoot_authority COMMAND shoot_authority_test)

add_executable(network_ports_test network_ports_test.cc)
target_include_directories(network_ports_test PRIVATE ..)
target_link_libraries(network_ports_test PRIVATE Nexilis::nexilis)
add_test(NAME network_ports COMMAND network_ports_test)

add_executable(network_tls_test network_tls_test.cc)
target_include_directories(network_tls_test PRIVATE ..)
add_test(NAME network_tls COMMAND network_tls_test)

add_executable(tls_identity_test tls_identity_test.cc ../server/tls_identity.cc)
target_include_directories(tls_identity_test PRIVATE ..)
target_link_libraries(tls_identity_test PRIVATE Nexilis::nexilis)
add_test(NAME tls_identity COMMAND tls_identity_test)

add_executable(brush_map_test brush_map_test.cc)
target_include_directories(brush_map_test PRIVATE ..)
target_link_libraries(brush_map_test PRIVATE glm::glm)
add_test(NAME brush_map COMMAND brush_map_test)

add_executable(map_editor_test map_editor_test.cc)
target_include_directories(map_editor_test PRIVATE ..)
target_link_libraries(map_editor_test PRIVATE glm::glm)
add_test(NAME map_editor COMMAND map_editor_test)
add_executable(brush_mesh_test brush_mesh_test.cc)
target_include_directories(brush_mesh_test PRIVATE ..)
target_link_libraries(brush_mesh_test PRIVATE glm::glm)
add_test(NAME brush_mesh COMMAND brush_mesh_test)
add_executable(shipment_mesh_test shipment_mesh_test.cc)
target_include_directories(shipment_mesh_test PRIVATE ..)
target_compile_definitions(shipment_mesh_test PRIVATE PROJECT_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(shipment_mesh_test PRIVATE glm::glm)
add_test(NAME shipment_mesh COMMAND shipment_mesh_test)
find_package(SDL3 QUIET)
if(SDL3_FOUND)
    add_executable(key_bindings_test key_bindings_test.cc)
    target_include_directories(key_bindings_test PRIVATE ..)
    target_link_libraries(key_bindings_test PRIVATE SDL3::SDL3)
    add_test(NAME key_bindings COMMAND key_bindings_test)
endif()
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME map_props COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/map_props_test.py)
    add_test(NAME map_generation COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/map_generation_test.py)
    add_test(NAME shipment_generation COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/shipment_generation_test.py)
endif()

if(TARGET spear)
    add_executable(input_test input_test.cc)
    target_link_libraries(input_test PRIVATE spear)
    add_test(NAME input COMMAND input_test)

    add_executable(movement_controller_test movement_controller_test.cc)
    target_include_directories(movement_controller_test PRIVATE ..)
    target_compile_definitions(movement_controller_test PRIVATE PROJECT_ROOT="${CMAKE_SOURCE_DIR}")
    target_link_libraries(movement_controller_test PRIVATE spear)
    add_test(NAME movement_controller COMMAND movement_controller_test)

    add_executable(player_model_test player_model_test.cc)
    target_compile_definitions(player_model_test PRIVATE PROJECT_ROOT="${CMAKE_SOURCE_DIR}")
    target_link_libraries(player_model_test PRIVATE spear)
    add_test(NAME player_model COMMAND player_model_test)

    add_executable(weapon_model_test weapon_model_test.cc)
    target_include_directories(weapon_model_test PRIVATE ..)
    target_compile_definitions(weapon_model_test PRIVATE PROJECT_ROOT="${CMAKE_SOURCE_DIR}")
    target_link_libraries(weapon_model_test PRIVATE spear)
    add_test(NAME weapon_model COMMAND weapon_model_test)
endif()
