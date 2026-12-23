Programming in Kestrel
======================

Write C in Notes (or any editor), compile it with cc, run it:

    cp /system/sdk/examples/hello.c .
    notes hello.c                  (edit; File > Save)
    cc hello.c                     -> hello.kxe in this folder
    ./hello.kxe Welt

cc signs every program with your key (RSA-3072, made on first use; only
the sign program can read it). The first time one of your programs wants
something (a window, files, the network), Kestrel asks: Allow saves it for
every program signed with your key. Or allow it beforehand:

    allow -k hello.kxe log time ui     (or: allow key:ID ...; sign -k shows ID)

A program changed after signing does not start. Without a signature or a
grant a program gets "log time" only. Other ways to give permissions:

    allow tool.kxe log fs:read:/       exactly this file (any change: gone)
    install greeter.kxe ui             /programs/greeter, Start > Programs
    allow greeter ui net               permissions of an installed program
    install -r greeter                 remove it
    allow                              everything that was allowed

Examples here: hello.c (text), greeter.c (window with controls),
paint.c (drawing with the mouse).

Headers: /system/sdk/c/include. The window API is ui.h: windows,
menus, controls (label, button, field, check, radio, list, canvas, text),
drawing on a canvas, message and input boxes, and events from ui_next().

cc is xcc's wcc (C99 with most of C11) plus Kestrel's isolator: the result
is verified by Kestrel before it ever runs, like every program.
