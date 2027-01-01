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
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(OMG_PCF_RADIUS 1 CACHE STRING "Shadow sampling radius (0 or 1)")
if(NOT OMG_PCF_RADIUS MATCHES "^[01]$")
  message(FATAL_ERROR "OMG_PCF_RADIUS must be 0 or 1")
endif()
set(shader_sources debug/triangle.vert debug/triangle.frag material/mesh.vert
    material/mesh.frag material/home.frag postprocess/overlay.vert postprocess/overlay.frag
    shadow/shadow.vert shadow/coverage.frag shadow/shadow_cutout.frag postprocess/tone.vert postprocess/tone.frag
    postprocess/walk_tone.frag postprocess/occlusion.frag postprocess/exposure.frag postprocess/bloom.frag
    postprocess/transport.frag)
set(shader_dependencies ${shader_sources} material/planet_ground.glsl material/city.glsl material/interior.glsl material/facade.glsl material/weather_surface.glsl
    postprocess/reflections.glsl postprocess/shafts.glsl material/transport.glsl
    postprocess/depth.glsl postprocess/upsample.glsl material/occlusion.glsl common/scatter.glsl common/optical_math.glsl
    common/skinning.glsl material/wind.glsl postprocess/puddle.glsl postprocess/windshield.glsl common/scene.glsl common/draw.glsl common/coverage.glsl
    common/cutout.glsl common/film.glsl common/walk_coverage.glsl lighting/brdf.glsl lighting/atmosphere.glsl
    lighting/clouds.glsl lighting/celestial.glsl shadow/filter.glsl)
list(TRANSFORM shader_dependencies PREPEND "${SW_ROOT}/shaders/")
set(shader_outputs "${OMG_SHADER_DIR}/planet_tone.frag.spv" "${OMG_SHADER_DIR}/manifest.json" "${OMG_SHADER_DIR}/transition.frag.spv"
    "${OMG_SHADER_DIR}/home_transition.frag.spv" "${OMG_SHADER_DIR}/mesh_cutout.frag.spv"
    "${OMG_SHADER_DIR}/shadow_cutout.vert.spv" "${OMG_SHADER_DIR}/mesh_skin.vert.spv"
    "${OMG_SHADER_DIR}/shadow_skin.vert.spv" "${OMG_SHADER_DIR}/shadow_cutout_skin.vert.spv")
foreach(shader IN LISTS shader_sources)
  get_filename_component(name "${shader}" NAME)
  list(APPEND shader_outputs "${OMG_SHADER_DIR}/${name}.spv")
endforeach()
add_custom_command(OUTPUT ${shader_outputs}
  COMMAND Python3::Interpreter "${SW_ROOT}/tools/shader_build.py"
          "${OMG_SHADER_DIR}" "${omg_glslc}" "${SPIRV_VAL}" "${SPIRV_DIS}"
          "${OMG_PCF_RADIUS}" ${shader_sources}
  WORKING_DIRECTORY "${SW_ROOT}/shaders"
  DEPENDS ${shader_dependencies} "${SW_ROOT}/tools/shader_build.py" "${omg_glslc}" "${SPIRV_VAL}" "${SPIRV_DIS}"
  VERBATIM)
if(OMG_RHI STREQUAL "DX12")
  set(dxil_outputs ${shader_outputs})
  list(FILTER dxil_outputs INCLUDE REGEX "[.]spv$")
  list(TRANSFORM dxil_outputs REPLACE "[.]spv$" ".dxil")
  list(APPEND dxil_outputs "${OMG_SHADER_DIR}/strand.frag.dxil")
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
    $<$<CONFIG:Debug,RelWithDebInfo>:OMG_SHADER_RELOAD>)
add_dependencies(omg_rhi omg_shaders)
set_property(TARGET omg_shaders PROPERTY SW_SHADER_DIRECTORY "${OMG_SHADER_DIR}")
add_library(omg_platform platform/window.cpp)
target_link_libraries(omg_platform PUBLIC SDL3::SDL3 omg_foundation)

target_link_libraries(omg_rhi PUBLIC omg_foundation)
if(OMG_RHI STREQUAL "DX12")
  target_compile_definitions(omg_rhi PUBLIC OMG_DX12)
endif()
sw_publish(Graphics omg_platform Platform)
sw_publish(Graphics omg_rhi RHI)
sw_headers(Graphics platform renderer rhi/device.hpp rhi/mesh_ranges.hpp rhi/scene_data.hpp)
install(FILES ${shader_outputs} DESTINATION ${CMAKE_INSTALL_DATADIR}/StrataWeave/shaders COMPONENT Graphics)
