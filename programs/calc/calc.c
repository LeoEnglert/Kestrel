/* Calculator (KST-167): the standard calculator of Windows 2000. Buttons or
 * the keyboard (digits, + - * /, Enter or =, Esc clears, Backspace, %, the
 * decimal point as . or ,); memory keys MC MR MS M+; Edit > Copy / Paste. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kestrel.h"
#include "ui.h"

enum { DISPLAY = 1, MEMLABEL = 2, B_BACK = 10, B_CE, B_CLEAR, B_MC, B_MR, B_MS, B_MPLUS,
       B_DIGIT = 20 /* ..29 */, B_DOT = 30, B_SIGN, B_ADD, B_SUB, B_MUL, B_DIV, B_EQ, B_SQRT, B_PCT, B_INV,
       M_COPY = 100, M_PASTE, M_EXIT, M_ABOUT };

static int g_win;
static char g_entry[40] = "0";  /* what the display shows */
static double g_acc, g_mem;
static int g_op;                /* pending B_ADD..B_DIV, 0 none */
static int g_new = 1;           /* the next digit starts a new number */
static int g_err;
static int g_dw = 252, g_dh = 24;

static double entry(void) { return strtod(g_entry, NULL); }

static void show_number(double v) {
    if (isnan(v) || isinf(v)) { snprintf(g_entry, sizeof g_entry, "Cannot divide by zero"); g_err = 1; return; }
    snprintf(g_entry, sizeof g_entry, "%.15g", v);
    if (!strcmp(g_entry, "-0")) strcpy(g_entry, "0");
}

static void paint(void) {
    ui_fill(g_win, DISPLAY, 0, 0, g_dw, g_dh, 0xFFFFFF);
    ui_line(g_win, DISPLAY, 0, 0, g_dw - 1, 0, 0x808080), ui_line(g_win, DISPLAY, 0, 0, 0, g_dh - 1, 0x808080);
    ui_line(g_win, DISPLAY, 0, g_dh - 1, g_dw - 1, g_dh - 1, 0xFFFFFF);
    int fs = ui_font_size(UI_FONT_REGULAR), lh = fs >> 16;
    char shown[48];
    snprintf(shown, sizeof shown, "%s%s", g_entry, strchr(g_entry, '.') || g_err ? "" : ".");
    /* right-aligned: draw once off-canvas to learn the width */
    int w = ui_text_at(g_win, DISPLAY, -2000, 0, shown, 0);
    ui_text_at(g_win, DISPLAY, g_dw - 6 - w, (g_dh - lh) / 2, shown, 0x000000);
    ui_set_text(g_win, MEMLABEL, g_mem != 0 ? "M" : "");
}

static double apply(double a, int op, double b) {
    switch (op) {
    case B_ADD: return a + b;
    case B_SUB: return a - b;
    case B_MUL: return a * b;
    case B_DIV: return b == 0 ? NAN : a / b;
    }
    return b;
}

static void press(int id) {
    if (g_err && id != B_CLEAR && id != B_CE) return;
    if (id >= B_DIGIT && id <= B_DIGIT + 9) {
        char d = (char)('0' + id - B_DIGIT);
        if (g_new) { g_entry[0] = d, g_entry[1] = 0, g_new = 0; }
        else if (strlen(g_entry) < 30) {
            if (!strcmp(g_entry, "0")) g_entry[0] = d;
            else { size_t n = strlen(g_entry); g_entry[n] = d, g_entry[n + 1] = 0; }
        }
        return;
    }
    switch (id) {
    case B_DOT:
        if (g_new) strcpy(g_entry, "0"), g_new = 0;
        if (!strchr(g_entry, '.')) strcat(g_entry, ".");
        break;
    case B_BACK:
        if (!g_new) {
            size_t n = strlen(g_entry);
            if (n > 1 && !(n == 2 && g_entry[0] == '-')) g_entry[n - 1] = 0;
            else strcpy(g_entry, "0");
        }
        break;
    case B_CE: strcpy(g_entry, "0"), g_new = 1, g_err = 0; break;
    case B_CLEAR: strcpy(g_entry, "0"), g_acc = 0, g_op = 0, g_new = 1, g_err = 0; break;
    case B_SIGN:
        if (strcmp(g_entry, "0")) {
            if (g_entry[0] == '-') memmove(g_entry, g_entry + 1, strlen(g_entry));
            else if (strlen(g_entry) < 38) memmove(g_entry + 1, g_entry, strlen(g_entry) + 1), g_entry[0] = '-';
        }
        break;
    case B_ADD: case B_SUB: case B_MUL: case B_DIV:
        if (!g_new || !g_op) g_acc = g_op ? apply(g_acc, g_op, entry()) : entry();
        g_op = id, g_new = 1;
        show_number(g_acc);
        break;
    case B_EQ:
        if (g_op) { g_acc = apply(g_acc, g_op, entry()); g_op = 0; }
        else g_acc = entry();
        show_number(g_acc), g_new = 1;
        break;
    case B_SQRT: { double v = entry(); if (v < 0) { snprintf(g_entry, sizeof g_entry, "Invalid input"); g_err = 1; } else show_number(sqrt(v)); g_new = 1; break; }
    case B_INV: show_number(entry() == 0 ? NAN : 1 / entry()); g_new = 1; break;
    case B_PCT: show_number(g_acc * entry() / 100); g_new = 1; break;
    case B_MC: g_mem = 0; break;
    case B_MR: show_number(g_mem), g_new = 1; break;
    case B_MS: g_mem = entry(), g_new = 1; break;
    case B_MPLUS: g_mem += entry(), g_new = 1; break;
    }
}

static void key(int k, int ch) {
    if (ch >= '0' && ch <= '9') press(B_DIGIT + ch - '0');
    else if (ch == '.' || ch == ',') press(B_DOT);
    else if (ch == '+') press(B_ADD);
    else if (ch == '-') press(B_SUB);
    else if (ch == '*') press(B_MUL);
    else if (ch == '/') press(B_DIV);
    else if (ch == '=' ) press(B_EQ);
    else if (ch == '%') press(B_PCT);
    else if (k == UI_KEY_ENTER) press(B_EQ);
    else if (k == UI_KEY_ESCAPE) press(B_CLEAR);
    else if (k == UI_KEY_DELETE) press(B_CE);
    else if (k == UI_KEY_BACKSPACE) press(B_BACK);
    else return;
    paint();
}

static void paste(void) {
    char buf[64];
    int n = ui_clipboard_get(buf, sizeof buf - 1);
    if (n <= 0) return;
    buf[n < (int)sizeof buf - 1 ? n : (int)sizeof buf - 1] = 0;
    for (char *p = buf; *p; p++) if (*p == ',') *p = '.';
    char *end;
    double v = strtod(buf, &end);
    if (end == buf) return;
    show_number(v), g_new = 1, g_err = 0;
}

int main(void) {
    const int bw = 36, bh = 29, gap = 6, x0 = 8;
    int W = x0 * 2 + 52 + gap + 5 * bw + 4 * gap, H = 8 + g_dh + 10 + bh + 8 + 4 * (bh + gap) + 2;
    g_dw = W - 16;
    g_win = ui_window("Calculator", W, H, UI_CLIENT_SIZE);
    if (g_win < 0) return 1;
    ui_set_icon(g_win, "calc");
    ui_menu(g_win, "&Edit\n  &Copy\tCtrl+C\t100\n  &Paste\tCtrl+V\t101\n  -\n  E&xit\t\t102\n&Help\n  &About Calculator\t\t103\n");
    ui_canvas(g_win, DISPLAY, 8, 8, g_dw, g_dh);
    ui_set_value(g_win, DISPLAY, UI_CANVAS_KEYS);
    int y = 8 + g_dh + 10;
    ui_control(g_win, UI_LABEL, x0 + 14, y + 7, 24, 18, "", MEMLABEL);
    int rx = x0 + 52 + gap;
    int ww = (5 * bw + 4 * gap - 2 * gap) / 3;
    ui_button(g_win, B_BACK, rx, y, ww, bh, "Backspace");
    ui_button(g_win, B_CE, rx + ww + gap, y, ww, bh, "CE");
    ui_button(g_win, B_CLEAR, rx + 2 * (ww + gap), y, ww, bh, "C");
    y += bh + 8;
    static const char *const mem[4] = {"MC", "MR", "MS", "M+"};
    static const int memid[4] = {B_MC, B_MR, B_MS, B_MPLUS};
    static const char *const lab[4][5] = {{"7", "8", "9", "/", "sqrt"}, {"4", "5", "6", "*", "%"}, {"1", "2", "3", "-", "1/x"}, {"0", "+/-", ".", "+", "="}};
    static const int ids[4][5] = {{B_DIGIT + 7, B_DIGIT + 8, B_DIGIT + 9, B_DIV, B_SQRT}, {B_DIGIT + 4, B_DIGIT + 5, B_DIGIT + 6, B_MUL, B_PCT},
                                  {B_DIGIT + 1, B_DIGIT + 2, B_DIGIT + 3, B_SUB, B_INV}, {B_DIGIT, B_SIGN, B_DOT, B_ADD, B_EQ}};
    for (int r = 0; r < 4; r++) {
        ui_button(g_win, memid[r], x0, y + r * (bh + gap), 52, bh, mem[r]);
        for (int c = 0; c < 5; c++) ui_button(g_win, ids[r][c], rx + c * (bw + gap), y + r * (bh + gap), bw, bh, lab[r][c]);
    }
    ui_focus(g_win, DISPLAY);
    paint();
    ui_event2 ev;
    while (ui_next(&ev, -1) > 0) {
        if (ev.type == UI_EV_CLOSE) break;
        if (ev.type == UI_EV_CHAR) key(0, ev.x);
        else if (ev.type == UI_EV_KEY) {
            if (ev.y & UI_MOD_CTRL) {
                if (ev.x == 'c') ui_clipboard_set(g_entry, (int)strlen(g_entry));
                else if (ev.x == 'v') paste(), paint();
            } else if (ev.x == UI_KEY_ENTER || ev.x == UI_KEY_ESCAPE || ev.x == UI_KEY_BACKSPACE || ev.x == UI_KEY_DELETE) key(ev.x, 0);
        } else if (ev.type == UI_EV_COMMAND) {
            if (ev.id == M_EXIT) break;
            if (ev.id == M_COPY) ui_clipboard_set(g_entry, (int)strlen(g_entry));
            else if (ev.id == M_PASTE) paste();
            else if (ev.id == M_ABOUT) ui_msgbox(g_win, "About Calculator", "Kestrel Calculator\n\nType with the keyboard or click the buttons.", UI_MB_OK);
            else press(ev.id);
            paint();
            ui_focus(g_win, DISPLAY); /* the keyboard stays with the calculator */
        }
    }
    ui_close(g_win);
    return 0;
}
