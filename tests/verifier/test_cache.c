/* Verify-once cache (ADR-0011): SHA-256 vectors, the record store (append,
 * persistence, hash chain, tamper detection) and the verify-or-lookup flow. */
#include "ktest.h"
#include "verifier/cache.h"
#include "kxe_fixture.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_path[256];
static uint8_t g_img[4096];
static size_t g_len;

static void fresh_store(void) { unlink(g_path); }
static void load_image(void) { memset(g_img, 0, sizeof g_img); g_len = build_valid(g_img, sizeof g_img); }

static bool hex_eq(const uint8_t *d, const char *hex) {
    char buf[65];
    for (int i = 0; i < 32; i++) snprintf(buf + 2 * i, 3, "%02x", d[i]);
    return !strcmp(buf, hex);
}

KTEST(sha256_vectors) {
    uint8_t d[32];
    kv_sha256_digest("", 0, d);
    KCHECK(hex_eq(d, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    kv_sha256_digest("abc", 3, d);
    KCHECK(hex_eq(d, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    kv_sha256_digest("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, d);
    KCHECK(hex_eq(d, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    /* one million 'a' in odd-sized chunks (streaming must equal one-shot) */
    static uint8_t *big;
    if (!big) { big = malloc(1000000); memset(big, 'a', 1000000); }
    kv_sha256_digest(big, 1000000, d);
    KCHECK(hex_eq(d, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
    kv_sha256 s;
    uint8_t d2[32];
    kv_sha256_init(&s);
    for (size_t o = 0; o < 1000000; o += 777) kv_sha256_update(&s, big + o, o + 777 < 1000000 ? 777 : 1000000 - o);
    kv_sha256_final(&s, d2);
    KCHECK(!memcmp(d, d2, 32));
}

KTEST(store_roundtrip_and_tamper_detection) {
    fresh_store();
    load_image();
    snprintf(g_path, sizeof g_path, "/tmp/kestrel_test_cache_%d.bin", (int)getpid());
    unlink(g_path);
    kv_cache *c = kv_cache_open(g_path);
    KCHECK(c != NULL);
    if (!c) return;
    KCHECK_EQ(kv_cache_count(c), 0);
    uint8_t root0[32], root1[32], root2[32];
    kv_cache_root(c, root0);
    kv_vrecord rec;
    kv_result r = kv_verify_image(g_img, g_len, &rec);
    KCHECK_EQ(r.rule, KV_OK);
    KCHECK_EQ(rec.verifier_version, KV_VERIFIER_VERSION);
    KCHECK_EQ(rec.abi_version, 1);
    if (r.rule == KV_OK && rec.abi_version != 1) fprintf(stderr, "  record: abi %u minor %u ver %u\n", rec.abi_version, rec.format_minor, rec.verifier_version);
    KCHECK(!kv_cache_lookup(c, rec.sha256, KV_VERIFIER_VERSION, NULL));
    KCHECK_EQ(kv_cache_put(c, &rec), 0);
    kv_cache_root(c, root1);
    KCHECK(memcmp(root0, root1, 32) != 0);
    kv_vrecord hit;
    KCHECK(kv_cache_lookup(c, rec.sha256, KV_VERIFIER_VERSION, &hit));
    KCHECK(!memcmp(&hit, &rec, sizeof rec));
    KCHECK(!kv_cache_lookup(c, rec.sha256, KV_VERIFIER_VERSION + 1, &hit)); /* other verifier: miss */
    KCHECK_EQ(kv_cache_put(c, &rec), 0); /* duplicate ignored */
    KCHECK_EQ(kv_cache_count(c), 1);
    /* a second image: flip a data byte (container still valid) */
    uint8_t img2[4096];
    memcpy(img2, g_img, g_len);
    img2[g_len - 1] ^= 1;
    kv_vrecord rec2;
    KCHECK_EQ(kv_verify_image(img2, g_len, &rec2).rule, KV_OK);
    KCHECK(memcmp(rec.sha256, rec2.sha256, 32) != 0);
    KCHECK_EQ(kv_cache_put(c, &rec2), 0);
    kv_cache_root(c, root2);
    kv_cache_close(c);
    /* persisted, same root, both found */
    c = kv_cache_open(g_path);
    KCHECK(c != NULL);
    if (!c) return;
    KCHECK_EQ(kv_cache_count(c), 2);
    uint8_t root[32];
    kv_cache_root(c, root);
    KCHECK(!memcmp(root, root2, 32));
    KCHECK(kv_cache_lookup(c, rec2.sha256, KV_VERIFIER_VERSION, &hit));
    kv_cache_close(c);
    /* tampering: flip a byte of a record's verifier version -> chain breaks */
    FILE *f = fopen(g_path, "rb+");
    KCHECK(f != NULL);
    fseek(f, 32 + 32, SEEK_SET); /* first record's verifier_version */
    int b = fgetc(f);
    fseek(f, 32 + 32, SEEK_SET);
    fputc(b ^ 1, f);
    fclose(f);
    KCHECK(kv_cache_open(g_path) == NULL);
    /* truncation of the last record */
    unlink(g_path);
    c = kv_cache_open(g_path);
    kv_cache_put(c, &rec);
    kv_cache_put(c, &rec2);
    kv_cache_close(c);
    KCHECK_EQ(truncate(g_path, 32 + 76), 0);
    KCHECK(kv_cache_open(g_path) == NULL);
    /* header count manipulation without touching records */
    c = kv_cache_open(g_path); /* truncated: NULL; recreate instead */
    (void)c;
    unlink(g_path);
    c = kv_cache_open(g_path);
    kv_cache_put(c, &rec);
    kv_cache_close(c);
    f = fopen(g_path, "rb+");
    fseek(f, 8, SEEK_SET);
    fputc(2, f);
    fclose(f);
    KCHECK(kv_cache_open(g_path) == NULL);
    /* read-only store: lookups work, puts are refused */
    load_image();
    fresh_store();
    c = kv_cache_open(g_path);
    kv_cache_put(c, &rec);
    kv_cache_close(c);
    KCHECK_EQ(chmod(g_path, 0444), 0);
    c = kv_cache_open(g_path);
    KCHECK(c != NULL);
    if (c) {
        KCHECK(kv_cache_lookup(c, rec.sha256, KV_VERIFIER_VERSION, &hit));
        KCHECK_EQ(kv_cache_put(c, &rec2), -EACCES);
        kv_cache_close(c);
    }
    chmod(g_path, 0644);
    unlink(g_path);
}

KTEST(verify_cached_flow) {
    snprintf(g_path, sizeof g_path, "/tmp/kestrel_test_cache_flow_%d.bin", (int)getpid());
    unlink(g_path);
    load_image();
    kv_cache *c = kv_cache_open(g_path);
    KCHECK(c != NULL);
    if (!c) return;
    bool cached = true;
    KCHECK_EQ(kv_verify_cached(c, g_img, g_len, &cached).rule, KV_OK);
    KCHECK(!cached);
    KCHECK_EQ(kv_cache_count(c), 1);
    KCHECK_EQ(kv_verify_cached(c, g_img, g_len, &cached).rule, KV_OK);
    KCHECK(cached);
    KCHECK_EQ(kv_cache_count(c), 1);
    /* corrupted code: rejected, nothing recorded */
    uint8_t bad[4096];
    memcpy(bad, g_img, g_len);
    size_t code_off = (size_t)g32(bad, 128 + 8) | (size_t)g32(bad, 128 + 12) << 32;
    bad[code_off + 32] = 0x0f; bad[code_off + 33] = 0x0b; /* still ud2 */
    bad[code_off + 34] = 0xc3;                             /* ret in the padding */
    KCHECK_EQ(kv_verify_cached(c, bad, g_len, &cached).rule, KV_R_RET);
    KCHECK_EQ(kv_cache_count(c), 1);
    /* broken container: rule in the index */
    bad[0] = 0;
    kv_result r = kv_verify_cached(c, bad, g_len, &cached);
    KCHECK_EQ(r.rule, KV_R_CONTAINER);
    KCHECK_EQ(r.index, KV_KXE_E_MAGIC);
    kv_cache_close(c);
    unlink(g_path);
}

KTEST_MAIN()
