/* Koppile: the Controller Support applet's job, when the game asks for more controllers than there are (two-player Story,
   Mission, Bingo). The console stops the game until they're connected; so does this, with a question in the menu's own
   look: plug a gamepad in, or give player 1 the keyboard and mouse so the one gamepad becomes player 2's.
   Part of Koppile (AGPL-3.0). */
#include "rt.h"
#include <stdio.h>
#include <string.h>
#include "menu_koppile.h"
#include "present_koppile.h"

extern int hid_players(void); extern int kin_pads(void);
enum { K_NONE, K_ASK, K_CANCEL }; static volatile int g_state; static volatile u64 g_yes_t; static volatile int g_shown;

/* the game's main thread, in the applet's answer: waits until min controllers are connected or the player gives up */
void kpads_wait(int min){
  if(min<2 || hid_players()>=min || !vp_on()) return;
  LOG("pads: the game asks for %d controllers, %d connected: asking the player\n",min,hid_players());
  g_yes_t=0; g_shown=0; g_state=K_ASK; vp_drain();
  while(g_state==K_ASK && hid_players()<min && !g_quit){ vp_show_last(); plat_sleep_ns(8000000); }
  int ok=hid_players()>=min; g_state=K_NONE;
  LOG("pads: %s\n",ok? "connected, going on" : "cancelled");
  while(kmenu_paused() && !g_quit){ extern void kmenu_close(void); kmenu_close(); vp_show_last(); plat_sleep_ns(8000000); } }   /* until the menu is off the screen */

/* kmenu_tick, on the frontend thread: shows the question, or notices it was closed */
void kpads_tick(void){
  extern void menu_ask_pads(const char* text, const char* yes); extern int menu_asking(void);
  if(g_state!=K_ASK) return;
  if(g_yes_t && plat_ns()-g_yes_t<2500000000ull) return;                 /* the pad is changing hands */
  if(!g_shown){ g_shown=1; g_yes_t=0; int can= kin_pads()>0 && _stricmp(kopt("player1_device","gamepad"),"keyboard");
    menu_ask_pads(can? "Player 2 needs a controller\nPlug in a second gamepad, or use the keyboard and mouse as player 1." : "Player 2 needs a controller\nPlug in a gamepad. The game goes on as soon as it's there.",can? "Keyboard for P1" : ""); }
  else if(!menu_asking()) g_state=K_CANCEL; }

void kpads_yes(void){ if(g_state!=K_ASK) return;
  if(!_stricmp(kopt("control_scheme","keyboard"),"controller")) kopt_set("control_scheme","keyboard");   /* or the keyboard would be left out */
  kopt_set("player1_device","keyboard"); g_yes_t=plat_ns(); g_shown=0; }
