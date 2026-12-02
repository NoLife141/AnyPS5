include(FetchContent)
set(ZSTD_BUILD_PROGRAMS OFF)
set(ZSTD_BUILD_SHARED OFF)
set(ZSTD_BUILD_STATIC ON)
set(ZSTD_BUILD_TESTS OFF)
set(ZSTD_LEGACY_SUPPORT OFF)
set(ZSTD_USE_STATIC_RUNTIME ON)
FetchContent_Declare(zstd
    URL https://github.com/meta/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz
    URL_HASH SHA256=eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3
    TLS_VERIFY TRUE
    SOURCE_SUBDIR build/cmake
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(zstd)
set_target_properties(libzstd_static PROPERTIES AUTOMOC OFF)

target_sources(anykyty-agent PRIVATE
    native/archive_windows.cpp
    native/archive/btrfs.cpp
)
target_link_libraries(anykyty-agent PRIVATE libzstd_static CldApi Shell32)
target_compile_definitions(anykyty-agent PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)

if(TARGET Qt6::BundledZLIB AND TARGET Qt6::ZlibPrivate)
    target_link_libraries(anykyty-agent PRIVATE Qt6::BundledZLIB Qt6::ZlibPrivate)
    target_compile_definitions(anykyty-agent PRIVATE ANYKYTY_ARCHIVE_ZLIB=1)
else()
    set(ZLIB_USE_STATIC_LIBS TRUE)
    find_package(ZLIB QUIET)
    if(ZLIB_FOUND)
        target_link_libraries(anykyty-agent PRIVATE ZLIB::ZLIB)
        target_compile_definitions(anykyty-agent PRIVATE ANYKYTY_ARCHIVE_ZLIB=1)
    endif()
endif()
