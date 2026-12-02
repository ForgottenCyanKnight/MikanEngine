#pragma once
// The resource container uses only AEAD and HKDF, never TLS/network protocols.
#define MBEDTLS_AES_C
#define MBEDTLS_GCM_C
#define MBEDTLS_BLOCK_CIPHER_C
#define MBEDTLS_MD_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_HKDF_C
#define MBEDTLS_HAVE_ASM
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#define MBEDTLS_AESNI_C
#endif
#if defined(__aarch64__) && defined(__linux__)
#define MBEDTLS_AESCE_C
#endif
