include(CMakeDependentOption)
option(SW_BUILD_PHYSICS_STREAMING "Build static triangle streaming and rigid-world integration" ON)
cmake_dependent_option(SW_BUILD_CHARACTER_CONTROLLER "Build character movement and coupling" ON
  "SW_BUILD_PHYSICS_STREAMING" OFF)
cmake_dependent_option(SW_BUILD_VEHICLE_PHYSICS "Build tyre, drivetrain, aero and water dynamics" ON
  "SW_BUILD_PHYSICS_STREAMING" OFF)
cmake_dependent_option(SW_BUILD_VEHICLE_GAMEPLAY "Build vehicle controls, passengers, doors and cabins" ON
  "SW_BUILD_CHARACTER_CONTROLLER;SW_BUILD_VEHICLE_PHYSICS" OFF)

# Preserve the original component and consumer target, without forcing core
# users to link every controller. Each archive also works on its own.
add_library(omg_physics INTERFACE)
add_library(StrataWeave::Physics ALIAS omg_physics)
set_target_properties(omg_physics PROPERTIES EXPORT_NAME Physics)
install(TARGETS omg_physics EXPORT SWPhysics COMPONENT Physics)
list(APPEND sw_legacy_targets "omg_physics=StrataWeave::Physics")

macro(sw_physics_publish target name)
  target_compile_options(${target} PRIVATE ${omg_precise})
  if(MSVC)
    target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:/Ob3>)
  endif()
  sw_publish(Physics ${target} ${name})
  target_link_libraries(omg_physics INTERFACE ${target})
endmacro()

add_library(omg_physics_core STATIC
  physics/sphere_island.cpp physics/dynamic_tree.cpp physics/rigid_geometry.cpp
  physics/rigid_collision.cpp physics/snapshot_exchange.cpp physics/rigid_islands.cpp
  physics/physics_space.cpp physics/rigid_world.cpp physics/rigid_solver.cpp
  physics/continuous.cpp physics/world_toi.cpp physics/rigid_query.cpp
  physics/rigid_checkpoint.cpp physics/rigid_joint.cpp)
target_link_libraries(omg_physics_core PUBLIC omg_foundation)
sw_physics_publish(omg_physics_core PhysicsCore)
sw_headers(Physics physics/sphere_island.hpp physics/dynamic_tree.hpp physics/rigid_geometry.hpp
  physics/rigid_world.hpp physics/continuous.hpp physics/physics_space.hpp physics/snapshot_exchange.hpp
  physics/rigid_solver.hpp physics/rigid_workers.hpp physics/wide.hpp physics/water_query.hpp)

if(SW_BUILD_PHYSICS_STREAMING)
  add_library(omg_physics_streaming STATIC physics/static_chunk.cpp physics/static_stream.cpp
    physics/stream_contacts.cpp)
  target_link_libraries(omg_physics_streaming PUBLIC omg_physics_core)
  sw_physics_publish(omg_physics_streaming PhysicsStreaming)
  sw_headers(Physics physics/static_chunk.hpp physics/static_stream.hpp physics/rigid_internal.hpp)
endif()
if(SW_BUILD_CHARACTER_CONTROLLER)
  add_library(omg_character_controller STATIC
    physics/character_controller.cpp physics/character_snapshot.cpp physics/character_locomotion.cpp
    physics/character_climb.cpp physics/character_coupling.cpp physics/character_door.cpp
    physics/character_obstacles.cpp)
  target_link_libraries(omg_character_controller PUBLIC omg_physics_streaming)
  sw_physics_publish(omg_character_controller CharacterController)
  sw_headers(Physics physics/character_controller.hpp physics/character_snapshot.hpp
    physics/character_locomotion.hpp physics/character_climb.hpp physics/character_coupling.hpp
    physics/character_motor.hpp physics/character_obstacles.hpp)
endif()
if(SW_BUILD_VEHICLE_PHYSICS)
  add_library(omg_vehicle_physics STATIC physics/vehicle_medium.cpp physics/vehicle_spec.cpp
    physics/vehicle_tire.cpp physics/vehicle_dynamics.cpp)
  target_link_libraries(omg_vehicle_physics PUBLIC omg_physics_streaming)
  sw_physics_publish(omg_vehicle_physics VehiclePhysics)
  sw_headers(Physics physics/vehicle_dynamics.hpp physics/vehicle_spec.hpp physics/vehicle_tire.hpp
    physics/vehicle_rolling.hpp)
endif()
if(SW_BUILD_VEHICLE_GAMEPLAY)
  add_library(omg_vehicle_gameplay STATIC physics/vehicle_occupant.cpp physics/vehicle_cabin.cpp
    physics/vehicle_righting.cpp physics/vehicle_controller.cpp)
  target_link_libraries(omg_vehicle_gameplay PUBLIC omg_vehicle_physics omg_character_controller)
  sw_physics_publish(omg_vehicle_gameplay VehicleGameplay)
  sw_headers(Physics physics/vehicle_controller.hpp physics/vehicle_cabin.hpp
    physics/vehicle_righting.hpp physics/vehicle_occupant.hpp)
endif()
