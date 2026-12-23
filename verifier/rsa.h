/* RSA signature verification for signed programs (KST-46): RSA-3072,
 * PKCS#1 v1.5 with SHA-256, public exponent 65537. Verification only (the
 * private key never reaches the runtime; programs sign with `sign`). */
#ifndef KESTREL_VERIFIER_RSA_H
#define KESTREL_VERIFIER_RSA_H

#include <stdbool.h>
#include <stdint.h>

#define KV_RSA_BYTES 384 /* 3072-bit modulus */
#define KV_RSA_E 65537u

/* n: modulus, big-endian, exactly KV_RSA_BYTES with the top bit set, odd;
 * sig: big-endian, < n. True iff sig is a valid signature of the SHA-256
 * digest under (n, KV_RSA_E). */
bool kv_rsa_verify_sha256(const uint8_t n[KV_RSA_BYTES], const uint8_t digest[32], const uint8_t sig[KV_RSA_BYTES]);

#endif
