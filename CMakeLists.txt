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
      GIT_TAG 2a00891704a51877871ae3c8ff612a22deb5d887
      GIT_CONFIG "submodule.extern/athena.url=https://github.com/libAthena/athena.git"
      GIT_SUBMODULES_RECURSE TRUE)
    FetchContent_MakeAvailable(chirp_source)
  endif()
endif()

add_library(chirp_retro STATIC
  src/Adapters.cpp
  src/Document.cpp
  src/Geometry.cpp
  src/Material.cpp
  src/Textures.cpp
  src/Userdata.cpp
)
add_library(chirp::retro ALIAS chirp_retro)
target_include_directories(chirp_retro PUBLIC include)
target_link_libraries(chirp_retro PUBLIC chirp::text)
target_compile_features(chirp_retro PUBLIC cxx_std_23)
