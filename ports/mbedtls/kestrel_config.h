/* mbedTLS on Kestrel (MBEDTLS_USER_CONFIG_FILE, after the default config):
 * no threads, no mbedTLS sockets or timers (programs bring their own, e.g.
 * curl), entropy from the runtime (getentropy -> WASI random_get). */
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_THREADING_C
#undef MBEDTLS_THREADING_PTHREAD
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#define MBEDTLS_PLATFORM_MS_TIME_ALT
