/* kverify FILE.kxe: the verifier's verdict on a program, as the runtime
 * gives it at load time (KST-88). kestrel-cc runs it on every program it
 * writes, so a rejected instruction shows when building, with its offset
 * (tools/kcc/where.sh names it).
 *   gcc -O2 -D_GNU_SOURCE -I. tools/kcc/kverify.c verifier/{kxe,verify,x86_decode,sha256,rsa}.c -o build/kverify */
#include "verifier/kxe.h"
#include "verifier/verifier.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: kverify FILE.kxe\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 2; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    unsigned char *buf = malloc(n > 0 ? (size_t)n : 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "%s: read failed\n", argv[1]); return 2; }
    fclose(f);
    kv_kxe k;
    kv_kxe_result pr = kv_kxe_parse(buf, (size_t)n, &k);
    if (pr.err != KV_KXE_OK) {
        fprintf(stderr, "%s: container rejected: %s (%s) at file offset %llu\n", argv[1], kv_kxe_err_name(pr.err),
                kv_kxe_err_text(pr.err), (unsigned long long)pr.offset);
        return 1;
    }
    kv_result r = kv_kxe_verify_code(&k);
    if (r.rule != KV_OK) {
        fprintf(stderr, "%s: verifier: rejected: %s (%s) at code offset %u\n", argv[1], kv_rule_name(r.rule),
                kv_rule_text(r.rule), r.offset);
        return 1;
    }
    return 0;
}
