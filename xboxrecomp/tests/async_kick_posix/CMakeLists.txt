cmake_minimum_required(VERSION 3.20)
project(async_kick_posix_test C)
# RECOMP_ASYNC_KICK: what the guest and the executor each do to the flush bit,
# the event D3D sleeps on, the fence word and DMA_GET.
if(WIN32)
    message(FATAL_ERROR "The synthetic guest image is loaded the POSIX way")
endif()
set(CMAKE_C_STANDARD 11)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_subdirectory(../.. runtime)

# The guest window needs an XBE header to map; the synthetic one is enough.
set(TEST_XBE ${CMAKE_CURRENT_BINARY_DIR}/test.xbe)
add_custom_command(OUTPUT ${TEST_XBE}
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/conformance/mkxbe.py ${TEST_XBE}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/conformance/mkxbe.py)
add_custom_target(async_kick_posix_xbe ALL DEPENDS ${TEST_XBE})

add_executable(async_kick_posix_test test_main.c)
add_dependencies(async_kick_posix_test async_kick_posix_xbe)
target_include_directories(async_kick_posix_test PRIVATE
    ../../src/kernel ../../src)
target_link_libraries(async_kick_posix_test PRIVATE xboxrecomp)
enable_testing()
add_test(NAME async_kick_posix_test COMMAND async_kick_posix_test ${TEST_XBE})
