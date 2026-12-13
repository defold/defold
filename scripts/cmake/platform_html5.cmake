defold_log("platform_html5.cmake:")

if(NOT TARGET_PLATFORM MATCHES "^(wasm-web|wasm_pthread-web)$")
  message(FATAL_ERROR "platform_html5.cmake included for non-web TARGET_PLATFORM: ${TARGET_PLATFORM}")
endif()

# Common compile-time definitions (mirrors waf_dynamo for web)
target_compile_definitions(defold_sdk INTERFACE
  GL_ES_VERSION_2_0
  GOOGLE_PROTOBUF_NO_RTTI
  __STDC_LIMIT_MACROS
  DDF_EXPOSE_DESCRIPTORS
  DM_NO_SYSTEM_FUNCTION
  JC_TEST_NO_DEATH_TEST
  PTHREADS_DEBUG
  DM_HOSTFS=\"/node_vfs/\"
  DM_TEST_DLIB_HTTPCLIENT_NO_HOST_SERVER)

# Common compile options
target_compile_options(defold_sdk INTERFACE
  -Wall
  -fPIC
  -fno-exceptions
  $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
  -Wno-nontrivial-memcall
  -sDISABLE_EXCEPTION_CATCHING=1)

# Threading: wasm_pthread-web uses pthreads
set(_DEFOLD_WITH_PTHREAD OFF)
if(TARGET_PLATFORM STREQUAL "wasm_pthread-web")
  set(_DEFOLD_WITH_PTHREAD ON)
endif()

if(_DEFOLD_WITH_PTHREAD)
  target_compile_options(defold_sdk INTERFACE -pthread)
endif()

target_compile_options(defold_sdk INTERFACE
  "$<$<CONFIG:Debug>:-gseparate-dwarf>"
  "$<$<CONFIG:Debug>:-gsource-map>")
target_link_options(defold_sdk INTERFACE
  "$<$<CONFIG:Debug>:-gseparate-dwarf>"
  "$<$<CONFIG:Debug>:-gsource-map>")

# Link options base
set(_DEFOLD_INITIAL_MEMORY 33554432)
if(WITH_ASAN AND TARGET_PLATFORM MATCHES "^wasm")
  set(_DEFOLD_INITIAL_MEMORY 67108864)
endif()

set(_DEFOLD_EM_LINK_OPTS
  -Wno-warn-absolute-paths
  --emit-symbol-map
  -lidbfs.js
  -sDISABLE_EXCEPTION_CATCHING=1
  -sALLOW_UNIMPLEMENTED_SYSCALLS=0
  -sEXPORTED_RUNTIME_METHODS=["ccall","UTF8ToString","callMain","HEAPU8","stringToNewUTF8"]
  -sEXPORTED_FUNCTIONS=_main,_malloc,_free
  -sERROR_ON_UNDEFINED_SYMBOLS=1
  -sINITIAL_MEMORY=${_DEFOLD_INITIAL_MEMORY}
  -sMAX_WEBGL_VERSION=2
  -sGL_SUPPORT_AUTOMATIC_ENABLE_EXTENSIONS=0
  -sIMPORTED_MEMORY=1
  -sSTACK_SIZE=5MB
)

# Browser minimum versions; keep in sync with share/extender/build_input.yml.
if(_DEFOLD_WITH_PTHREAD)
  list(APPEND _DEFOLD_EM_LINK_OPTS
    -sMIN_FIREFOX_VERSION=79
    -sMIN_SAFARI_VERSION=150000
    -sMIN_CHROME_VERSION=75)
else()
  # dmloader.js requires Promise.finally and AbortController for optional WASM streaming.
  list(APPEND _DEFOLD_EM_LINK_OPTS
    -sMIN_FIREFOX_VERSION=58
    -sMIN_SAFARI_VERSION=110100
    -sMIN_CHROME_VERSION=66)
  # Emscripten 4.0.6's legacy browser lowering miscompiles float-to-int boundaries.
  # Keep this workaround until the SDK and browser baseline are updated.
  target_compile_options(defold_sdk INTERFACE -mno-nontrapping-fptoint)
endif()

# WebGPU support
if(WITH_WEBGPU)
  list(APPEND _DEFOLD_EM_LINK_OPTS
    -sUSE_WEBGPU
    -sGL_WORKAROUND_SAFARI_GETCONTEXT_BUG=0
    -sASYNCIFY
    -sWASM_BIGINT=1)
  # Note: ASYNCIFY_ADVISE etc. are opt-level dependent in waf; omitted here
endif()

# WASM output configuration
if(WITH_UBSAN)
  list(APPEND _DEFOLD_EM_LINK_OPTS -sASSERTIONS=1)
endif()
list(APPEND _DEFOLD_EM_LINK_OPTS -sWASM=1 -sALLOW_MEMORY_GROWTH=1)

if(_DEFOLD_WITH_PTHREAD)
  list(APPEND _DEFOLD_EM_LINK_OPTS -pthread)
  if(NOT DM_DISABLE_THREADS)
    # Startup can join the shared worker and both optional datastore workers before yielding to the browser.
    list(APPEND _DEFOLD_EM_LINK_OPTS -sPTHREAD_POOL_SIZE=3)
  endif()
endif()

if(WITH_ASAN AND TARGET_PLATFORM MATCHES "^wasm")
  target_compile_options(defold_sdk INTERFACE
    -fsanitize=address
    -fno-omit-frame-pointer
    -fsanitize-address-use-after-scope)
  target_compile_definitions(defold_sdk INTERFACE DM_SANITIZE_ADDRESS)
  target_link_options(defold_sdk INTERFACE
    -fsanitize=address
    -fno-omit-frame-pointer
    -fsanitize-address-use-after-scope)
endif()

if(WITH_UBSAN AND TARGET_PLATFORM MATCHES "^wasm")
  target_compile_options(defold_sdk INTERFACE -fsanitize=undefined)
  target_compile_definitions(defold_sdk INTERFACE DM_SANITIZE_UNDEFINED)
  target_link_options(defold_sdk INTERFACE -fsanitize=undefined)
endif()

target_link_options(defold_sdk INTERFACE ${_DEFOLD_EM_LINK_OPTS})
