# FEWebDefaults.cmake
#
# The build-option defaults a web (Emscripten) configure needs, in a pure
# function so they can be tested without the toolchain installed. The toolchain
# file (cmake/toolchains/emscripten.cmake) includes this module and calls the
# function before project(); the desktop configure never does, which is what
# keeps the web defaults out of a desktop build.
#
# Each option is set only when the caller has not defined it. The toolchain file
# used to set them with FORCE, which silently overrode a `-DFE_BUILD_TESTS=ON` or
# `-DFE_INSTALL=ON` given on the command line -- the opposite of what the ADR
# documents. A cache entry from `-D` counts as defined, so a caller's choice now
# survives; an option nobody set takes the web default.
#
# See docs/adr/0073-emscripten-toolchain.md.

include_guard(GLOBAL)

# Sets the web build defaults and the web executable suffix.
function(fe_web_build_defaults)
  if(NOT DEFINED FE_BUILD_EDITOR)
    set(FE_BUILD_EDITOR
        OFF
        CACHE BOOL "Build the Fork Engine editor"
    )
  endif()
  if(NOT DEFINED FE_BUILD_TESTS)
    set(FE_BUILD_TESTS
        OFF
        CACHE BOOL "Build the Fork Engine unit tests"
    )
  endif()
  if(NOT DEFINED FE_BUILD_BENCHMARKS)
    set(FE_BUILD_BENCHMARKS
        OFF
        CACHE BOOL "Build the Fork Engine benchmarks"
    )
  endif()
  if(NOT DEFINED FE_INSTALL)
    set(FE_INSTALL
        OFF
        CACHE BOOL "Generate install rules for the engine, editor, and tools"
    )
  endif()
  if(NOT DEFINED FE_USE_SYSTEM_DEPS)
    set(FE_USE_SYSTEM_DEPS
        OFF
        CACHE BOOL "Prefer system-installed dependencies over FetchContent"
    )
  endif()

  # A web build ships a JS/wasm pair read from one virtual filesystem, not a
  # native executable. The options above are cache entries and are global; this
  # one is a normal variable, so it has to be handed to the caller.
  set(CMAKE_EXECUTABLE_SUFFIX ".js" PARENT_SCOPE)
endfunction()
