# SPDX-License-Identifier: LGPL-2.1-or-later

project(ThumbnailProvider)

cmake_minimum_required(VERSION 2.6.0 FATAL_ERROR)

add_definitions(-D_UNICODE -D_CRT_SECURE_NO_WARNINGS)

#=================================================
#                  libzip
#=================================================

find_package(libzip CONFIG REQUIRED)

#=================================================
#                  FCStdThumbnail
#=================================================


include_directories(
    .
    ../../../
)

set(THUMBS_LIBS
    Shlwapi.lib
    libzip::zip
)

SET(THUMBS_SRCS
    ClassFactory.cpp
    ClassFactory.h
    Common.h
    FCConfig.h
    Main.cpp
    ThumbnailProvider.cpp
    ThumbnailProvider.def
    ThumbnailProvider.h
)

add_library(FCStdThumbnail SHARED ${THUMBS_SRCS})
target_link_libraries(FCStdThumbnail ${THUMBS_LIBS})
