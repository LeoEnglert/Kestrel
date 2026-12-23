/* Kestrel SDK: machine contexts. A program's registers belong to the
 * verified code Kestrel runs, not to the program: the types exist (for
 * code that names them) and hold nothing. */
#ifndef KESTREL_SYS_UCONTEXT_H
#define KESTREL_SYS_UCONTEXT_H
#include <signal.h>

typedef struct { unsigned long __none; } mcontext_t;

typedef struct ucontext {
    unsigned long uc_flags;
    struct ucontext *uc_link;
    stack_t uc_stack;
    mcontext_t uc_mcontext;
    sigset_t uc_sigmask;
} ucontext_t;
#endif
