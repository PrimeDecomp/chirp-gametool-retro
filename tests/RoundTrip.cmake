file(MAKE_DIRECTORY "${WORK}")

function(run)
  execute_process(COMMAND "${TOOL}" ${ARGV} RESULT_VARIABLE status ERROR_VARIABLE error)
  if(NOT status EQUAL 0)
    message(FATAL_ERROR "${ARGV} failed: ${error}")
  endif()
endfunction()

foreach(order IN ITEMS little big)
  run(produce "${SOURCE}/Model.chirm" "${WORK}/model.chirb" --endian "${order}")
  run(consume "${WORK}/model.chirb" "${WORK}/model.chirm" --endian "${order}")
  file(READ "${WORK}/model.chirm" model)
  foreach(expected IN ITEMS
    "chirp_model"
    "(4.0, 5.0, 6.0)"
    "((0, 2), (1, 0), (2, 1))"
    "(\"previous\", null)"
    "(\"visible\", true)"
  )
    string(FIND "${model}" "${expected}" position)
    if(position EQUAL -1)
      message(FATAL_ERROR "Lost model data: ${expected}")
    endif()
  endforeach()

  run(produce "${WORK}/model.chirm" "${WORK}/rebuilt.chirb" --endian "${order}")
  run(consume "${WORK}/rebuilt.chirb" "${WORK}/rebuilt.chirm" --endian "${order}")
  file(READ "${WORK}/rebuilt.chirm" rebuilt)
  if(NOT model STREQUAL rebuilt)
    message(FATAL_ERROR "Model changed during the second round trip")
  endif()
endforeach()

run(consume "${SOURCE}/Material.chirb" "${WORK}/material.chirm")
file(READ "${WORK}/material.chirm" material)
foreach(expected IN ITEMS "chirp_material" "\"Surface\"" "\"Checker\"")
  string(FIND "${material}" "${expected}" position)
  if(position EQUAL -1)
    message(FATAL_ERROR "Lost material data: ${expected}")
  endif()
endforeach()

foreach(order IN ITEMS little big)
  run(produce "${WORK}/material.chirm" "${WORK}/material-${order}.chirb" --endian "${order}")
  run(consume "${WORK}/material-${order}.chirb" "${WORK}/material-${order}.chirm" --endian "${order}")
  file(READ "${WORK}/material-${order}.chirm" rebuilt)
  if(NOT material STREQUAL rebuilt)
    message(FATAL_ERROR "CMAT fields changed during the ${order}-endian round trip")
  endif()
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files
  "${SOURCE}/Material.chirb" "${WORK}/material-little.chirb" COMMAND_ERROR_IS_FATAL ANY)

# Insert eight generators at the array opener, keeping the fixture's real ninth entry.
string(REPEAT "(1, 4, 30), " 8 extraGenerators)
string(REPLACE "(  # Texture coordinate generators." "(${extraGenerators}" invalid "${material}")
file(WRITE "${WORK}/invalid.chirm" "${invalid}")
file(WRITE "${WORK}/preserved.chirb" "existing output")
execute_process(COMMAND "${TOOL}" produce "${WORK}/invalid.chirm" "${WORK}/preserved.chirb"
  RESULT_VARIABLE status ERROR_VARIABLE error)
file(READ "${WORK}/preserved.chirb" preserved)
if(status EQUAL 0 OR NOT error MATCHES "texture generator limit" OR NOT preserved STREQUAL "existing output")
  message(FATAL_ERROR "Invalid CMAT should preserve existing output: ${error}")
endif()

function(check_undetected name sections)
  set(input "${WORK}/${name}.chirb")
  set(output "${WORK}/${name}-output.chirm")
  file(WRITE "${WORK}/${name}.chirm" "chirp_model\n${sections}")
  run(produce "${WORK}/${name}.chirm" "${input}")
  file(WRITE "${output}" "existing output")
  execute_process(COMMAND "${TOOL}" consume "${input}" "${output}"
    RESULT_VARIABLE status ERROR_VARIABLE error)
  file(READ "${output}" preserved)
  if(status EQUAL 0 OR NOT error MATCHES "cannot determine CHIRM document type"
      OR NOT preserved STREQUAL "existing output")
    message(FATAL_ERROR "${name} should fail type detection and preserve the output: ${error}")
  endif()
endfunction()

check_undetected(empty "")
check_undetected(userdata "@metadata { visible = true }\n")
check_undetected(mixed "%textures%\ncount 0\n\n%joints%\ncount 0\n")
run(consume "${WORK}/mixed.chirb" "${WORK}/explicit-model.chirm" --format Model)

function(check_format_error format expected)
  set(output "${WORK}/explicit-error.chirm")
  file(WRITE "${output}" "existing output")
  execute_process(COMMAND "${TOOL}" consume "${WORK}/mixed.chirb" "${output}" --format "${format}"
    RESULT_VARIABLE status ERROR_VARIABLE error)
  file(READ "${output}" preserved)
  if(status EQUAL 0 OR NOT error MATCHES "${expected}" OR NOT preserved STREQUAL "existing output")
    message(FATAL_ERROR "Unexpected result for --format ${format}: ${error}")
  endif()
endfunction()

check_format_error(Unknown "no CHIRM document factory registered for chirp_unknown")
check_format_error(Texture "CHIRB sections are incompatible with chirp_texture")

set(textureProject "${SOURCE}/../examples/material-sets")
file(WRITE "${WORK}/existing.TXTR" "keep")
execute_process(COMMAND "${TOOL}" cook "${textureProject}/textures/Chalk.chirm" "${WORK}/existing.TXTR"
  --project-root "${textureProject}" RESULT_VARIABLE status ERROR_VARIABLE error)
file(READ "${WORK}/existing.TXTR" preserved)
if(status EQUAL 0 OR NOT error MATCHES "CMPR" OR NOT preserved STREQUAL "keep")
  message(FATAL_ERROR "Failed TXTR cook changed its output or lost its format diagnostic: ${error}")
endif()
