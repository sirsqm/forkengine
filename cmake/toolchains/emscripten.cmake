# Emscripten toolchain for the Fork Engine web target.
#
# Configure the web build with:
#
#   cmake -S . -B build-web -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/emscripten.cmake
#   cmake --build build-web --parallel
#
# `emcmake cmake ...` is the alternative and is what CI uses
# (docs/adr/0073-emscripten-toolchain.md). This file exists because it is checked
# in and reviewable, and because the web build needs decisions that `emcmake`
# alone does not make (see below).
#
# What it does:
#   * selects the emscripten toolchain that ships inside emsdk, via the
#     EMSCRIPTEN_ROOT cache variable (defaults to $EMSDK/upstream/emscripten,
#     which emsdk's environment provides);
#   * makes the configure a *cross* configure to wasm32, which is what tells
#     CMake that the host's system libraries are not the target's;
#   * marks the target platform as web so cmake/FEPlatform.cmake defines
#     FE_PLATFORM_WEB (and not FE_PLATFORM_DESKTOP);
#   * turns the desktop-only build options off by default: the editor is a
#     desktop authoring tool with no business in a shipped game, the unit tests
#     exercise the desktop paths, and the benchmark gate is a CI tool. A web
#     configure may still override any of them, because the defaults are applied
#     only where the caller left the option unset (cmake/FEWebDefaults.cmake).
#
# What it deliberately does not do: it does not fetch or install emsdk. The ADR
# records that an automation run does not download emsdk (it is a large download
# and would consume a whole run's budget); the CI job installs and caches it.
# A configure without emsdk fails here, at the toolchain check, with a message
# that says so.

if(NOT DEFINED EMSCRIPTEN_ROOT)
  if(DEFINED ENV{EMSDK})
    set(EMSCRIPTEN_ROOT "$ENV{EMSDK}/upstream/emscripten")
  else()
    set(EMSCRIPTEN_ROOT "")
  endif()
endif()

if(NOT EXISTS "${EMSCRIPTEN_ROOT}/cmake/Modules/Platform/Emscripten.cmake")
  message(
    FATAL_ERROR
      "Emscripten not found (looked for \"${EMSCRIPTEN_ROOT}/cmake/Modules/Platform/Emscripten.cmake\").\n"
      "Install and activate emsdk, then configure again:\n"
      "  git clone https://github.com/emscripten-core/emsdk.git && cd emsdk\n"
      "  ./emsdk install latest && ./emsdk activate latest && source ./emsdk_env.sh\n"
      "Alternatively pass -DEMSCRIPTEN_ROOT=/path/to/emscripten."
  )
endif()

# Emscripten's platform module does the toolchain, sysroot, and ABI setup. It
# also sets CMAKE_SYSTEM_NAME to Emscripten, which is what fe_detect_platform()
# reads to classify the target as web.
include("${EMSCRIPTEN_ROOT}/cmake/Modules/Platform/Emscripten.cmake")

# The build-option defaults live in a pure function so a desktop-only test can
# drive them without emsdk: the web configure turns the editor, the unit tests,
# the benchmarks, the install rules, and system dependencies off, each only when
# the caller did not set it. A `-DFE_BUILD_TESTS=ON` on the command line still
# wins.
include("${CMAKE_CURRENT_LIST_DIR}/../FEWebDefaults.cmake")
fe_web_build_defaults()
