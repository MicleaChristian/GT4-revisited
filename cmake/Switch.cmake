# Nintendo Switch homebrew (docs/SWITCH.md): built with devkitPro's devkitA64 and libnx
# (-DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake), as switch/build.sh does. Makes gt4r.nro.
#
# Included twice from CMakeLists.txt: before the targets (GT4R_SWITCH_STAGE = setup) and after them (targets).

if(GT4R_SWITCH_STAGE STREQUAL "setup")
  # newlib declares strnlen, O_CLOEXEC and the like only with its extensions on.
  add_compile_definitions(_GNU_SOURCE)
  # The command-line tools and the tests are for the computer the game is built on.
  set(GT4R_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
  set(GT4R_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  # Two renderers (docs/SWITCH.md): the engine's OpenGL ES 3.0 one on Mesa, and SDL_GPU on deko3d, the driver
  # switch/sdl adds to SDL's Switch port.
  set(GT3R_GLES ON CACHE BOOL "" FORCE)

  # The Switch port's own release number, after the game's version (the game shows "0.2.0-nx1.0") and in the Homebrew Menu.
  set(GT4R_SWITCH_VERSION "1.1" CACHE STRING "The Switch port's release number")
  set(GT4R_VERSION_SUFFIX "-nx${GT4R_SWITCH_VERSION}" CACHE STRING "Suffix for builds that are not releases, e.g. -dev (empty for releases)")

  option(GT4R_SWITCH_THROW_TRACE "Switch test builds: log where each C++ exception is thrown from" OFF)
  if(GT4R_SWITCH_THROW_TRACE)
    add_compile_definitions(GT4R_SWITCH_THROW_TRACE)
    add_compile_options(-fno-omit-frame-pointer)
  endif()

  # The shared engine's changes for the Switch (switch/engine-switch.patch), put on the submodule's
  # files when they are not there yet. The submodule's commit stays the one this repository pins.
  find_package(Git REQUIRED)
  set(_switch_patch ${CMAKE_SOURCE_DIR}/switch/engine-switch.patch)
  execute_process(COMMAND ${GIT_EXECUTABLE} apply --reverse --check ${_switch_patch}
                  WORKING_DIRECTORY ${GT3R_DIR} RESULT_VARIABLE _switch_patched OUTPUT_QUIET ERROR_QUIET)
  if(NOT _switch_patched EQUAL 0)
    execute_process(COMMAND ${GIT_EXECUTABLE} apply --whitespace=nowarn ${_switch_patch}
                    WORKING_DIRECTORY ${GT3R_DIR} RESULT_VARIABLE _switch_apply)
    if(NOT _switch_apply EQUAL 0)
      message(FATAL_ERROR "switch/engine-switch.patch does not apply to ${GT3R_DIR}: "
                          "the engine moved; bring the patch up to date")
    endif()
    message(STATUS "Applied switch/engine-switch.patch to the engine")
  endif()
  return()
endif()

# --- after the targets ------------------------------------------------------------------------
# rename() on the Switch does not replace a file that is there; src/gt4r/app/switch_platform.cpp
# stands in for it (saves are written beside the old file and renamed over it).
# chmod and fchmod are not there at all, and the C++ library's file copy calls them: they do nothing.
target_link_options(gt4r PRIVATE -Wl,--wrap=rename -Wl,--wrap=chmod -Wl,--wrap=fchmod)
if(GT4R_SWITCH_THROW_TRACE)
  target_link_options(gt4r PRIVATE -Wl,--wrap=__cxa_throw)
endif()
# The engine's shaders as deko3d modules (switch/compile_shaders.py makes the file).
target_sources(gt4r PRIVATE ${CMAKE_SOURCE_DIR}/switch/shaders/gt3r_dksh.cpp)
# (deko3d's checking build, as SDL was built with: switch/build.sh's GT4R_DEKO3D_DEBUG.)
option(GT4R_SWITCH_DEKO3D_DEBUG "Switch test builds: link deko3d's checking build" OFF)
if(GT4R_SWITCH_DEKO3D_DEBUG)
  set(_deko3d deko3dd)
else()
  set(_deko3d deko3d)
endif()
target_link_libraries(gt4r PRIVATE -Wl,--start-group EGL GLESv2 glapi drm_nouveau ${_deko3d} nx m -Wl,--end-group)

# gt4r.nro, with the title, author and version the Homebrew Menu shows.
set(GT4R_SWITCH_AUTHOR "GT4 Revisited contributors" CACHE STRING "Author shown in the Homebrew Menu")
# (the title the Homebrew Menu shows, and the .nro's name: the Gran Turismo 4 Spec II release is "GT4 Revisited Spec II",
# gt4specii.nro; the program is the same, it plays every disc it knows)
set(GT4R_SWITCH_TITLE "GT4 Revisited" CACHE STRING "Title shown in the Homebrew Menu")
set(GT4R_SWITCH_NRO "gt4r" CACHE STRING "The .nro's name, without .nro")
find_program(GT4R_NACPTOOL nacptool HINTS $ENV{DEVKITPRO}/tools/bin /opt/devkitpro/tools/bin REQUIRED)
find_program(GT4R_ELF2NRO elf2nro HINTS $ENV{DEVKITPRO}/tools/bin /opt/devkitpro/tools/bin REQUIRED)
# (the icon the home menu shows: a 256x256 JPEG; GT4R_SWITCH_ICON for one of your own)
set(GT4R_SWITCH_ICON "${CMAKE_SOURCE_DIR}/packaging/switch_icon.jpg" CACHE FILEPATH "The NRO's icon, a 256x256 JPEG")
set(_nro_icon)
if(EXISTS ${GT4R_SWITCH_ICON})
  set(_nro_icon --icon=${GT4R_SWITCH_ICON})
endif()
add_custom_command(TARGET gt4r POST_BUILD
  COMMAND ${GT4R_NACPTOOL} --create "${GT4R_SWITCH_TITLE}" "${GT4R_SWITCH_AUTHOR}" "${GT4R_SWITCH_VERSION}" ${CMAKE_BINARY_DIR}/gt4r.nacp
  COMMAND ${GT4R_ELF2NRO} $<TARGET_FILE:gt4r> ${CMAKE_BINARY_DIR}/${GT4R_SWITCH_NRO}.nro --nacp=${CMAKE_BINARY_DIR}/gt4r.nacp ${_nro_icon}
  COMMENT "Building ${GT4R_SWITCH_NRO}.nro"
  VERBATIM)
