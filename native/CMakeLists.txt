cmake_minimum_required(VERSION 3.18.1)
project(lame_mp3 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(BUILD_HOST_TEST "Build host C unit and concurrency tests" OFF)

set(LAME_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lame-3.100")
set(LAME_CONFIG_DIR "${CMAKE_CURRENT_SOURCE_DIR}/config")

set(LAME_SOURCES
    "${LAME_ROOT}/libmp3lame/VbrTag.c"
    "${LAME_ROOT}/libmp3lame/bitstream.c"
    "${LAME_ROOT}/libmp3lame/encoder.c"
    "${LAME_ROOT}/libmp3lame/fft.c"
    "${LAME_ROOT}/libmp3lame/gain_analysis.c"
    "${LAME_ROOT}/libmp3lame/id3tag.c"
    "${LAME_ROOT}/libmp3lame/lame.c"
    "${LAME_ROOT}/libmp3lame/newmdct.c"
    "${LAME_ROOT}/libmp3lame/presets.c"
    "${LAME_ROOT}/libmp3lame/psymodel.c"
    "${LAME_ROOT}/libmp3lame/quantize.c"
    "${LAME_ROOT}/libmp3lame/quantize_pvt.c"
    "${LAME_ROOT}/libmp3lame/reservoir.c"
    "${LAME_ROOT}/libmp3lame/set_get.c"
    "${LAME_ROOT}/libmp3lame/tables.c"
    "${LAME_ROOT}/libmp3lame/takehiro.c"
    "${LAME_ROOT}/libmp3lame/util.c"
    "${LAME_ROOT}/libmp3lame/vbrquantize.c"
    "${LAME_ROOT}/libmp3lame/version.c"
)

add_library(lame_static STATIC ${LAME_SOURCES})
target_include_directories(lame_static
    PUBLIC "${LAME_ROOT}/include"
    PRIVATE "${LAME_CONFIG_DIR}" "${LAME_ROOT}/libmp3lame"
)
target_compile_definitions(lame_static PRIVATE
    HAVE_CONFIG_H
    $<$<CONFIG:Release>:NDEBUG>
)
target_compile_options(lame_static PRIVATE
    -O3
    -fPIC
    -fvisibility=hidden
    -fno-strict-aliasing
    -ffunction-sections
    -fdata-sections
    -Wno-unused-parameter
    -Wno-sign-compare
    -Wno-deprecated-non-prototype
    -Wno-tautological-pointer-compare
    -Wno-absolute-value
    -Wno-shift-negative-value
)

add_library(lame_mp3_core STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/jni/lame_mp3_core.c"
)
target_include_directories(lame_mp3_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/jni"
)
target_link_libraries(lame_mp3_core PUBLIC lame_static)
target_compile_definitions(lame_mp3_core PRIVATE
    $<$<CONFIG:Release>:NDEBUG>
)
target_compile_options(lame_mp3_core PRIVATE
    -O3
    -fPIC
    -fvisibility=hidden
    -ffunction-sections
    -fdata-sections
    -Wall
    -Wextra
    -Werror
    -Wshadow
    -Wformat=2
)

if(ANDROID)
    find_library(ANDROID_LOG_LIB log REQUIRED)

    add_library(lame_mp3 SHARED
        "${CMAKE_CURRENT_SOURCE_DIR}/jni/lame_mp3_jni.c"
    )
    target_link_libraries(lame_mp3 PRIVATE
        lame_mp3_core
        m
        ${ANDROID_LOG_LIB}
    )
    target_compile_definitions(lame_mp3 PRIVATE
        $<$<CONFIG:Release>:NDEBUG>
    )
    target_compile_options(lame_mp3 PRIVATE
        -O3
        -fPIC
        -fvisibility=hidden
        -ffunction-sections
        -fdata-sections
        -Wall
        -Wextra
        -Werror
        -Wshadow
        -Wformat=2
    )
    target_link_options(lame_mp3 PRIVATE
        -Wl,--gc-sections
        -Wl,--exclude-libs,ALL
    )
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        target_link_options(lame_mp3 PRIVATE
            -Wl,-z,max-page-size=16384
        )
    endif()
endif()

if(BUILD_HOST_TEST)
    find_package(Threads REQUIRED)

    add_executable(lame_host_test
        "${CMAKE_CURRENT_SOURCE_DIR}/test/lame_host_test.c"
    )
    target_link_libraries(lame_host_test PRIVATE
        lame_mp3_core
        m
        Threads::Threads
    )
    target_compile_options(lame_host_test PRIVATE
        -O2
        -Wall
        -Wextra
        -Werror
    )
endif()
