/* Threads test program (KST-194), built with the threads toolchain:
 *   make build/programs/wasi/libkestrel-wasi-threads.a
 *   clang --target=wasm32-wasip1-threads -pthread --sysroot=build/wasi/threads/sysroot \
 *     -resource-dir build/wasi/res -isystem sdk/wasi/include -O2 [-DEXIT_TEST] \
 *     tests/loader/data/threads.c -o tests/loader/data/threads[_exit].wasm \
 *     -Wl,build/programs/obj/wasi-t/kestrel_crt.o build/programs/wasi/libkestrel-wasi-threads.a \
 *     -Wl,--allow-undefined-file=build/programs/wasi/invoke.syms -Wl,--max-memory=268435456
 * threads.wasm exits 0 when every check passed, else the number of the
 * failed check; threads_exit.wasm ends by exit(7) in a thread while the main
 * thread sleeps and another one spins. */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static long counter, ready;
static atomic_int hits;
static __thread int mine;

static void *work(void *arg)
{
    mine = (int)(long)arg;
    for (int i = 0; i < 20000; i++) {
        pthread_mutex_lock(&mu);
        counter++;
        pthread_mutex_unlock(&mu);
    }
    pthread_mutex_lock(&mu);
    ready++;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mu);
    return (void *)(long)(mine * 10);
}

static void *quick(void *a) { atomic_fetch_add(&hits, (int)(long)a); return NULL; }
static void *spin(void *a) { volatile long x = 0; (void)a; for (;;) x++; return NULL; }
static void *quit(void *a) { usleep(20000); exit((int)(long)a); }

int main(void)
{
    pthread_t t[4];
#ifdef EXIT_TEST
    pthread_create(&t[0], NULL, spin, NULL);
    pthread_create(&t[1], NULL, quit, (void *)7L);
    for (;;) usleep(5000);
#else
    (void)spin; (void)quit;
    for (long i = 0; i < 4; i++)
        if (pthread_create(&t[i], NULL, work, (void *)(i + 1))) return 1;
    pthread_mutex_lock(&mu);
    while (ready < 4) pthread_cond_wait(&cv, &mu);
    pthread_mutex_unlock(&mu);
    long sum = 0;
    for (int i = 0; i < 4; i++) {
        void *r;
        pthread_join(t[i], &r);
        sum += (long)r;
    }
    if (counter != 80000) return 2;
    if (sum != 100) return 3;
    if (mine != 0) return 4; /* thread-local: the main thread's copy is untouched */
    for (int i = 0; i < 200; i++) { /* stacks of ended threads are reused */
        if (pthread_create(&t[0], NULL, quick, (void *)1L)) return 5;
        pthread_join(t[0], NULL);
    }
    if (atomic_load(&hits) != 200) return 6;
    return 0;
#endif
}
