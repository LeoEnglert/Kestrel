/* Verify-once cache store (ADR-0011). TRUSTED CODE. Read cache.h first.
 *
 * File layout (little-endian):
 *   header 32 bytes: magic "KVRC", version 1, record count (u64), reserved 0
 *   records: 44 bytes kv_vrecord + 32 bytes chain value, appended in order
 * The whole store is validated on open (size, header, every chain link); a
 * store that fails validation is refused. The in-memory table is kept sorted
 * by digest for binary search. */
#include "verifier/cache.h"
#include "verifier/kxe.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAGIC 0x4352564bu /* "KVRC" */
#define HDR 32u

typedef struct kv_cache {
    FILE *f;
    kv_vrecord *recs;  /* sorted by sha256 */
    size_t n, cap;
    uint8_t root[32];
    bool writable;
} kv_cache;

/* ---- record encoding ------------------------------------------------------- */
static void enc_rec(const kv_vrecord *r, uint8_t *p) {
    memcpy(p, r->sha256, 32);
    for (int i = 0; i < 4; i++) p[32 + i] = (uint8_t)(r->verifier_version >> (8 * i));
    for (int i = 0; i < 2; i++) p[36 + i] = (uint8_t)(r->abi_version >> (8 * i));
    for (int i = 0; i < 2; i++) p[38 + i] = (uint8_t)(r->format_minor >> (8 * i));
    for (int i = 0; i < 4; i++) p[40 + i] = (uint8_t)(r->flags >> (8 * i));
}
static void dec_rec(const uint8_t *p, kv_vrecord *r) {
    memset(r, 0, sizeof *r);
    memcpy(r->sha256, p, 32);
    r->verifier_version = p[32] | p[33] << 8 | p[34] << 16 | (uint32_t)p[35] << 24;
    r->abi_version = (uint16_t)(p[36] | p[37] << 8);
    r->format_minor = (uint16_t)(p[38] | p[39] << 8);
    r->flags = p[40] | p[41] << 8 | p[42] << 16 | (uint32_t)p[43] << 24;
}
/* chain_i = SHA-256(chain_{i-1} || record_i) */
static void chain_step(const uint8_t prev[32], const uint8_t rec[44], uint8_t out[32]) {
    uint8_t buf[76];
    memcpy(buf, prev, 32);
    memcpy(buf + 32, rec, 44);
    kv_sha256_digest(buf, sizeof buf, out);
}

static int rec_cmp(const void *a, const void *b) {
    return memcmp(((const kv_vrecord *)a)->sha256, ((const kv_vrecord *)b)->sha256, 32);
}

static int rec_cmp_key(const void *key, const void *elem) {
    return memcmp(key, ((const kv_vrecord *)elem)->sha256, 32);
}

/* ---- store ----------------------------------------------------------------- */
kv_cache *kv_cache_open(const char *path) {
    FILE *f = fopen(path, "rb+"); /* read + write when it exists */
    bool writable = f != NULL;
    if (!f && errno == ENOENT) { /* new store: header only */
        f = fopen(path, "wb+x");
        if (f) {
            uint8_t hdr[HDR] = {'K', 'V', 'R', 'C', 1};
            writable = fwrite(hdr, 1, HDR, f) == HDR;
            if (writable) writable = fflush(f) == 0;
            if (!writable || fseek(f, 0, SEEK_SET)) { fclose(f); return NULL; }
        }
    }
    if (!f) f = fopen(path, "rb"); /* exists, read-only for us */
    if (!f) return NULL;
    kv_cache *c = calloc(1, sizeof *c);
    if (!c) { fclose(f); return NULL; }
    c->f = f;
    c->writable = writable;
    uint8_t hdr[HDR];
    if (fread(hdr, 1, HDR, f) != HDR || memcmp(hdr, "KVRC", 4) || hdr[4] != 1 || hdr[5] || hdr[6] || hdr[7])
        goto bad;
    uint64_t count = 0;
    for (int i = 0; i < 8; i++) count |= (uint64_t)hdr[8 + i] << (8 * i);
    for (int i = 16; i < 32; i++) if (hdr[i]) goto bad;
    if (fseek(f, 0, SEEK_END)) goto bad;
    long fsz = ftell(f);
    if (fsz < 0 || (uint64_t)fsz != HDR + count * KV_VREC_DISK) goto bad;
    if (fseek(f, HDR, SEEK_SET)) goto bad;
    c->recs = malloc(count ? count * sizeof *c->recs : 1);
    if (!c->recs) goto bad;
    uint8_t prev[32] = {0};
    for (uint64_t i = 0; i < count; i++) {
        uint8_t buf[KV_VREC_DISK], link[32];
        if (fread(buf, 1, sizeof buf, f) != sizeof buf) goto bad;
        chain_step(prev, buf, link);
        if (memcmp(link, buf + 44, 32)) goto bad; /* chain broken: tampered or corrupt */
        memcpy(prev, link, 32);
        dec_rec(buf, &c->recs[i]);
    }
    memcpy(c->root, prev, 32);
    c->n = c->cap = (size_t)count;
    qsort(c->recs, c->n, sizeof *c->recs, rec_cmp);
    return c;
bad:
    free(c->recs);
    fclose(f);
    free(c);
    return NULL;
}

void kv_cache_close(kv_cache *c) {
    if (!c) return;
    free(c->recs);
    if (c->f) fclose(c->f);
    free(c);
}

size_t kv_cache_count(const kv_cache *c) { return c ? c->n : 0; }
void kv_cache_root(const kv_cache *c, uint8_t root[32]) { memcpy(root, c ? c->root : (uint8_t[32]){0}, 32); }

bool kv_cache_lookup(const kv_cache *c, const uint8_t sha256[32], uint32_t verifier_version, kv_vrecord *out) {
    if (!c) return false;
    const kv_vrecord *r = bsearch(sha256, c->recs, c->n, sizeof *c->recs, rec_cmp_key);
    if (!r || r->verifier_version != verifier_version) return false;
    if (out) *out = *r;
    return true;
}

int kv_cache_put(kv_cache *c, const kv_vrecord *rec) {
    if (!c || !c->writable) return -EACCES;
    if (kv_cache_lookup(c, rec->sha256, rec->verifier_version, NULL)) return 0;
    if (rec->flags) return -EINVAL;
    uint8_t buf[KV_VREC_DISK], link[32];
    enc_rec(rec, buf);
    chain_step(c->root, buf, link);
    memcpy(buf + 44, link, 32);
    if (c->n == c->cap) {
        size_t cap = c->cap ? c->cap * 2 : 64;
        kv_vrecord *n = realloc(c->recs, cap * sizeof *n);
        if (!n) return -ENOMEM;
        c->recs = n;
        c->cap = cap;
    }
    if (fseek(c->f, 0, SEEK_END) || fwrite(buf, 1, sizeof buf, c->f) != sizeof buf || fflush(c->f) ||
        fseek(c->f, 8, SEEK_SET)) return -EIO;
    uint8_t cnt[8];
    for (int i = 0; i < 8; i++) cnt[i] = (uint8_t)((uint64_t)(c->n + 1) >> (8 * i));
    if (fwrite(cnt, 1, 8, c->f) != 8 || fflush(c->f)) return -EIO;
    fsync(fileno(c->f));
    c->recs[c->n] = *rec;
    c->n++;
    qsort(c->recs, c->n, sizeof *c->recs, rec_cmp);
    memcpy(c->root, link, 32);
    return 0;
}

/* ---- verification with a record -------------------------------------------- */
kv_result kv_verify_image(const uint8_t *file, size_t size, kv_vrecord *rec) {
    kv_kxe k;
    kv_kxe_result kr = kv_kxe_parse(file, size, &k);
    if (kr.err) return (kv_result){KV_R_CONTAINER, kr.offset, (uint32_t)kr.err};
    kv_result r = kv_kxe_verify_code(&k);
    if (r.rule != KV_OK) return r;
    memset(rec, 0, sizeof *rec);
    kv_sha256_digest(file, size, rec->sha256);
    rec->verifier_version = KV_VERIFIER_VERSION;
    rec->abi_version = k.abi_version;
    rec->format_minor = k.format_minor;
    return r;
}

kv_result kv_verify_cached(kv_cache *c, const uint8_t *file, size_t size, bool *was_cached) {
    uint8_t digest[32];
    kv_sha256_digest(file, size, digest);
    if (was_cached) *was_cached = false;
    kv_vrecord rec;
    if (c && kv_cache_lookup(c, digest, KV_VERIFIER_VERSION, &rec)) {
        if (was_cached) *was_cached = true;
        return (kv_result){KV_OK, 0, 0};
    }
    kv_result r = kv_verify_image(file, size, &rec);
    if (r.rule == KV_OK && c) kv_cache_put(c, &rec); /* best effort: the decision stands */
    return r;
}
