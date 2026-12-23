/* Window API for programs (kestrel.ui, grant "ui"): see kapi_ui.c. */
#ifndef KESTREL_UI_KAPI_UI_H
#define KESTREL_UI_KAPI_UI_H

#include "sched/sched.h"
#include "wm/wm.h"

/* Connect the API to the desktop (its window manager and the wait queue that
 * wakes the desktop to repaint). Call before programs with "ui" start. */
void kui_init(wm *m, sched_waitq *wake);

#endif
