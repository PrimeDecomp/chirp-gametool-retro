cmake_minimum_required(VERSION 3.25)
project(chirp-gametool-retro LANGUAGES CXX)

if(NOT TARGET chirp::text)
  set(CHIRP_SOURCE_DIR "" CACHE PATH "Use an existing CHIRP checkout")
  set(CHIRP_BUILD_CLI OFF)
  if(CHIRP_SOURCE_DIR)
    add_subdirectory("${CHIRP_SOURCE_DIR}" chirp EXCLUDE_FROM_ALL)
  else()
    include(FetchContent)
    FetchContent_Declare(chirp_source
      GIT_REPOSITORY https://github.com/AxioDL/CHIRP.git
      GIT_TAG d901427343d4f329a21532f4041daba04b530f51
      GIT_CONFIG "submodule.extern/athena.url=https://github.com/libAthena/athena.git"
      GIT_SUBMODULES_RECURSE TRUE)
    FetchContent_MakeAvailable(chirp_source)
  endif()
endif()

add_library(chirp_retro STATIC
  src/Adapters.cpp
  src/Document.cpp
  src/DocumentFactory.cpp
  src/Geometry.cpp
  src/RetroTexture.cpp
  src/TextureMip.cpp
  src/Material.cpp
  src/Textures.cpp
  src/Userdata.cpp
)
add_library(chirp::retro ALIAS chirp_retro)
target_include_directories(chirp_retro PUBLIC include)
target_link_libraries(chirp_retro PUBLIC chirp::text)
target_compile_features(chirp_retro PUBLIC cxx_std_23)

add_executable(retro-chirp src/Main.cpp)
target_link_libraries(retro-chirp PRIVATE chirp::retro)

if(PROJECT_IS_TOP_LEVEL)
  include(CTest)
  if(BUILD_TESTING)
    add_executable(retro-texture-references-test tests/RetroTexture.cpp)
    target_link_libraries(retro-texture-references-test PRIVATE chirp::retro)
    add_test(NAME retro-texture-references COMMAND retro-texture-references-test
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/indexed" "${CMAKE_CURRENT_BINARY_DIR}/test-textures")
    add_executable(retro-document-factory-test tests/DocumentFactory.cpp)
    target_link_libraries(retro-document-factory-test PRIVATE chirp::retro)
    add_test(NAME document-factory COMMAND retro-document-factory-test)

    add_test(NAME cli-round-trip
      COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:retro-chirp>"
        "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/test-cli"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/RoundTrip.cmake"
    )
  endif()
endif()
