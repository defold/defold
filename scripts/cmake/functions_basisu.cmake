# The offline encoder handles both formats. Each runtime decodes only its own.
function(defold_configure_basisu library scope platform)
  set(_encoder "$<STREQUAL:${library},basis_encoder>")
  set(_xuastc "$<NOT:$<STREQUAL:${library},basis_transcoder>>")
  # BasisU requires Zstd for the offline encoder, including KTX2 imports.
  target_compile_definitions(${library} ${scope}
    BASISD_SUPPORT_UASTC=$<NOT:$<STREQUAL:${library},basis_transcoder_xuastc>>
    BASISD_SUPPORT_UASTC_HDR=${_encoder}
    BASISD_SUPPORT_XUASTC=${_xuastc} BASISD_SUPPORT_XUASTC_PACK_NONE=${_xuastc}
    BASISD_SUPPORT_XUASTC_ARITH=0
    BASISD_SUPPORT_KTX2=1 BASISD_SUPPORT_KTX2_ZSTD=${_encoder})
  if(library STREQUAL "basis_encoder")
    if(platform MATCHES "^(x86_64-win32|x86_64-macos)$")
      target_compile_definitions(${library} ${scope} BASISU_SUPPORT_SSE=1)
    else()
      target_compile_definitions(${library} ${scope} BASISU_SUPPORT_SSE=0)
    endif()
  endif()
endfunction()

# Import by path so an old dlib-built archive in SDK/lib cannot shadow SDK/ext/lib.
function(defold_import_basisu library platform)
  if(TARGET ${library})
    return()
  endif()

  set(_path "${DEFOLD_SDK_ROOT}/ext/lib/${platform}/${CMAKE_STATIC_LIBRARY_PREFIX}${library}${CMAKE_STATIC_LIBRARY_SUFFIX}")
  defold_import_external(${library} "${_path}")
  set_target_properties(${library} PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${DEFOLD_SDK_ROOT}/ext/include"
    INTERFACE_COMPILE_FEATURES cxx_std_17)
  defold_configure_basisu(${library} INTERFACE "${platform}")
endfunction()
