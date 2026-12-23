/* Verify-once cache (ADR-0011): sha-256(image) -> verified record.
 *
 * The verifier stays the source of truth; a record is only a cache of its
 * decision. A record is keyed by the SHA-256 of the whole image and carries
 * the verifier version and ABI version it was verified under, so a changed
 * verifier or ABI is a miss and the image is verified again. Records live in
 * a tamper-proof store owned by the OS (read-only system partition, write-
 * protected for all apps: security layer 5). This code provides the record
 * format and an append-only file with a hash chain (each record carries
 * SHA-256 of the previous chain value and its own data), which makes
 * truncation, reordering or rewriting of records detectable when the chain
 * root is kept elsewhere (e.g. in the signed system image); it cannot make
 * an attacker with write access to the store honest.
 *
 *   cache = kv_cache_open("/var/lib/kestrel/verified.cache");
 *   r = kv_verify_cached(cache, image, size);   // hash -> lookup -> verify
 *   image_id / records: kv_vrecord
 */
#ifndef KESTREL_CACHE_H
#define KESTREL_CACHE_H

#include "verifier/verifier.h"

/* ---- SHA-256 (FIPS 180-4) -------------------------------------------------- */
typedef struct kv_sha256 { uint32_t h[8], buf[16]; size_t len; uint64_t total; } kv_sha256;
void kv_sha256_init(kv_sha256 *s);
void kv_sha256_update(kv_sha256 *s, const void *data, size_t len);
void kv_sha256_final(kv_sha256 *s, uint8_t out[32]);
void kv_sha256_digest(const void *data, size_t len, uint8_t out[32]);

/* ---- verified record --------------------------------------------------------- */
typedef struct kv_vrecord {
    uint8_t sha256[32];     /* SHA-256 of the whole image file */
    uint32_t verifier_version; /* KV_VERIFIER_VERSION at verification time */
    uint16_t abi_version;   /* image's isolation ABI version */
    uint16_t format_minor;  /* image's container minor version */
    uint32_t flags;         /* 0 */
} kv_vrecord;
/* on disk: the 44-byte record followed by the 32-byte chain value
 * (SHA-256 of the previous chain value and this record) */
#define KV_VREC_DISK 76u

typedef struct kv_cache kv_cache;
/* Open (or create empty) a store; NULL on I/O or format error (corrupted or
 * inconsistent stores are refused, never partially trusted). */
kv_cache *kv_cache_open(const char *path);
void kv_cache_close(kv_cache *c);
/* Record count and the chain root (SHA-256 over all records so far). */
size_t kv_cache_count(const kv_cache *c);
void kv_cache_root(const kv_cache *c, uint8_t root[32]);
/* Exact hit: same digest and same verifier version. */
bool kv_cache_lookup(const kv_cache *c, const uint8_t sha256[32], uint32_t verifier_version,
                     kv_vrecord *out);
/* Append a record (duplicate digests are ignored); 0, -EIO, -ENOMEM. */
int kv_cache_put(kv_cache *c, const kv_vrecord *rec);
/* Verify an image in full (container + code) and produce its record.
 * KV_OK with *rec filled, else the verifier's or the parser's result. */
kv_result kv_verify_image(const uint8_t *file, size_t size, kv_vrecord *rec);
/* ADR-0011 step 3: hash, look up, on a miss verify and remember the result
 * (a cache that cannot be written still returns the verification result). */
kv_result kv_verify_cached(kv_cache *c, const uint8_t *file, size_t size, bool *was_cached);

#endif
