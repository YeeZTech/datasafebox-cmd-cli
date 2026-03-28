include(FindPackageHandleStandardArgs)

find_path(YCrypto_INCLUDE_DIR
    NAMES core/byte.h crypto/stdeth.h toolkit/sealer.h toolkit/terminus.h
    DOC "Directory containing YCrypto headers"
)

find_library(YCrypto_CORE_LIBRARY
    NAMES ycrypto_core
    DOC "Path to libycrypto_core"
)

find_library(YCrypto_STDETH_LIBRARY
    NAMES ycrypto_stdeth
    DOC "Path to libycrypto_stdeth"
)

find_library(YCrypto_TOOLKIT_LIBRARY
    NAMES ycrypto_toolkit
    DOC "Path to libycrypto_toolkit"
)

find_package_handle_standard_args(YCrypto
    REQUIRED_VARS
        YCrypto_INCLUDE_DIR
        YCrypto_CORE_LIBRARY
        YCrypto_STDETH_LIBRARY
        YCrypto_TOOLKIT_LIBRARY
)

if(YCrypto_FOUND AND NOT TARGET YCrypto::core)
    add_library(YCrypto::core UNKNOWN IMPORTED)
    set_target_properties(YCrypto::core PROPERTIES
        IMPORTED_LOCATION "${YCrypto_CORE_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${YCrypto_INCLUDE_DIR}"
    )
endif()

if(YCrypto_FOUND AND NOT TARGET YCrypto::stdeth)
    add_library(YCrypto::stdeth UNKNOWN IMPORTED)
    set_target_properties(YCrypto::stdeth PROPERTIES
        IMPORTED_LOCATION "${YCrypto_STDETH_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${YCrypto_INCLUDE_DIR}"
    )
endif()

if(YCrypto_FOUND AND NOT TARGET YCrypto::toolkit)
    add_library(YCrypto::toolkit UNKNOWN IMPORTED)
    set_target_properties(YCrypto::toolkit PROPERTIES
        IMPORTED_LOCATION "${YCrypto_TOOLKIT_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${YCrypto_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(
    YCrypto_INCLUDE_DIR
    YCrypto_CORE_LIBRARY
    YCrypto_STDETH_LIBRARY
    YCrypto_TOOLKIT_LIBRARY
)
