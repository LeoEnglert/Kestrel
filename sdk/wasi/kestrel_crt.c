/* Startup code linked into every WASI program built with Kestrel's SDK.
 *
 * wasi-libc resolves relative paths against its own working folder, which
 * always starts at "/". Kestrel passes the folder the program was started in
 * as $PWD; this constructor moves there before main. */
#include <stdlib.h>
#include <unistd.h>

__attribute__((constructor(1))) static void kestrel_enter_pwd(void)
{
    const char *pwd = getenv("PWD");
    if (pwd && pwd[0] == '/' && pwd[1]) chdir(pwd); /* "/": already there (no needless fs:read prompt) */
}
