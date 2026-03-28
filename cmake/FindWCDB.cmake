include(FindPackageHandleStandardArgs)

find_path(WCDB_INCLUDE_DIR
    NAMES WCDB/WCDBCpp.h
    DOC "Directory containing WCDB headers"
)

find_library(WCDB_LIBRARY
    NAMES WCDB libWCDB
    DOC "Path to the WCDB library"
)

find_package_handle_standard_args(WCDB
    REQUIRED_VARS WCDB_INCLUDE_DIR WCDB_LIBRARY
)

if(WCDB_FOUND AND NOT TARGET WCDB::WCDB)
    add_library(WCDB::WCDB UNKNOWN IMPORTED)
    set_target_properties(WCDB::WCDB PROPERTIES
        IMPORTED_LOCATION "${WCDB_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${WCDB_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(WCDB_INCLUDE_DIR WCDB_LIBRARY)
