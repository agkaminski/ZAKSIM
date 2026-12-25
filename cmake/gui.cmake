# The windows: SDL3 from the system or built from sources, Dear ImGui from sources.
# Local copies of sources can be used with FETCHCONTENT_SOURCE_DIR_SDL3 and FETCHCONTENT_SOURCE_DIR_IMGUI.
include(FetchContent)

find_package(SDL3 QUIET CONFIG)
if(NOT SDL3_FOUND)
	message(STATUS "SDL3 not found, it will be built from sources")
	set(SDL_SHARED OFF CACHE BOOL "" FORCE)
	set(SDL_STATIC ON CACHE BOOL "" FORCE)
	set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
	FetchContent_Declare(SDL3
		GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
		GIT_TAG release-3.4.22
		GIT_SHALLOW TRUE
	)
	FetchContent_MakeAvailable(SDL3)
endif()

# ImGui has no CMakeLists.txt, so this only downloads it
FetchContent_Declare(imgui
	GIT_REPOSITORY https://github.com/ocornut/imgui.git
	GIT_TAG v1.92.9b-docking
	GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)

add_library(imgui STATIC
	${imgui_SOURCE_DIR}/imgui.cpp
	${imgui_SOURCE_DIR}/imgui_draw.cpp
	${imgui_SOURCE_DIR}/imgui_tables.cpp
	${imgui_SOURCE_DIR}/imgui_widgets.cpp
	${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
	${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp
)
target_include_directories(imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_features(imgui PUBLIC cxx_std_17)
target_link_libraries(imgui PUBLIC SDL3::SDL3)

set(TTF ${CMAKE_CURRENT_SOURCE_DIR}/assets/DejaVuSansMono.ttf)
set(TTF_C ${CMAKE_CURRENT_BINARY_DIR}/gui_font.c)
add_custom_command(
	OUTPUT ${TTF_C}
	COMMAND ${CMAKE_COMMAND} -DINPUT=${TTF} -DOUTPUT=${TTF_C} -DNAME=gui_font
		-P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
	DEPENDS ${TTF} cmake/embed.cmake
	VERBATIM
)

target_sources(zaksim PRIVATE src/gui.cpp src/session.cpp src/panels.cpp src/panels_memory.cpp src/panels_io.cpp ${TTF_C})
target_compile_definitions(zaksim PRIVATE ZAKSIM_GUI)
target_link_libraries(zaksim PRIVATE imgui)
