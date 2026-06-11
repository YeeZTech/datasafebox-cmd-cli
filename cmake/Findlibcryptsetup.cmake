include(FindPackageHandleStandardArgs)

find_path(libcryptsetup_INCLUDE_DIR
    NAMES libcryptsetup.h
    DOC "Directory containing libcryptsetup headers"
)

# Only accept the shared library: incomplete static archives (e.g. a hand-installed
# /usr/local/lib/libcryptsetup.a without its internal backend objects) fail at link time.
set(_libcryptsetup_orig_suffixes "${CMAKE_FIND_LIBRARY_SUFFIXES}")
set(CMAKE_FIND_LIBRARY_SUFFIXES .so)
find_library(libcryptsetup_LIBRARY
    NAMES cryptsetup
    DOC "Path to libcryptsetup shared library"
)
set(CMAKE_FIND_LIBRARY_SUFFIXES "${_libcryptsetup_orig_suffixes}")
unset(_libcryptsetup_orig_suffixes)

find_package_handle_standard_args(libcryptsetup
    REQUIRED_VARS libcryptsetup_INCLUDE_DIR libcryptsetup_LIBRARY
)

if(libcryptsetup_FOUND AND NOT TARGET libcryptsetup::libcryptsetup)
    add_library(libcryptsetup::libcryptsetup UNKNOWN IMPORTED)
    set_target_properties(libcryptsetup::libcryptsetup PROPERTIES
        IMPORTED_LOCATION "${libcryptsetup_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${libcryptsetup_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(libcryptsetup_INCLUDE_DIR libcryptsetup_LIBRARY)
