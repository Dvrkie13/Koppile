/* Koppile: the in-game settings menu (F1). Part of Koppile (AGPL-3.0). */
#pragma once
#include "rt.h"
/* rows */
enum { R_SEG, R_SEL, R_TOG, R_SLD, R_BTN, R_WARN, R_CAPS, R_BIND, R_TEXT, R_END };
#define RF_RESTART 1
typedef struct { int t; const char* label; const char* key; const char* opts; const char* vals; int lo, hi; const char* unit; int flags; int (*get)(void); void (*set)(int); } Row;
/* menu_rows_koppile.c: what the tabs hold */
extern const Row* const g_tab_rows[7];
void menu_button(const char* label, int idx);             /* a R_BTN / R_WARN button was pressed */
int  menu_dyn_rows(int page, Row* out, int max);          /* the rows of a page (PG_...) */
void menu_bind(int page, int row);                        /* start taking a new key or button */
void menu_confirmed(int id);
const char* menu_row_text(const Row* r, int i);           /* R_BIND / R_TEXT: the text on the right */
enum { PG_NONE, PG_PAD, PG_KEYS, PG_SAVES };
/* menu_koppile.c */
int  kmenu_open(void);        /* on screen, animations included: input is the menu's */
int  kmenu_paused(void);      /* the game waits (menu open, or the window lost focus with that option on) */
void kmenu_tick(void);        /* frontend thread, 60 Hz */
int  kmenu_wndmsg(void* hwnd, unsigned m, u64 w, i64 l);   /* window thread: 1 = taken */
void kmenu_toggle(void);
void menu_toast(const char* s);
void menu_page(int pg);
void menu_confirm(int id, const char* text, const char* yes);
void menu_dirty(void);
void menu_capture_done(void);
extern volatile int g_menu_capture;   /* 1 key, 2 pad button: the next one goes to menu_rows_koppile.c */
/* koppile_settings.c */
const char* kopt(const char* key, const char* def);
int  kopt_i(const char* key, int def);
void kopt_set(const char* key, const char* val);
