# SDL2 headers of deps/ (2.32.10) over the system's runtime library, which has no -dev package here.
find_library(SDL2_SO NAMES SDL2 libSDL2-2.0.so.0 REQUIRED)
if(NOT TARGET SDL2::SDL2)
    add_library(SDL2::SDL2 SHARED IMPORTED GLOBAL)
    set_target_properties(SDL2::SDL2 PROPERTIES IMPORTED_LOCATION "${SDL2_SO}"
        INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/deps/include;${CMAKE_SOURCE_DIR}/deps/include/SDL2")
endif()
set(SDL2_FOUND TRUE)
