/* help: Kestrel Help (Start > Help, KST-181). Topics on the left, the text
 * on the right; F1 in other programs may start it with a topic:
 *
 *   help [TOPIC]
 */
#include <kestrel.h>
#include <ui.h>
#include <stdio.h>
#include <string.h>

enum { ID_TOPICS = 1, ID_TEXT, ID_CLOSE };
#define W 700
#define H 460

typedef struct { const char *key, *title, *text; } topic;

static const topic TOPICS[] = {
    {"start", "Getting started",
     "Welcome to Kestrel.\n\n"
     "Kestrel is a desktop operating system on the Linux kernel. Every program -\n"
     "the desktop, the Explorer, the shell and this window too - is native code\n"
     "that Kestrel verified before it ran, and it may only do what its permissions\n"
     "allow.\n\n"
     "Start here:\n"
     "  - Start > Programs: every program on this computer.\n"
     "  - My Computer on the desktop: your files and the system's.\n"
     "  - Start > Settings > Control Panel: screen size, keyboard, users, time.\n"
     "  - Start > Run...: type a program, folder or command and press Enter.\n"},
    {"desktop", "The desktop and windows",
     "Windows\n"
     "  - Drag the title bar to move a window, its border to resize it.\n"
     "  - Double-click the title bar to maximise it (and again to restore).\n"
     "  - The buttons on the right: minimise, maximise, close.\n\n"
     "The taskbar\n"
     "  - Every open window has a button; click it to switch to that window.\n"
     "  - The clock is on the right.\n\n"
     "The desktop\n"
     "  - Double-click an icon to open it; drag icons to place them.\n"
     "  - Right-click the desktop: New Folder, New Text Document, Arrange Icons.\n"
     "  - Files you put in ~/Desktop appear on the desktop.\n"},
    {"keys", "Keyboard shortcuts",
     "Alt+Tab          switch to the next window\n"
     "Alt+F4           close the window\n"
     "Ctrl+Esc, Win    open the Start menu\n"
     "F2               rename (desktop, Explorer)\n"
     "Del              delete (desktop, Explorer)\n"
     "F5               refresh\n"
     "Ctrl+C, X, V     copy, cut, paste\n"
     "Ctrl+Z           undo\n"
     "Ctrl+A           select all\n"
     "Ctrl+Tab         next page of a settings window\n"
     "Ctrl+C (shell)   stop the running command\n\n"
     "German keyboard: AltGr+Q = @, AltGr+E = euro sign, AltGr+7 8 9 0 = { [ ] },\n"
     "AltGr+ss = backslash, AltGr++ = ~, AltGr+< = |; dead keys for ´ ^ `.\n"},
    {"files", "Files and the Explorer",
     "Your files are in your folder, /users/YOUR-NAME (\"~\" in the shell).\n"
     "Other users cannot open it, and programs need permission to.\n\n"
     "  /system      the operating system (programs cannot change it)\n"
     "  /programs    programs you installed\n"
     "  /users       everyone's folders\n\n"
     "The Explorer (My Computer, Start > Programs > Explorer) shows folders and\n"
     "files: double-click to open, right-click for more. Files open in their\n"
     "program: text in Notes, C sources in the IDE, pictures in the Image Viewer.\n"},
    {"shell", "The Kestrel Shell",
     "Start > Programs > Kestrel Shell. Type 'help' for all commands.\n\n"
     "  ls -l          list files          cd FOLDER     change folder\n"
     "  cp, mv, rm     copy, move, delete  mkdir         make a folder\n"
     "  cat, head      show a file         grep          search in files\n"
     "  find           find files          du, df        sizes, free space\n"
     "  ps, kill       running programs    whoami        who you are\n"
     "  install X.kxe  install a program   uninstall X   remove it\n"
     "  cc FILE.c      compile a program   allow X ...   permissions\n"
     "  cd /system/src; make         build all of Kestrel's programs (make kestrel: the runtime)\n"
     "  sysupdate programs / runtime  your build becomes the system (sysupdate undo all: back)\n\n"
     "Pipes (|), redirection (> >> <), wildcards (*.txt) and Tab completion work.\n"},
    {"permissions", "Programs and permissions",
     "Every program is checked before it runs: Kestrel verifies its machine code\n"
     "and its signature (SHA-256, RSA). A program may only do what its\n"
     "permissions allow - for example read files, change your files, use the\n"
     "network or start other programs.\n\n"
     "When a program asks for something it may not do, Kestrel asks you\n"
     "(administrators decide). Settings > Permissions shows every program's\n"
     "permissions and takes them away; 'allow' in the shell sets them.\n"},
    {"users", "Users and administrators",
     "Each person has their own user, folder and settings. Administrators may\n"
     "install programs, change permissions and manage users.\n\n"
     "  Settings > Users: add, remove, make administrator, set a password.\n"
     "  Start > Log Off: ends your programs and shows the log-on screen.\n"
     "  Shell: whoami, passwd, users add NAME -a.\n\n"
     "Passwords are never stored, only salted hashes (PBKDF2-SHA-256).\n"},
    {"display", "Screen size",
     "Settings > Display sets how big everything is:\n\n"
     "  100%            every pixel as it is\n"
     "  125, 150, 175%  UI scaling: every screen pixel stays a real 1x1 pixel,\n"
     "                  windows and letters are drawn bigger, lines stay thin\n"
     "  200, 300%       every pixel an even 2x2 / 3x3 square\n\n"
     "Automatic chooses a size as big as on a 1280x720 screen. Nothing is\n"
     "smoothed. A new size starts Kestrel again (the computer keeps running).\n"},
    {"network", "Network and internet",
     "Kestrel connects by itself to a wired network and to a phone shared over\n"
     "USB (USB tethering: plug the phone in and turn on 'USB tethering' on it).\n"
     "Settings > Network shows the connection. Wi-Fi is not supported yet.\n"},
    {"usb", "Kestrel on a USB stick",
     "Kestrel runs from a USB stick without installing anything on the computer.\n"
     "Start the computer from the stick with its boot menu (F12 on Dell, Esc and\n"
     "F9 on HP). Your files are kept on the stick.\n"},
    {"source", "The source of Kestrel",
     "The complete source of Kestrel is in /system/src. Open it in the IDE,\n"
     "change it and build programs with 'cc' (see docs/spec in the source).\n"},
};
#define NTOPICS (int)(sizeof TOPICS / sizeof TOPICS[0])

int main(int argc, char **argv) {
    int win = ui_window("Kestrel Help", W, H, UI_CLIENT_SIZE);
    if (win < 0) return 1;
    char list[2048] = "";
    for (int i = 0; i < NTOPICS; i++) {
        strncat(list, TOPICS[i].title, sizeof list - strlen(list) - 2);
        strcat(list, "\n");
    }
    ui_control(win, UI_LIST, 8, 8, 180, H - 16, list, ID_TOPICS);
    ui_control(win, UI_TEXT, 196, 8, W - 204, H - 48, "", ID_TEXT);
    ui_control(win, UI_BUTTON, W - 83, H - 32, 75, 23, "Close", ID_CLOSE);
    ui_anchor(win, ID_TOPICS, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_BOTTOM);
    ui_anchor(win, ID_TEXT, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);
    ui_anchor(win, ID_CLOSE, UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);
    int cur = 0;
    for (int i = 0; argc > 1 && i < NTOPICS; i++)
        if (!strcmp(argv[1], TOPICS[i].key)) cur = i;
    ui_set_value(win, ID_TOPICS, cur);
    ui_set_text(win, ID_TEXT, TOPICS[cur].text);
    for (;;) {
        ui_event2 ev;
        if (ui_next(&ev, -1) <= 0 || ev.win != win) continue;
        if (ev.type == UI_EV_CLOSE || (ev.type == UI_EV_COMMAND && ev.id == ID_CLOSE)) break;
        if (ev.type == UI_EV_COMMAND && ev.id == ID_TOPICS && ev.x >= 0 && ev.x < NTOPICS)
            ui_set_text(win, ID_TEXT, TOPICS[ev.x].text);
    }
    ui_close(win);
    return 0;
}
