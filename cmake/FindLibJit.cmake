# Distributed under the OSI-approved BSD 3-Clause License.
# Finds GNU LibJIT and defines LibJit::LibJit.

include(FindPackageHandleStandardArgs)

find_path(LibJit_INCLUDE_DIR
    NAMES jit/jit.h
    HINTS /usr/local/include
)

find_library(LibJit_LIBRARY
    NAMES jit
    HINTS /usr/local/lib64 /usr/local/lib
)

find_package_handle_standard_args(LibJit
    REQUIRED_VARS LibJit_LIBRARY LibJit_INCLUDE_DIR
)

if(LibJit_FOUND AND NOT TARGET LibJit::LibJit)
    add_library(LibJit::LibJit UNKNOWN IMPORTED)
    set_target_properties(LibJit::LibJit PROPERTIES
        IMPORTED_LOCATION "${LibJit_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${LibJit_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(LibJit_INCLUDE_DIR LibJit_LIBRARY)
