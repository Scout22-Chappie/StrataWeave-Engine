find_package(Threads REQUIRED)
find_package(glm CONFIG REQUIRED)
add_library(omg_foundation STATIC logging/log.cpp threading/task_system.cpp scene/scene.cpp scene/persistence.cpp)
target_link_libraries(omg_foundation PUBLIC glm::glm Threads::Threads)
sw_publish(Foundation omg_foundation Foundation)
sw_headers(Foundation core ecs input logging memory scene threading resources/resource_manager.hpp
    resources/paths.hpp world/coordinates.hpp world/schedule.hpp)
