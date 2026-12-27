# Mbed TLS is built from thirdparty/mbedtls by the top-level CMakeLists.txt before libdatachannel.
# This module only reports that build to find_package(MbedTLS) calls in the dependencies (libsrtp).
if(TARGET mbedtls AND TARGET MbedTLS::MbedTLS)
  set(MbedTLS_FOUND TRUE)
  set(MBEDTLS_FOUND TRUE)
  set(MbedTLS_VERSION 3.6.8)
  set(MBEDTLS_INCLUDE_DIRS ${PROJECT_SOURCE_DIR}/thirdparty/mbedtls/include)
  set(MBEDTLS_LIBRARIES MbedTLS::MbedTLS)
else()
  set(MbedTLS_FOUND FALSE)
  if(MbedTLS_FIND_REQUIRED)
    message(FATAL_ERROR "Mbed TLS: add thirdparty/mbedtls before this find_package")
  endif()
endif()
