// Read by Mbed TLS after its default config (MBEDTLS_USER_CONFIG_FILE, set in CMakeLists.txt).
#pragma once

// The DTLS-SRTP extension: WebRTC media keys come from the DTLS handshake (RFC 5764).
#define MBEDTLS_SSL_DTLS_SRTP
