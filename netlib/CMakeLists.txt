# Cross-compiles Wiistero (Trystero 0.27.0 wire protocol) and its dependencies (mbedTLS, libdatachannel, libjuice, usrsctp)
# for the 3DS. The game's Makefile links the resulting static libraries; see tools/build_netlib.ps1 and netlib/README.md.
#
# netlib/wiistero is a checkout of the v0.27.0a3 tag (tools/build_netlib.ps1 clones it); its toolchain file is passed on the
# command line, so the checkout has to exist before CMake starts.
cmake_minimum_required(VERSION 3.21)
project(glimmerdeep_netlib LANGUAGES C CXX)

set(WIISTERO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WIISTERO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WIISTERO_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(WIISTERO_BUILD_HARDWARE_TEST OFF CACHE BOOL "" FORCE)
add_subdirectory(wiistero wiistero-build)
