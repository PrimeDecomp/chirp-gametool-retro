cmake_minimum_required(VERSION 3.26)
find_package(Python3 3.11 REQUIRED COMPONENTS Development.SABIModule)
Python3_add_library(_retro MODULE USE_SABI 3.11 WITH_SOABI Module.cpp)
target_link_libraries(_retro PRIVATE chirp::retro)

set(package "${CMAKE_CURRENT_BINARY_DIR}/chirp_retro")
set_target_properties(_retro PROPERTIES LIBRARY_OUTPUT_DIRECTORY "$<1:${package}>")
set(files __init__.py provider.py animation.py material_names.py blender_manifest.toml)
foreach(file IN LISTS files)
  configure_file(chirp_retro/${file} "${package}/${file}" COPYONLY)
endforeach()
add_custom_target(retro-blender
  COMMAND "${CMAKE_COMMAND}" -E tar cf "${CMAKE_CURRENT_BINARY_DIR}/chirp_retro.zip"
          --format=zip -- ${files} "$<TARGET_FILE_NAME:_retro>"
  WORKING_DIRECTORY "${package}" DEPENDS _retro VERBATIM)
target_include_directories(_retro PRIVATE ../src)

if(PROJECT_IS_TOP_LEVEL AND BUILD_TESTING)
  set(CHIRP_BLENDER_PACKAGE_DIR "" CACHE PATH "Directory containing the built chirp_io package")
  find_program(BLENDER_EXECUTABLE blender)
  if(BLENDER_EXECUTABLE AND CHIRP_BLENDER_PACKAGE_DIR)
    add_test(NAME retro-blender-lightmaps COMMAND "${BLENDER_EXECUTABLE}" --background
      --factory-startup --python-exit-code 1 --python "${PROJECT_SOURCE_DIR}/tests/BlenderLightmaps.py"
      -- "${CHIRP_BLENDER_PACKAGE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}" "${PROJECT_BINARY_DIR}/test-surfaces")
    set_tests_properties(retro-blender-lightmaps PROPERTIES FIXTURES_REQUIRED lightmap-models)
  endif()
endif()
