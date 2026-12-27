cmake_minimum_required(VERSION 3.25)
project(super-star C ASM)

set(CMAKE_C_STANDARD 11)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# the first Python that has what the tools need: there may be others on the computer
function(has_packages RESULT PROGRAM)
  execute_process(COMMAND ${PROGRAM} -c "import numpy, yaml" RESULT_VARIABLE FAILED OUTPUT_QUIET ERROR_QUIET)
  if(FAILED)
    set(${RESULT} FALSE PARENT_SCOPE)
  endif()
endfunction()
find_program(Python3_EXECUTABLE NAMES python3 python NAMES_PER_DIR VALIDATOR has_packages)
if(NOT Python3_EXECUTABLE)
  message(FATAL_ERROR "No Python with the packages numpy and yaml was found. README.md says how to install them.")
endif()
message(STATUS "Python: ${Python3_EXECUTABLE}")
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)

# the right ROM in this folder, whatever its name
execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/rom.py
  OUTPUT_VARIABLE FOUND_ROM OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE NO_ROM ERROR_VARIABLE WHY)
if(NO_ROM)
  message(FATAL_ERROR "${WHY}")
endif()
file(TO_CMAKE_PATH "${FOUND_ROM}" ROM)

# The game's code as C. Made here and not by a build rule, because its files are only known then.
set(GEN "${CMAKE_SOURCE_DIR}/gen")
file(GLOB COVERAGE_FILES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/tests/coverage*.txt)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${COVERAGE_FILES} ${ROM}
  ${CMAKE_SOURCE_DIR}/config/super-star.yaml ${CMAKE_SOURCE_DIR}/tools/recomp.py ${CMAKE_SOURCE_DIR}/tools/disasm.py
  ${CMAKE_SOURCE_DIR}/tools/m65816.py ${CMAKE_SOURCE_DIR}/tools/bytecode.py ${CMAKE_SOURCE_DIR}/tools/rom.py)
execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/recomp.py ${GEN}
  RESULT_VARIABLE FAILED)
if(FAILED)
  message(FATAL_ERROR "tools/recomp.py failed")
endif()
include(${GEN}/files.cmake)
# what stands beside small rooms in the wide picture
add_custom_command(OUTPUT ${GEN}/scenery.bin
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/scenery.py ${GEN}/scenery.bin
  COMMAND ${CMAKE_COMMAND} -E touch ${GEN}/scenery.bin
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/scenery.py ${CMAKE_SOURCE_DIR}/tools/rooms.py ${CMAKE_SOURCE_DIR}/tools/walls.py ${CMAKE_SOURCE_DIR}/tools/rom.py ${ROM}
  VERBATIM)
# large, and all the work is in the functions it calls
set_source_files_properties(${GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "-O1;-Wno-unused-label")

add_executable(super-star
  runtime/main.c runtime/scpu.c runtime/sa1.c runtime/native.c runtime/ppu.c runtime/wide.c runtime/bars.c runtime/grow.c runtime/sound.c runtime/state.c runtime/settings.c
  runtime/apu/spc.c runtime/apu/dsp.c runtime/rom.S ${GEN_SOURCES})
target_include_directories(super-star PRIVATE runtime ${SDL2_INCLUDE_DIRS})
target_compile_options(super-star PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Wall;-Wno-unused-function>")
set_source_files_properties(runtime/rom.S PROPERTIES
  COMPILE_DEFINITIONS "ROM_FILE=\"${ROM}\";SCENERY_FILE=\"${GEN}/scenery.bin\"" OBJECT_DEPENDS "${ROM};${GEN}/scenery.bin")

option(STATIC_SDL "Link SDL2 statically" ON)
if(STATIC_SDL)
  string(REPLACE "-mwindows" "" SDL_LIBS "${SDL2_STATIC_LDFLAGS}")
  string(REPLACE "-lSDL2main" "" SDL_LIBS "${SDL_LIBS}")
  separate_arguments(SDL_LIBS)
  target_link_libraries(super-star PRIVATE -static ${SDL_LIBS})
else()
  target_link_libraries(super-star PRIVATE ${SDL2_LINK_LIBRARIES})
endif()

option(WIN32_GUI "Build as a Windows GUI app (no console window)" ON)
if(WIN32_GUI)
  target_link_options(super-star PRIVATE -mwindows)
else()
  add_executable(cputest tests/cputest.c runtime/apu/spc.c)      # see tools/cputest.py
  target_include_directories(cputest PRIVATE runtime ${GEN})
  target_compile_options(cputest PRIVATE -Wall -Wno-unused-function)
endif()
