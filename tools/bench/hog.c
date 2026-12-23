/* A hostile program for the desktop latency test (KST-64): it never waits,
 * never yields on its own, and keeps one CPU as busy as it can. Fuel checks
 * make the scheduler take the CPU back from it; the desktop must stay quick. */
int main(void) {
    volatile unsigned long n = 0;
    for (;;) n++;
}
