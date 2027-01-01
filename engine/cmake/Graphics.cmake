find_package(SDL3 3.2 CONFIG REQUIRED)
if(OMG_RHI STREQUAL "Vulkan")
  find_package(Vulkan 1.3 REQUIRED COMPONENTS glslc)
  set(omg_glslc "$<TARGET_FILE:Vulkan::glslc>")
else()
  find_program(omg_glslc glslc REQUIRED)
  find_program(SPIRV_CROSS spirv-cross REQUIRED)
  find_program(DXC dxc REQUIRED)
endif()
find_program(SPIRV_VAL spirv-val REQUIRED)
set(OMG_SHADER_DIR "${SW_OUTPUT_DIR}/shaders")
find_program(SPIRV_DIS spirv-dis REQUIRED)
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
set(OMG_PCF_RADIUS 1 CACHE STRING "Shadow sampling radius (0 or 1)")
if(NOT OMG_PCF_RADIUS MATCHES "^[01]$")
  message(FATAL_ERROR "OMG_PCF_RADIUS must be 0 or 1")
endif()
option(SW_GRAPHICS_WORLD_EFFECTS "Build tagged world, interior and weather shaders" ON)
set(shader_profile core)
if(SW_GRAPHICS_WORLD_EFFECTS)
  set(shader_profile world)
endif()
# The variant table is also the ABI validation contract. Do not maintain a
# separate list of generated names or a hand-written transitive include list.
set(shader_builder "${SW_ROOT}/tools/shader_build.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${shader_builder}")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${shader_builder}" list "${shader_profile}"
  OUTPUT_VARIABLE shader_modules OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
set(shader_stage "${SW_OUTPUT_DIR}/shader-cache/stage")
file(GENERATE OUTPUT "${shader_stage}/profile" CONTENT "${shader_profile} ${OMG_PCF_RADIUS}\n")
set(shader_outputs "${OMG_SHADER_DIR}/manifest.json")
set(shader_inputs "")
foreach(name IN LISTS shader_modules)
  set(module "${shader_stage}/${name}")
  add_custom_command(OUTPUT "${module}.spv" "${module}.json"
    COMMAND Python3::Interpreter "${shader_builder}" compile "${shader_stage}"
            "${omg_glslc}" "${SPIRV_VAL}" "${SPIRV_DIS}" "${shader_profile}" "${OMG_PCF_RADIUS}" "${name}"
    WORKING_DIRECTORY "${SW_ROOT}/shaders"
    DEPENDS "${shader_builder}" "${shader_stage}/profile" "${omg_glslc}" "${SPIRV_VAL}" "${SPIRV_DIS}"
    DEPFILE "${module}.d" VERBATIM)
  list(APPEND shader_inputs "${module}.spv" "${module}.json")
  list(APPEND shader_outputs "${OMG_SHADER_DIR}/${name}.spv")
endforeach()
add_custom_command(OUTPUT ${shader_outputs}
  COMMAND Python3::Interpreter "${shader_builder}" publish "${shader_stage}" "${OMG_SHADER_DIR}" "${shader_profile}"
  DEPENDS ${shader_inputs} "${shader_builder}" VERBATIM)
if(OMG_RHI STREQUAL "DX12")
  set(dxil_outputs ${shader_outputs})
  list(FILTER dxil_outputs INCLUDE REGEX "[.]spv$")
  list(TRANSFORM dxil_outputs REPLACE "[.]spv$" ".dxil")
  if(SW_GRAPHICS_WORLD_EFFECTS)
    list(APPEND dxil_outputs "${OMG_SHADER_DIR}/strand.frag.dxil")
  endif()
  add_custom_command(OUTPUT ${dxil_outputs}
    COMMAND Python3::Interpreter "${SW_ROOT}/tools/dx12_shaders.py"
            "${OMG_SHADER_DIR}" "${SPIRV_CROSS}" "${DXC}"
    DEPENDS ${shader_outputs} "${SW_ROOT}/tools/dx12_shaders.py" "${SPIRV_CROSS}" "${DXC}"
    VERBATIM)
  list(APPEND shader_outputs ${dxil_outputs})
endif()
add_custom_target(omg_shaders DEPENDS ${shader_outputs})
set(OMG_SHADOW_SIZE 1024 CACHE STRING "Directional D32 map dimension")
if(NOT OMG_SHADOW_SIZE MATCHES "^(512|1024|2048|4096)$")
  message(FATAL_ERROR "Expected a shadow dimension of 512, 1024, 2048 or 4096")
endif()
add_subdirectory(rhi)
target_compile_definitions(omg_rhi PRIVATE OMG_SHADOW_SIZE=${OMG_SHADOW_SIZE}
    $<$<NOT:$<BOOL:${SW_GRAPHICS_WORLD_EFFECTS}>>:SW_CORE_ONLY>
    $<$<CONFIG:Debug,RelWithDebInfo>:OMG_SHADER_RELOAD>)
add_dependencies(omg_rhi omg_shaders)
set_property(TARGET omg_shaders PROPERTY SW_SHADER_DIRECTORY "${OMG_SHADER_DIR}")
add_library(omg_platform STATIC platform/window.cpp)
target_link_libraries(omg_platform PUBLIC SDL3::SDL3 omg_foundation)

target_link_libraries(omg_rhi PUBLIC omg_foundation)
if(OMG_RHI STREQUAL "DX12")
  target_compile_definitions(omg_rhi PUBLIC OMG_DX12)
endif()
sw_publish(Graphics omg_platform Platform)
sw_publish(Graphics omg_rhi RHI)
sw_headers(Graphics platform renderer rhi/device.hpp rhi/mesh_ranges.hpp rhi/scene_data.hpp)
install(FILES ${shader_outputs} DESTINATION ${CMAKE_INSTALL_DATADIR}/StrataWeave/shaders COMPONENT Graphics)
