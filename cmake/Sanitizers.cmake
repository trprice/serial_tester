# Sanitizer builds: -DSANITIZE=address,undefined or -DSANITIZE=thread. Use a
# separate build directory for each. Include this after project() and before
# any target or FetchContent, so that dependencies are built with it too.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)  # for clang-tidy

set(SANITIZE "" CACHE STRING "address, undefined, address,undefined or thread")
if(SANITIZE)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    message(FATAL_ERROR "SANITIZE needs GCC or Clang.")
  endif()
  if(NOT SANITIZE MATCHES "^(address|undefined|address,undefined|undefined,address|thread)$")
    message(FATAL_ERROR "SANITIZE='${SANITIZE}': use address, undefined, address,undefined or thread.")
  endif()
  add_compile_options(-fsanitize=${SANITIZE} -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=${SANITIZE})
  if(SANITIZE MATCHES "undefined")
    # Fail on a finding instead of printing it and carrying on.
    add_compile_options(-fno-sanitize-recover=undefined)
  endif()
endif()
