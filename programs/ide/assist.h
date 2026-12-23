/* Kestrel IDE: code assistance (assist.c, KST-234) */
#ifndef IDE_ASSIST_H
#define IDE_ASSIST_H
#include <ui.h>

void assist_init(int win, int code_id, const char *home);     /* indexes the SDK's headers */
void assist_tick(const char *path, const char *project, int is_c); /* often: checks after typing */
void assist_changed(void);                                    /* another file is in the editor */
const char *assist_status(int line);                          /* "" or the error on this line */
void assist_reference(const char *word);                      /* the Library Reference window */
int assist_event(const ui_event2 *ev);                        /* 1: its window's event (NULL: poll) */
void assist_quit(void);
#endif
