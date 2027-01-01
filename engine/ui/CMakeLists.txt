add_library(omg_ui STATIC ui_origin.cpp ui_surface.cpp ui_bundle.cpp)
target_link_libraries(omg_ui PUBLIC omg_foundation)
