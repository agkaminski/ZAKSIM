foreach(NAME z180 devices zak181 zakos)
	add_executable(test_${NAME} test_${NAME}.c)
	target_compile_options(test_${NAME} PRIVATE -Wall -Wextra)
	target_link_libraries(test_${NAME} PRIVATE machine)
endforeach()

add_test(NAME z180 COMMAND test_z180)
add_test(NAME devices COMMAND test_devices)
add_test(NAME zak181 COMMAND test_zak181 ${CMAKE_CURRENT_SOURCE_DIR}/zak181/demo.bin)

set(ZAKSIM_ZAKOS_DIR "" CACHE PATH "Directory of ZAKOS that was built, instead of the included binaries")
if(ZAKSIM_ZAKOS_DIR)
	add_test(NAME zakos COMMAND test_zakos
		${ZAKSIM_ZAKOS_DIR}/bootloader/bootloader.bin
		${ZAKSIM_ZAKOS_DIR}/kernel/kernel.bin
		${ZAKSIM_ZAKOS_DIR}/usr/init/init.bin
		${ZAKSIM_ZAKOS_DIR}/rootfs/BOOT/INIT.INI
		${ZAKSIM_ZAKOS_DIR}/usr/zesh/zesh.bin
		${ZAKSIM_ZAKOS_DIR}/usr/hello/hello.bin)
else()
	set(ZAKOS ${CMAKE_CURRENT_SOURCE_DIR}/zakos)
	add_test(NAME zakos COMMAND test_zakos ${ZAKOS}/bootloader.bin ${ZAKOS}/kernel.bin
		${ZAKOS}/init.bin ${ZAKOS}/init.ini ${ZAKOS}/zesh.bin ${ZAKOS}/hello.bin)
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
