foreach(NAME z180 devices zak181 zakos)
	add_executable(test_${NAME} test_${NAME}.c)
	target_compile_options(test_${NAME} PRIVATE -Wall -Wextra)
	target_link_libraries(test_${NAME} PRIVATE machine)
endforeach()

add_test(NAME z180 COMMAND test_z180)
add_test(NAME devices COMMAND test_devices)
add_test(NAME zak181 COMMAND test_zak181 ${CMAKE_CURRENT_SOURCE_DIR}/zak181/demo.bin)

set(ZAKSIM_ZAKOS_DIR "" CACHE PATH "Directory of ZAKOS that was built, instead of the included binaries")
set(ZAKSIM_ZAKOS_FDC "82077aa" CACHE STRING "Floppy disk controller for this ZAKOS, 82077aa or pc8477b")
if(ZAKSIM_ZAKOS_DIR)
	add_test(NAME zakos COMMAND test_zakos
		${ZAKSIM_ZAKOS_DIR}/bootloader/bootloader.bin
		${ZAKSIM_ZAKOS_DIR}/kernel/kernel.bin
		${ZAKSIM_ZAKOS_DIR}/usr/init/init.bin
		${ZAKSIM_ZAKOS_DIR}/rootfs/BOOT/INIT.INI
		${ZAKSIM_ZAKOS_DIR}/usr/zesh/zesh.bin
		${ZAKSIM_ZAKOS_DIR}/usr/hello/hello.bin
		${ZAKSIM_ZAKOS_FDC})
else()
	set(ZAKOS ${CMAKE_CURRENT_SOURCE_DIR}/zakos)
	add_test(NAME zakos COMMAND test_zakos ${ZAKOS}/bootloader.bin ${ZAKOS}/kernel.bin
		${ZAKOS}/init.bin ${ZAKOS}/init.ini ${ZAKOS}/zesh.bin ${ZAKOS}/hello.bin)
	add_test(NAME zakos_pc8477b COMMAND test_zakos ${ZAKOS}/bootloader.bin ${ZAKOS}/kernel.bin
		${ZAKOS}/init.bin ${ZAKOS}/init.ini ${ZAKOS}/zesh.bin ${ZAKOS}/hello.bin pc8477b)
endif()

# Runs a CP/M program, for the Z80 instruction exerciser by Frank D. Cringle
add_executable(cpm cpm.c)
target_compile_options(cpm PRIVATE -Wall -Wextra)
target_link_libraries(cpm PRIVATE machine)

set(ZAKSIM_ZEXDOC "" CACHE FILEPATH "zexdoc.com")
if(ZAKSIM_ZEXDOC)
	foreach(PART RANGE 7)
		add_test(NAME zexdoc_${PART} COMMAND cpm ${ZAKSIM_ZEXDOC} ${PART} 8)
	endforeach()
endif()

# Exit codes for tests of software, the bootloader says that there is no disk
function(add_exit_test NAME CODE)
	add_test(NAME ${NAME} COMMAND sh -c "\"$@\"; test $? -eq ${CODE}" sh
		$<TARGET_FILE:zaksim> --headless --speed 0 --seconds 2 ${ARGN}
		${CMAKE_CURRENT_SOURCE_DIR}/zakos/bootloader.bin)
endfunction()
add_exit_test(expect_found 0 --expect NOTHING --expect Bootloader)
add_exit_test(expect_missing 3 --expect NOTHING)
add_exit_test(expect_failed 3 --expect initialisation --fail-on "Bootloader rev")
add_exit_test(expect_no_failure 0 --fail-on NOTHING)
add_exit_test(expect_breakpoint 3 --fail-on NOTHING --break 0000)
