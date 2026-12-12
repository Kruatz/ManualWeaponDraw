cmake_minimum_required(VERSION 3.21)

project(DAOManualDraw VERSION 1.0.0 LANGUAGES CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "DAOManualDraw must be built for 32-bit x86. Configure with a preset (release or debug).")
endif()

if(NOT DEFINED DAOLIB_DIR)
    message(FATAL_ERROR "Pass -DDAOLIB_DIR=<DAOLib source tree>")
endif()

set(DAO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(DAO_BUILD_PLUGINS OFF CACHE BOOL "" FORCE)
set(DAO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${DAOLIB_DIR}" "${CMAKE_BINARY_DIR}/daolib" EXCLUDE_FROM_ALL)

add_daolib_plugin(
    DAOManualDraw
    SOURCES src/Main.cpp
)

if(MSVC)
    target_compile_options(DAOManualDraw PRIVATE /W4 /utf-8 /permissive-)
    # only the .pdb file name in the DLL, not the build path
    target_link_options(DAOManualDraw PRIVATE "/PDBALTPATH:%_PDB%")
endif()
target_compile_features(DAOManualDraw PRIVATE cxx_std_20)
