include_guard(GLOBAL)

set(CAE_HIGHS_ROOT
    "${CAE_3RDPARTY_ROOT}/highs"
    CACHE PATH
    "Installed HiGHS prefix"
)

set(_cae_highs_header "${CAE_HIGHS_ROOT}/include/highs/Highs.h")
set(_cae_highs_lib "${CAE_HIGHS_ROOT}/lib/highs.lib")
if(NOT EXISTS "${_cae_highs_lib}" AND EXISTS "${CAE_HIGHS_ROOT}/lib/libhighs.a")
    set(_cae_highs_lib "${CAE_HIGHS_ROOT}/lib/libhighs.a")
endif()

if(NOT EXISTS "${_cae_highs_header}" OR NOT EXISTS "${_cae_highs_lib}")
    message(FATAL_ERROR
        "HiGHS SDK not found under ${CAE_HIGHS_ROOT} (expected ${_cae_highs_header} and ${_cae_highs_lib}).")
endif()

add_library(CAE::HiGHS STATIC IMPORTED GLOBAL)
set_target_properties(CAE::HiGHS PROPERTIES
    IMPORTED_LOCATION "${_cae_highs_lib}"
    INTERFACE_INCLUDE_DIRECTORIES "${CAE_HIGHS_ROOT}/include/highs;${CAE_HIGHS_ROOT}/include"
    INTERFACE_COMPILE_DEFINITIONS "CAE_HAS_HIGHS=1"
)
