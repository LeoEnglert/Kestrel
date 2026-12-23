/* RSA-3072 PKCS#1 v1.5 SHA-256 verification (see rsa.h). Montgomery
 * arithmetic on 32-bit limbs; the encoded message is rebuilt and compared
 * as a whole (no parsing of the decrypted block). */
#include "verifier/rsa.h"

#include <string.h>

#define L (KV_RSA_BYTES / 4) /* limbs */

typedef uint32_t big[L];

static void from_be(big x, const uint8_t *b)
{
    for (int i = 0; i < L; i++) {
        const uint8_t *p = b + KV_RSA_BYTES - 4 - 4 * i;
        x[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    }
}

static void to_be(uint8_t *b, const big x)
{
    for (int i = 0; i < L; i++) {
        uint8_t *p = b + KV_RSA_BYTES - 4 - 4 * i;
        p[0] = (uint8_t)(x[i] >> 24), p[1] = (uint8_t)(x[i] >> 16), p[2] = (uint8_t)(x[i] >> 8), p[3] = (uint8_t)x[i];
    }
}

static int cmp(const big a, const big b)
{
    for (int i = L - 1; i >= 0; i--)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

/* x -= n; returns the borrow */
static uint32_t sub(big x, const big n)
{
    uint64_t borrow = 0;
    for (int i = 0; i < L; i++) {
        uint64_t d = (uint64_t)x[i] - n[i] - borrow;
        x[i] = (uint32_t)d;
        borrow = (d >> 63) & 1;
    }
    return (uint32_t)borrow;
}

/* r = a * b * R^-1 mod n (CIOS), a, b < n */
static void mont_mul(big r, const big a, const big b, const big n, uint32_t n0inv)
{
    uint32_t t[L + 2] = {0};
    for (int i = 0; i < L; i++) {
        uint64_t c = 0;
        for (int j = 0; j < L; j++) {
            c += (uint64_t)t[j] + (uint64_t)a[j] * b[i];
            t[j] = (uint32_t)c;
            c >>= 32;
        }
        c += t[L];
        t[L] = (uint32_t)c;
        t[L + 1] = (uint32_t)(c >> 32);
        uint32_t m = t[0] * n0inv;
        c = (uint64_t)t[0] + (uint64_t)m * n[0];
        c >>= 32;
        for (int j = 1; j < L; j++) {
            c += (uint64_t)t[j] + (uint64_t)m * n[j];
            t[j - 1] = (uint32_t)c;
            c >>= 32;
        }
        c += t[L];
        t[L - 1] = (uint32_t)c;
        t[L] = t[L + 1] + (uint32_t)(c >> 32);
    }
    memcpy(r, t, sizeof(big));
    if (t[L] || cmp(r, n) >= 0) sub(r, n);
}

static const uint8_t DIGEST_INFO[19] = { 0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
                                         0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20 };

bool kv_rsa_verify_sha256(const uint8_t nb[KV_RSA_BYTES], const uint8_t digest[32], const uint8_t sigb[KV_RSA_BYTES])
{
    big n, s, one = {1}, r2 = {1}, x, sm;
    from_be(n, nb);
    from_be(s, sigb);
    if (!(n[0] & 1) || !(n[L - 1] >> 31) || cmp(s, n) >= 0) return false;
    /* -n^-1 mod 2^32 (Newton) */
    uint32_t inv = n[0];
    for (int i = 0; i < 5; i++) inv *= 2 - n[0] * inv;
    uint32_t n0inv = 0u - inv;
    /* R^2 mod n, R = 2^(32L): double 1 that many times */
    for (int i = 0; i < 2 * 32 * L; i++) {
        uint32_t carry = r2[L - 1] >> 31;
        for (int j = L - 1; j > 0; j--) r2[j] = r2[j] << 1 | r2[j - 1] >> 31;
        r2[0] <<= 1;
        if (carry || cmp(r2, n) >= 0) sub(r2, n);
    }
    /* s^65537 = (s^(2^16)) * s */
    mont_mul(sm, s, r2, n, n0inv);
    memcpy(x, sm, sizeof x);
    for (int i = 0; i < 16; i++) mont_mul(x, x, x, n, n0inv);
    mont_mul(x, x, sm, n, n0inv);
    mont_mul(x, x, one, n, n0inv);
    uint8_t em[KV_RSA_BYTES], want[KV_RSA_BYTES];
    to_be(em, x);
    /* 00 01 FF..FF 00 DigestInfo digest */
    size_t ps = KV_RSA_BYTES - 3 - sizeof DIGEST_INFO - 32;
    want[0] = 0, want[1] = 1;
    memset(want + 2, 0xff, ps);
    want[2 + ps] = 0;
    memcpy(want + 3 + ps, DIGEST_INFO, sizeof DIGEST_INFO);
    memcpy(want + 3 + ps + sizeof DIGEST_INFO, digest, 32);
    unsigned diff = 0;
    for (int i = 0; i < KV_RSA_BYTES; i++) diff |= em[i] ^ want[i];
    return diff == 0;
}
