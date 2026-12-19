# Test for the web build defaults, run by ctest in script mode.
#
# docs/SHIPPING_QUEUE.md, `emscripten-toolchain`: a web configure must leave the
# desktop build untouched, and a documented override must actually work. The
# defaults used to be set with FORCE, so `-DFE_BUILD_TESTS=ON` or
# `-DFE_INSTALL=ON` on the command line was silently rewritten back to OFF --
# the opposite of what docs/adr/0073-emscripten-toolchain.md promises. A desktop
# build cannot observe any of that (it never takes the web path), so the pure
# function is driven here instead.
#
# Run by tests/CMakeLists.txt:
#   cmake -DFE_WEB_DEFAULTS_CMAKE=<path> -DFE_SETTINGS_CMAKE=<path> \
#         -DTOOLCHAIN_CMAKE=<path> -P cmake/tests/test_web_build_defaults.cmake

if(NOT DEFINED FE_WEB_DEFAULTS_CMAKE OR NOT EXISTS "${FE_WEB_DEFAULTS_CMAKE}")
  message(FATAL_ERROR "FE_WEB_DEFAULTS_CMAKE must point at cmake/FEWebDefaults.cmake")
endif()
if(NOT DEFINED FE_SETTINGS_CMAKE OR NOT EXISTS "${FE_SETTINGS_CMAKE}")
  message(FATAL_ERROR "FE_SETTINGS_CMAKE must point at cmake/FESettings.cmake")
endif()
if(NOT DEFINED TOOLCHAIN_CMAKE OR NOT EXISTS "${TOOLCHAIN_CMAKE}")
  message(FATAL_ERROR "TOOLCHAIN_CMAKE must point at cmake/toolchains/emscripten.cmake")
endif()

include("${FE_WEB_DEFAULTS_CMAKE}")

set(_options FE_BUILD_EDITOR FE_BUILD_TESTS FE_BUILD_BENCHMARKS FE_INSTALL FE_USE_SYSTEM_DEPS)

# An option a test leaves behind in the cache would make the next case lie.
foreach(_option IN LISTS _options)
  unset(${_option} CACHE)
  unset(${_option})
endforeach()

# Case 1: a configure that sets nothing takes every web default.
fe_web_build_defaults()
foreach(_option IN LISTS _options)
  if(NOT ${_option} STREQUAL "OFF")
    message(FATAL_ERROR "${_option} defaults to '${${_option}}', expected OFF")
  endif()
endforeach()
if(NOT CMAKE_EXECUTABLE_SUFFIX STREQUAL ".js")
  message(FATAL_ERROR "CMAKE_EXECUTABLE_SUFFIX is '${CMAKE_EXECUTABLE_SUFFIX}', expected .js")
endif()
message(STATUS "  web defaults apply when unset: ok")

# Case 2: a `-DFE_BUILD_TESTS=ON` cache entry is a caller decision, not a default,
# and must survive. This is the case FORCE broke.
foreach(_option IN LISTS _options)
  unset(${_option} CACHE)
  unset(${_option})
endforeach()
set(FE_BUILD_TESTS
    ON
    CACHE BOOL "caller override"
)
set(FE_INSTALL
    ON
    CACHE BOOL "caller override"
)
fe_web_build_defaults()
if(NOT FE_BUILD_TESTS STREQUAL "ON")
  message(FATAL_ERROR "fe_web_build_defaults() overrode a caller's FE_BUILD_TESTS=ON")
endif()
if(NOT FE_INSTALL STREQUAL "ON")
  message(FATAL_ERROR "fe_web_build_defaults() overrode a caller's FE_INSTALL=ON")
endif()
if(NOT FE_BUILD_EDITOR STREQUAL "OFF")
  message(FATAL_ERROR "an option the caller left unset lost its web default")
endif()
message(STATUS "  caller overrides survive: ok")

# Case 3: the desktop configure never calls the function, so the web defaults and
# the .js suffix cannot leak into a desktop build.
file(READ "${FE_SETTINGS_CMAKE}" _settings)
string(FIND "${_settings}" "fe_web_build_defaults" _found)
if(NOT _found EQUAL -1)
  message(FATAL_ERROR "cmake/FESettings.cmake calls fe_web_build_defaults(); the desktop build must not take the web defaults")
endif()
string(FIND "${_settings}" "CMAKE_EXECUTABLE_SUFFIX" _found)
if(NOT _found EQUAL -1)
  message(FATAL_ERROR "cmake/FESettings.cmake sets CMAKE_EXECUTABLE_SUFFIX; the desktop build must not take the web suffix")
endif()

file(READ "${TOOLCHAIN_CMAKE}" _toolchain)
string(FIND "${_toolchain}" "fe_web_build_defaults()" _found)
if(_found EQUAL -1)
  message(FATAL_ERROR "the Emscripten toolchain does not apply the web defaults")
endif()
message(STATUS "  desktop configure stays untouched: ok")

message(STATUS "web build defaults: applied once, overridable, desktop-clean")
