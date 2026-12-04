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
      GIT_TAG 3bac592dc47d3a350476400cc69a253bd3df4000
      GIT_CONFIG "submodule.extern/athena.url=https://github.com/libAthena/athena.git"
      GIT_SUBMODULES_RECURSE TRUE)
    FetchContent_MakeAvailable(chirp_source)
  endif()
endif()

find_package(nlohmann_json 3.11 QUIET)
if(NOT TARGET nlohmann_json::nlohmann_json)
  include(FetchContent)
  FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG 9cca280a4d0ccf0c08f47a99aa71d1b0e52f8d03)
  FetchContent_MakeAvailable(nlohmann_json)
endif()

find_package(ZLIB REQUIRED)
find_package(lzokay CONFIG QUIET)
if(NOT TARGET lzokay::lzokay)
  include(FetchContent)
  FetchContent_Declare(lzokay
    GIT_REPOSITORY https://github.com/AxioDL/lzokay.git
    GIT_TAG db2df1fcbebc2ed06c10f727f72567d40f06a2be)
  FetchContent_MakeAvailable(lzokay)
  add_library(lzokay::lzokay ALIAS lzokay)
endif()
if(NOT TARGET nod::nod)
  find_package(nod 2.0 CONFIG QUIET)
  if(NOT TARGET nod::nod)
    include(FetchContent)
    FetchContent_Declare(nod
      GIT_REPOSITORY https://github.com/encounter/nod.git
      GIT_TAG ebd80cac99b48a323200d84365e07a58cc27412d)
    FetchContent_MakeAvailable(nod)
  endif()
endif()

find_path(XXHASH_INCLUDE_DIR xxhash.h)
if(NOT XXHASH_INCLUDE_DIR)
  include(FetchContent)
  FetchContent_Declare(xxhash GIT_REPOSITORY https://github.com/Cyan4973/xxHash.git
    GIT_TAG e626a72bc2321cd320e953a0ccf1584cad60f363)
  FetchContent_MakeAvailable(xxhash)
  set(XXHASH_INCLUDE_DIR "${xxhash_SOURCE_DIR}")
endif()

add_library(chirp_retro STATIC
  src/PrimeProject.cpp
  src/PrimeMaterials.cpp
  src/PrimeGraphics.cpp
  src/PrimeAssets.cpp
  src/PrimeArmature.cpp
  src/PrimeCmdl.cpp
  src/PrimeModelEdits.cpp
  src/PrimeModelMaterials.cpp
  src/PrimePakCook.cpp
  src/ResourceExport.cpp
  src/Adapters.cpp
  src/Document.cpp
  src/DocumentFactory.cpp
  src/Geometry.cpp
  src/MreaSpatialIndex.cpp
  src/ModelUncooker.cpp
  src/RetroTexture.cpp
  src/TextureMip.cpp
  src/ResourceNames.cpp
  src/MaterialSet.cpp
  src/ObjectStore.cpp
  src/PakFactory.cpp
  src/PakDirectory.cpp
  src/PakCompression.cpp
  src/DiscPak.cpp
  src/Material.cpp
  src/Textures.cpp
  src/Userdata.cpp
)
add_library(chirp::retro ALIAS chirp_retro)
target_include_directories(chirp_retro PUBLIC include PRIVATE "${XXHASH_INCLUDE_DIR}")
target_link_libraries(chirp_retro PUBLIC chirp::text PRIVATE nlohmann_json::nlohmann_json
  lzokay::lzokay ZLIB::ZLIB nod::nod)
target_compile_features(chirp_retro PUBLIC cxx_std_23)

configure_file(data/prime1-material-names.json data/prime1-material-names.json COPYONLY)
add_executable(retro-chirp src/Main.cpp)
target_link_libraries(retro-chirp PRIVATE chirp::retro)

if(PROJECT_IS_TOP_LEVEL)
  include(CTest)
  if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME prime-project COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/PrimeProject.py" $<TARGET_FILE:retro-chirp>)
    add_test(NAME prime-armature COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/PrimeArmature.py" $<TARGET_FILE:retro-chirp>)
    add_test(NAME prime-model-companions COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/PrimeModelCompanions.py")
    add_test(NAME prime-canonical-model COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/PrimeCanonicalModel.py" $<TARGET_FILE:retro-chirp>)
    add_test(NAME prime-cmdl-skin COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/PrimeCmdl.py" $<TARGET_FILE:retro-chirp>)
    add_executable(retro-model-uncooker-test tests/ModelUncooker.cpp)
    target_link_libraries(retro-model-uncooker-test PRIVATE chirp::retro)
    add_test(NAME retro-model-uncooker COMMAND retro-model-uncooker-test
      "${CMAKE_CURRENT_BINARY_DIR}/test-surfaces")
    set_tests_properties(retro-model-uncooker PROPERTIES FIXTURES_SETUP lightmap-models)

    add_executable(retro-disc-store-test tests/DiscObjectStore.cpp)
    target_link_libraries(retro-disc-store-test PRIVATE chirp::retro)
    add_test(NAME retro-disc-store COMMAND retro-disc-store-test
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/Mounts.rvz")

    add_executable(retro-material-sets-test tests/MaterialSets.cpp)
    target_link_libraries(retro-material-sets-test PRIVATE chirp::retro)
    add_test(NAME retro-material-sets COMMAND retro-material-sets-test
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/material-sets" "${CMAKE_CURRENT_BINARY_DIR}")
    add_executable(retro-resource-names-test tests/ResourceNames.cpp)
    target_link_libraries(retro-resource-names-test PRIVATE chirp::retro)
    add_test(NAME resource-names COMMAND retro-resource-names-test "${CMAKE_CURRENT_BINARY_DIR}")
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

option(RETRO_BUILD_BLENDER "Build the Retro CHIRM Blender extension" OFF)
if(RETRO_BUILD_BLENDER)
  set_target_properties(chirp_retro PROPERTIES POSITION_INDEPENDENT_CODE ON)
  add_subdirectory(blender)
endif()
