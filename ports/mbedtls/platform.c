/* What mbedTLS needs from the platform on Kestrel: entropy from the
 * runtime's random_get (getrandom on the host, via wasi-libc's getentropy)
 * and a millisecond clock (WASI's monotonic clock). */
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    (void)data;
    *olen = 0;
    while (len > 0) {
        size_t n = len > 256 ? 256 : len; /* getentropy: at most 256 bytes */
        if (getentropy(output, n)) return -1;
        output += n, len -= n, *olen += n;
    }
    return 0;
}

int64_t mbedtls_ms_time(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
