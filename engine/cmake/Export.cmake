include(CMakePackageConfigHelpers)
set(sw_config_dir "${CMAKE_INSTALL_LIBDIR}/cmake/StrataWeave")
set(sw_components "")
set(sw_legacy_targets "")

function(sw_publish group target name)
  set(namespace StrataWeave)
  add_library(${namespace}::${name} ALIAS ${target})
  set_target_properties(${target} PROPERTIES EXPORT_NAME ${name})
  target_compile_features(${target} PUBLIC cxx_std_23)
  target_link_libraries(${target} PRIVATE $<BUILD_INTERFACE:sw_compile>)
  target_include_directories(${target} INTERFACE $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
  target_include_directories(${target} INTERFACE "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>")
  install(TARGETS ${target} EXPORT SW${group} ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT ${group})
  if(NOT group IN_LIST sw_components)
    install(EXPORT SW${group} NAMESPACE ${namespace}:: DESTINATION ${sw_config_dir} COMPONENT ${group})
    set(sw_components ${sw_components} ${group} PARENT_SCOPE)
  endif()
  set(sw_legacy_targets ${sw_legacy_targets} "${target}=${namespace}::${name}" PARENT_SCOPE)
endfunction()

# Preserve engine/... includes without publishing the parent source tree. Copy only
# public files for external source consumers; the in-tree build needs no staging.
function(sw_headers group)
  foreach(entry IN LISTS ARGN)
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${entry}")
      file(GLOB_RECURSE files CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
        "${entry}/*.hpp" "${entry}/*.def" "${entry}/*.inl")
    else()
      set(files "${entry}")
    endif()
    foreach(file IN LISTS files)
      if(NOT SW_IN_TREE)
        configure_file("${file}" "include/engine/${file}" COPYONLY)
      endif()
      get_filename_component(dir "${file}" DIRECTORY)
      install(FILES "${file}" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/engine/${dir}" COMPONENT ${group})
    endforeach()
  endforeach()
endfunction()

function(sw_export_package)
  configure_package_config_file(cmake/StrataWeaveConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/StrataWeaveConfig.cmake" INSTALL_DESTINATION ${sw_config_dir}
    PATH_VARS CMAKE_INSTALL_DATADIR CMAKE_INSTALL_INCLUDEDIR)
  write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/StrataWeaveConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY ExactVersion)
  install(FILES cmake/Compiler.cmake DESTINATION ${sw_config_dir} COMPONENT Foundation)
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/StrataWeaveConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/StrataWeaveConfigVersion.cmake" DESTINATION ${sw_config_dir} COMPONENT Foundation)
endfunction()
