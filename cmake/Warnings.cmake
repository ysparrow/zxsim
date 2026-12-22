# zx_set_warnings(<target>): compiler flags shared by all ZXSim targets.
function(zx_set_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W3 /utf-8
      "$<$<CONFIG:Release,RelWithDebInfo>:/O2>")
    target_compile_definitions(${target} PRIVATE _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE -Wall
      "$<$<CONFIG:Release,RelWithDebInfo>:-O2>")
  endif()
endfunction()
