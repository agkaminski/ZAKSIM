cmake_minimum_required(VERSION 3.16)
project(zaksim C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
	set(CMAKE_BUILD_TYPE Release)
endif()

option(ZAKSIM_GUI "Build the windows, with SDL3 and Dear ImGui" ON)

set(FONT_ROM ${CMAKE_CURRENT_SOURCE_DIR}/rom/font.bin)
set(FONT_C ${CMAKE_CURRENT_BINARY_DIR}/font_rom.c)
add_custom_command(
	OUTPUT ${FONT_C}
	COMMAND ${CMAKE_COMMAND} -DINPUT=${FONT_ROM} -DOUTPUT=${FONT_C}
		-P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/font.cmake
	DEPENDS ${FONT_ROM} cmake/font.cmake
	VERBATIM
)

# Everything but the user interface
add_library(machine STATIC
	src/ay.c
	src/cf.c
	src/debug.c
	src/disasm.c
	src/fdc.c
	src/image.c
	src/keyboard.c
	src/machine.c
	src/pio.c
	src/serial.c
	src/state.c
	src/vga.c
	src/z180.c
	src/z180_io.c
	${FONT_C}
)
target_include_directories(machine PUBLIC src)

# A saved state is a copy of structures, so it depends on headers that define them
set(LAYOUT)
foreach(NAME ay cf fdc image keyboard machine pio serial vga z180)
	set(HEADER ${CMAKE_CURRENT_SOURCE_DIR}/src/${NAME}.h)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${HEADER})
	file(SHA256 ${HEADER} SUM)
	string(APPEND LAYOUT ${SUM})
endforeach()
string(SHA256 LAYOUT "${LAYOUT}")
set_property(SOURCE src/state.c APPEND PROPERTY COMPILE_DEFINITIONS STATE_LAYOUT="${LAYOUT}")
target_compile_options(machine PRIVATE -Wall -Wextra)

add_executable(zaksim src/main.c)
target_compile_options(zaksim PRIVATE -Wall -Wextra)
target_link_libraries(zaksim PRIVATE machine)

if(ZAKSIM_GUI)
	enable_language(CXX)
	include(cmake/gui.cmake)
endif()

include(CTest)
if(BUILD_TESTING)
	add_subdirectory(tests)
endif()
