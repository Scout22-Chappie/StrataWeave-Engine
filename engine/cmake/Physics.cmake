add_library(omg_physics STATIC
    physics/sphere_island.cpp physics/dynamic_tree.cpp
    physics/vehicle_occupant.cpp physics/vehicle_cabin.cpp physics/vehicle_righting.cpp
    physics/vehicle_medium.cpp physics/vehicle_spec.cpp physics/vehicle_tire.cpp physics/vehicle_controller.cpp
    physics/character_controller.cpp physics/character_snapshot.cpp
    physics/character_locomotion.cpp physics/character_climb.cpp
    physics/character_coupling.cpp physics/character_door.cpp physics/character_obstacles.cpp
    physics/rigid_geometry.cpp physics/rigid_collision.cpp
    physics/snapshot_exchange.cpp physics/rigid_islands.cpp physics/physics_space.cpp
    physics/rigid_world.cpp physics/rigid_solver.cpp
    physics/static_chunk.cpp physics/static_stream.cpp
    physics/continuous.cpp physics/stream_contacts.cpp physics/world_toi.cpp)
target_link_libraries(omg_physics PUBLIC omg_foundation)
target_compile_options(omg_physics PRIVATE ${omg_precise})
if(MSVC)
  target_compile_options(omg_physics PRIVATE $<$<CONFIG:Release>:/Ob3>)
endif()
sw_publish(Physics omg_physics Physics)
sw_headers(Physics physics)
