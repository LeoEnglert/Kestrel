/* sign FILE.kxe...   sign programs with your key (KST-46)
 * sign -k            show your key id (made on first use)
 *
 * Your key is RSA-3072, made on first use and kept in sign's own folder
 * (~/appdata/sign/key.pem), which no other program can read. A signature
 * is the kxe SIGNATURE section (kxe-format.md 5.10): PKCS#1 v1.5 over the
 * SHA-256 of everything before it. `allow key:ID GRANT...` (or
 * `allow -k FILE.kxe GRANT...`) then gives every program you signed those
 * permissions, wherever it is started from. Signing again replaces the
 * signature. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/sha256.h>

#define SIG_SIZE 784u
#define SECT 32u

static mbedtls_entropy_context g_ent;
static mbedtls_ctr_drbg_context g_drbg;
static mbedtls_pk_context g_key;
static char g_keypath[512];

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static void wr32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }
static void wr64(uint8_t *p, uint64_t v) { wr32(p, (uint32_t)v), wr32(p + 4, (uint32_t)(v >> 32)); }

static void key_id(char out[17])
{
    uint8_t n[384], d[32];
    mbedtls_rsa_export_raw(mbedtls_pk_rsa(g_key), n, sizeof n, NULL, 0, NULL, 0, NULL, 0, NULL, 0);
    mbedtls_sha256(n, sizeof n, d, 0);
    for (int i = 0; i < 8; i++) sprintf(out + 2 * i, "%02x", d[i]);
}

/* load the key, or make one */
static int load_key(void)
{
    const char *home = getenv("HOME");
    char dir[400];
    snprintf(dir, sizeof dir, "%s/appdata/sign", home ? home : "");
    snprintf(g_keypath, sizeof g_keypath, "%s/key.pem", dir);
    mbedtls_pk_init(&g_key);
    if (!mbedtls_pk_parse_keyfile(&g_key, g_keypath, NULL, mbedtls_ctr_drbg_random, &g_drbg)) {
        if (mbedtls_pk_get_type(&g_key) != MBEDTLS_PK_RSA || mbedtls_pk_get_bitlen(&g_key) != 3072) {
            fprintf(stderr, "sign: %s is not an RSA-3072 key\n", g_keypath);
            return -1;
        }
        return 0;
    }
    fprintf(stderr, "sign: making your key (RSA-3072, takes a moment)...\n");
    mkdir(dir, 0700);
    if (mbedtls_pk_setup(&g_key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)) ||
        mbedtls_rsa_gen_key(mbedtls_pk_rsa(g_key), mbedtls_ctr_drbg_random, &g_drbg, 3072, 65537)) {
        fprintf(stderr, "sign: cannot make a key\n");
        return -1;
    }
    static unsigned char pem[8192];
    if (mbedtls_pk_write_key_pem(&g_key, pem, sizeof pem)) return -1;
    FILE *f = fopen(g_keypath, "w");
    if (!f || fputs((char *)pem, f) < 0 || fclose(f)) {
        fprintf(stderr, "sign: cannot save %s: %s\n", g_keypath, strerror(errno));
        return -1;
    }
    char id[17];
    key_id(id);
    fprintf(stderr, "sign: your key is %s\n", id);
    return 0;
}

static int sign_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "sign: %s: %s\n", path, strerror(errno)); return 1; }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *in = malloc((size_t)len + 1);
    if (len < 128 || fread(in, 1, (size_t)len, f) != (size_t)len) { fclose(f); free(in); fprintf(stderr, "sign: %s: cannot read\n", path); return 1; }
    fclose(f);
    if (memcmp(in, "KXE\0\r\n\x1a\n", 8) || rd64(in + 32) != (uint64_t)len) { free(in); fprintf(stderr, "sign: %s: not a .kxe program\n", path); return 1; }
    uint32_t cnt = rd32(in + 20), flags = rd32(in + 16);
    uint64_t to = rd64(in + 24);
    if (to + (uint64_t)cnt * SECT > (uint64_t)len) { free(in); fprintf(stderr, "sign: %s: broken section table\n", path); return 1; }
    /* new image: header, table (+1 entry unless already signed), data */
    int sig_idx = -1;
    for (uint32_t i = 0; i < cnt; i++)
        if (rd32(in + to + i * SECT) == 11) sig_idx = (int)i;
    uint64_t body = len, shift = 0;
    if (sig_idx >= 0) body = rd64(in + to + (uint64_t)sig_idx * SECT + 8); /* drop the old signature */
    else shift = SECT;
    uint64_t table_end = to + (uint64_t)cnt * SECT;
    size_t out_len = (size_t)(body + shift + SIG_SIZE);
    uint8_t *out = calloc(1, out_len);
    memcpy(out, in, table_end);
    memcpy(out + table_end + shift, in + table_end, body - table_end);
    for (uint32_t i = 0; i < cnt; i++) {
        uint8_t *e = out + to + i * SECT;
        if (rd64(e + 16)) wr64(e + 8, rd64(e + 8) + shift); /* data moved */
    }
    uint64_t sig_off = body + shift;
    uint8_t *e = out + to + (uint64_t)(sig_idx >= 0 ? (uint32_t)sig_idx : cnt) * SECT;
    memset(e, 0, SECT);
    wr32(e, 11);
    wr64(e + 8, sig_off);
    wr64(e + 16, SIG_SIZE);
    if (sig_idx < 0) wr32(out + 20, cnt + 1);
    wr32(out + 16, flags | 1);
    wr64(out + 32, out_len);
    /* signature section */
    uint8_t *s = out + sig_off;
    wr32(s, 2);
    mbedtls_rsa_context *rsa = mbedtls_pk_rsa(g_key);
    mbedtls_rsa_export_raw(rsa, s + 8, 384, NULL, 0, NULL, 0, NULL, 0, NULL, 0);
    wr32(s + 392, 65537);
    uint8_t d[32];
    mbedtls_sha256(out, (size_t)sig_off, d, 0);
    if (mbedtls_rsa_pkcs1_sign(rsa, mbedtls_ctr_drbg_random, &g_drbg, MBEDTLS_MD_SHA256, 32, d, s + 400)) {
        fprintf(stderr, "sign: signing failed\n");
        return 1;
    }
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.sign-tmp", path);
    f = fopen(tmp, "wb");
    if (!f || fwrite(out, 1, out_len, f) != out_len || fclose(f) || rename(tmp, path)) {
        fprintf(stderr, "sign: cannot write %s: %s\n", path, strerror(errno));
        remove(tmp);
        return 1;
    }
    free(in), free(out);
    char id[17];
    key_id(id);
    printf("signed %s (key %s)\n", path, id);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: sign FILE.kxe...   sign programs with your key\n"
                        "       sign -k            show your key id\n");
        return 2;
    }
    mbedtls_entropy_init(&g_ent);
    mbedtls_ctr_drbg_init(&g_drbg);
    if (mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_ent, (const unsigned char *)"kestrel-sign", 12)) {
        fprintf(stderr, "sign: no randomness\n");
        return 1;
    }
    if (load_key()) return 1;
    if (!strcmp(argv[1], "-k")) {
        char id[17];
        key_id(id);
        printf("key:%s\n", id);
        return 0;
    }
    int rc = 0;
    for (int i = 1; i < argc; i++) rc |= sign_file(argv[i]);
    return rc;
}
