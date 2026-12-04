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

file(WRITE "${WORK}/preserved.chirb" "existing output")
execute_process(COMMAND "${TOOL}" produce "${WORK}/material.chirm" "${WORK}/preserved.chirb"
  RESULT_VARIABLE status ERROR_VARIABLE error)
file(READ "${WORK}/preserved.chirb" preserved)
if(status EQUAL 0 OR NOT error MATCHES "CMAT binary export" OR NOT preserved STREQUAL "existing output")
  message(FATAL_ERROR "Unimplemented CMAT export must preserve existing output")
endif()
