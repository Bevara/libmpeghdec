cmake_minimum_required(VERSION 3.7)
project(Filters)

include(filters.cmake)

add_definitions(-fpic)

SET(LIBMPEGHDEC_SRC
        ${CMAKE_CURRENT_SOURCE_DIR}/dec_mpeghdec.c
)

# libmpeghdec.a as build_thirdparties.sh builds it: the Fraunhofer MPEG-H
# decoder, library only (no demo tools, no UI manager calls from the filter).
SET(LIBMPEGHDEC_LIBS
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/libmpeghdec.a
)

SET(LIBMPEGHDEC_INC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/include/mpeghdec
)

add_filter(libmpeghdec
        "${LIBMPEGHDEC_SRC}"
        "${LIBMPEGHDEC_LIBS}"
        []
        ""
        "${LIBMPEGHDEC_INC}"
        ""
        "1")
