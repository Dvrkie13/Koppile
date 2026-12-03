/* Koppile input: SDL3 gamepads, keyboard and mouse bindings from bindings.ini, and mouse aim.
   Part of Koppile (AGPL-3.0), built into the SwitchRecomp runtime's win32 backend.

   Player 1 (npad No1) is the keyboard, the mouse and the first gamepad; player 2 (npad No2) is the second gamepad.
   Each device feeds one player only: a pad keeps its player until it's unplugged, and a third pad is left alone.
   Both are Pro Controllers to the game (hid bit layout):
   A 0, B 1, X 2, Y 3, LStick 4, RStick 5, L 6, R 7, ZL 8, ZR 9, Plus 10, Minus 11, Left 12, Up 13, Right 14, Down 15.

   Mouse aim: Pikmin 3 Deluxe aims its cursor with the controller's gyro (docs/research.md). With aim = gyro the
   mouse turns a virtual controller: its movement becomes the six-axis sensor's angular velocity (hid integrates
   the angle and direction). aim = stick moves the right stick instead, aim = off leaves the mouse alone. */
#include "rt.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#ifdef SWR_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

/* ------------------------------------------------------------------ bindings */
enum { T_A, T_B, T_X, T_Y, T_LSTICK, T_RSTICK, T_L, T_R, T_ZL, T_ZR, T_PLUS, T_MINUS, T_LEFT, T_UP, T_RIGHT, T_DOWN,
       T_MOVE_UP, T_MOVE_DOWN, T_MOVE_LEFT, T_MOVE_RIGHT, T_CAM_UP, T_CAM_DOWN, T_CAM_LEFT, T_CAM_RIGHT, T_AIM_CENTER, T_N };
static const char* const t_names[T_N]={"A","B","X","Y","LStick","RStick","L","R","ZL","ZR","Plus","Minus","Left","Up","Right","Down",
  "MoveUp","MoveDown","MoveLeft","MoveRight","CamUp","CamDown","CamLeft","CamRight","AimCenter"};

/* a key is a Windows virtual key; the wheel gets two codes of its own */
#define VK_WHEEL_UP 0x1000
#define VK_WHEEL_DOWN 0x1001
#define MAXK 4
static int g_bind[T_N][MAXK];

static const struct { const char* n; int vk; } k_names[]={
  {"MouseLeft",VK_LBUTTON},{"MouseRight",VK_RBUTTON},{"MouseMiddle",VK_MBUTTON},{"Mouse4",VK_XBUTTON1},{"Mouse5",VK_XBUTTON2},
  {"WheelUp",VK_WHEEL_UP},{"WheelDown",VK_WHEEL_DOWN},
  {"Space",VK_SPACE},{"Enter",VK_RETURN},{"Tab",VK_TAB},{"Escape",VK_ESCAPE},{"Backspace",VK_BACK},
  {"Shift",VK_SHIFT},{"LShift",VK_LSHIFT},{"RShift",VK_RSHIFT},{"Ctrl",VK_CONTROL},{"LCtrl",VK_LCONTROL},{"RCtrl",VK_RCONTROL},
  {"Alt",VK_MENU},{"LAlt",VK_LMENU},{"RAlt",VK_RMENU},{"CapsLock",VK_CAPITAL},
  {"Up",VK_UP},{"Down",VK_DOWN},{"Left",VK_LEFT},{"Right",VK_RIGHT},
  {"Insert",VK_INSERT},{"Delete",VK_DELETE},{"Home",VK_HOME},{"End",VK_END},{"PageUp",VK_PRIOR},{"PageDown",VK_NEXT},
  {"F2",VK_F2},{"F6",VK_F6},{"F9",VK_F9},{"F10",VK_F10},{"F12",VK_F12},
  {"Comma",VK_OEM_COMMA},{"Period",VK_OEM_PERIOD},{"Minus",VK_OEM_MINUS},{"Equals",VK_OEM_PLUS},{"Semicolon",VK_OEM_1},
  {"Slash",VK_OEM_2},{"Backquote",VK_OEM_3},{"LBracket",VK_OEM_4},{"Backslash",VK_OEM_5},{"RBracket",VK_OEM_6},{"Quote",VK_OEM_7},
  {"Num0",VK_NUMPAD0},{"Num1",VK_NUMPAD1},{"Num2",VK_NUMPAD2},{"Num3",VK_NUMPAD3},{"Num4",VK_NUMPAD4},
  {"Num5",VK_NUMPAD5},{"Num6",VK_NUMPAD6},{"Num7",VK_NUMPAD7},{"Num8",VK_NUMPAD8},{"Num9",VK_NUMPAD9},
};

static int key_from_name(const char* s){
  if(!s[0]) return 0;
  if(!s[1] && (isalpha((unsigned char)s[0]) || isdigit((unsigned char)s[0]))) return toupper((unsigned char)s[0]);
  for(size_t i=0;i<sizeof k_names/sizeof k_names[0];i++) if(!_stricmp(s,k_names[i].n)) return k_names[i].vk;
  return 0; }

static const char g_default_bindings[]=
  "# Koppile controls: keyboard and mouse.\n"
  "# Each line: <Switch Pro Controller button> = <key>, <key>, ... (up to 4 keys). Delete the file to get the defaults back.\n"
  "#\n"
  "# Buttons: A B X Y L R ZL ZR Plus Minus, the D-pad Up Down Left Right, LStick RStick (stick presses),\n"
  "#   MoveUp MoveDown MoveLeft MoveRight (left stick), CamUp CamDown CamLeft CamRight (right stick),\n"
  "#   AimCenter (puts the mouse-aim gyro back to straight ahead).\n"
  "# Keys: letters and digits, Space Enter Tab Escape Backspace Shift LShift RShift Ctrl LCtrl RCtrl Alt CapsLock,\n"
  "#   Up Down Left Right (arrows), Insert Delete Home End PageUp PageDown, F2 F6 F9 F10 F12, Num0-Num9,\n"
  "#   Comma Period Minus Equals Semicolon Slash Backquote LBracket Backslash RBracket Quote,\n"
  "#   MouseLeft MouseRight MouseMiddle Mouse4 Mouse5 WheelUp WheelDown.\n"
  "# F1, F3, F4, F5, F7, F8, F9 and F11 belong to the runtime (help, screenshot, frame limit, dumps, overlay, capture, recording, fullscreen).\n"
  "\n"
  "[keys]\n"
  "MoveUp = W\n"
  "MoveDown = S\n"
  "MoveLeft = A\n"
  "MoveRight = D\n"
  "A = MouseLeft, Enter\n"
  "B = MouseRight, Backspace\n"
  "X = Q\n"
  "Y = F\n"
  "L = Z\n"
  "R = C\n"
  "ZL = Shift\n"
  "ZR = Space\n"
  "Plus = Escape\n"
  "Minus = Tab\n"
  "Up = Up, 1\n"
  "Down = Down, 2\n"
  "Left = Left, 3\n"
  "Right = Right, 4\n"
  "LStick = Ctrl\n"
  "RStick = MouseMiddle\n"
  "CamUp = I\n"
  "CamDown = K\n"
  "CamLeft = J\n"
  "CamRight = L\n"
  "AimCenter = R\n"
  "\n"
  "[mouse]\n"
  "# aim: gyro (the mouse turns the controller like a pointer. In the game, open the pause menu > Other Settings >\n"
  "#   Gyro and set Gyro Function to On and Cursor Control to Pointer; AimCenter puts the cursor back in the middle),\n"
  "#   stick (the mouse moves the right stick, the camera), off\n"
  "aim = gyro\n"
  "# how far the cursor moves per mouse movement, 0.1 to 10\n"
  "sensitivity = 1.0\n"
  "invert_y = 0\n"
  "\n"
  "[gamepad]\n"
  "# layout: position (the bottom face button is Switch B, like a Pro Controller) or label (Xbox A is Switch A)\n"
  "layout = position\n"
  "# stick deadzone, 0 to 0.9\n"
  "deadzone = 0.15\n";

enum { AIM_OFF, AIM_GYRO, AIM_STICK };
static int g_aim=AIM_GYRO, g_invert_y, g_layout_label;
static double g_sens=1.0, g_deadzone=0.15, g_deadzone_r=0.15, g_cam_x=1.0, g_cam_y=1.0;
static int g_cam_ix, g_cam_iy, g_scheme_pad, g_p1_kb, g_rumble=1, g_rumble_pct=70;   /* the Controls tab */
/* which of the pad's own buttons (hid bits, by position) each Switch button listens to */
static int g_padmap[T_MOVE_UP]; static int g_padmap_done;
static const char* const pad_names[T_MOVE_UP]={"East","South","North","West","LStick","RStick","LB","RB","LT","RT","Start","Back","Left","Up","Right","Down"};
static void padmap_default(void){ for(int i=0;i<T_MOVE_UP;i++) g_padmap[i]=i; g_padmap_done=1; }

static void trim(char* s){ char* e=s+strlen(s); while(e>s && isspace((unsigned char)e[-1])) *--e=0; char* b=s; while(isspace((unsigned char)*b)) b++; if(b!=s) memmove(s,b,strlen(b)+1); }

static void parse_bindings(const char* text){
  char sect[32]="keys"; const char* p=text;
  while(*p){
    char line[512]; size_t n=strcspn(p,"\r\n"); if(n>=sizeof line) n=sizeof line-1; memcpy(line,p,n); line[n]=0; p+=n; while(*p=='\r'||*p=='\n') p++;
    char* c=strchr(line,'#'); if(c) *c=0; trim(line); if(!line[0]) continue;
    if(line[0]=='['){ char* e=strchr(line,']'); if(e){ *e=0; snprintf(sect,sizeof sect,"%s",line+1); trim(sect); } continue; }
    char* eq=strchr(line,'='); if(!eq) continue; *eq=0; char* k=line; char* v=eq+1; trim(k); trim(v);
    if(!_stricmp(sect,"keys")){
      int t=-1; for(int i=0;i<T_N;i++) if(!_stricmp(k,t_names[i])) t=i;
      if(t<0){ LOG("bindings.ini: unknown button '%s'\n",k); continue; }
      memset(g_bind[t],0,sizeof g_bind[t]); int nk=0;
      for(char* tok=strtok(v,", ");tok && nk<MAXK;tok=strtok(NULL,", ")){ int vk=key_from_name(tok);
        if(vk) g_bind[t][nk++]=vk; else LOG("bindings.ini: unknown key '%s' for %s\n",tok,k); }
    } else if(!_stricmp(sect,"mouse")){
      if(!_stricmp(k,"aim")) g_aim= !_stricmp(v,"stick")? AIM_STICK : !_stricmp(v,"off")? AIM_OFF : AIM_GYRO;
      else if(!_stricmp(k,"sensitivity")){ double s=atof(v); if(!(s>=0.1)) s=0.1; if(s>10) s=10; g_sens=s; }
      else if(!_stricmp(k,"invert_y")) g_invert_y=atoi(v)!=0;
    } else if(!_stricmp(sect,"gamepad")){
      if(!_stricmp(k,"layout")) g_layout_label= !_stricmp(v,"label");
      else if(!_stricmp(k,"deadzone")){ double d=atof(v); if(d<0) d=0; if(d>0.9) d=0.9; g_deadzone=d; }
    }
  } }

/* the controls live in Koppile.ini ([Keys], [Mouse aim], [Gamepad], written by kin_ini_write). defaults first, then
   whatever the ini names (kin_ini, also live when the file is edited) */
static int g_defaults_done, g_from_ini;
static void ensure_defaults(void){ if(!g_defaults_done){ g_defaults_done=1; parse_bindings(g_default_bindings); padmap_default(); } }
static void set1(const char* sect, const char* k, const char* v){ char line[700]; snprintf(line,sizeof line,"[%s]\n%s=%s\n",sect,k,v); parse_bindings(line); }

static const struct { const char* key; const char* help; } k_extra[]={
  {"control_scheme","keyboard = keyboard, mouse and gamepad all play; controller = the keyboard and mouse are left alone"},
  {"player1_device","gamepad = the first gamepad is player 1 (with the keyboard and mouse); keyboard = it is player 2"},
  {"camera_sensitivity_x","Camera (right stick) speed, 1 to 20, 10 = the game's own. Above 10 a stick reaches full speed sooner"},{"camera_sensitivity_y",NULL},
  {"camera_invert_x","1 = the camera turns the other way"},{"camera_invert_y",NULL},
  {"deadzone_right","Right stick dead zone, 0 to 0.9"},
  {"vibration","1 = gamepads vibrate when the game asks"},{"vibration_strength","0 to 100"},
};
int kin_known(const char* k){
  for(size_t i=0;i<sizeof k_extra/sizeof k_extra[0];i++) if(!_stricmp(k,k_extra[i].key)) return 1;
  if(!_strnicmp(k,"pad_",4)) for(int i=0;i<T_MOVE_UP;i++) if(!_stricmp(k+4,t_names[i])) return 1;
  for(int i=0;i<T_N;i++) if(!_stricmp(k,t_names[i])) return 1;
  return !_stricmp(k,"mouse_aim") || !_stricmp(k,"mouse_aim_sensitivity") || !_stricmp(k,"mouse_aim_invert_y") ||
         !_stricmp(k,"gamepad_layout") || !_stricmp(k,"gamepad_deadzone"); }

int kin_ini(const char* k, const char* v){
  ensure_defaults();
  for(int i=0;i<T_N;i++) if(!_stricmp(k,t_names[i])){ set1("keys",t_names[i],v); g_from_ini=1; return 1; }
  if(!_strnicmp(k,"pad_",4)) for(int i=0;i<T_MOVE_UP;i++) if(!_stricmp(k+4,t_names[i])){ for(int p=0;p<T_MOVE_UP;p++) if(!_stricmp(v,pad_names[p])) g_padmap[i]=p; if(!_stricmp(v,"none")) g_padmap[i]=-1; return 1; }
  int iv=atoi(v);
  if(!_stricmp(k,"control_scheme")){ g_scheme_pad=!_stricmp(v,"controller"); return 1; }
  if(!_stricmp(k,"player1_device")){ g_p1_kb=!_stricmp(v,"keyboard"); return 1; }
  if(!_stricmp(k,"camera_sensitivity_x")){ if(iv<1) iv=1; if(iv>20) iv=20; g_cam_x=iv/10.0; return 1; }
  if(!_stricmp(k,"camera_sensitivity_y")){ if(iv<1) iv=1; if(iv>20) iv=20; g_cam_y=iv/10.0; return 1; }
  if(!_stricmp(k,"camera_invert_x")){ g_cam_ix=iv!=0; return 1; }
  if(!_stricmp(k,"camera_invert_y")){ g_cam_iy=iv!=0; return 1; }
  if(!_stricmp(k,"deadzone_right")){ double d=atof(v); if(d<0) d=0; if(d>0.9) d=0.9; g_deadzone_r=d; return 1; }
  if(!_stricmp(k,"vibration")){ g_rumble=iv!=0; return 1; }
  if(!_stricmp(k,"vibration_strength")){ if(iv<0) iv=0; if(iv>100) iv=100; g_rumble_pct=iv; return 1; }
  if(!_stricmp(k,"mouse_aim")) set1("mouse","aim",v);
  else if(!_stricmp(k,"mouse_aim_sensitivity")) set1("mouse","sensitivity",v);
  else if(!_stricmp(k,"mouse_aim_invert_y")) set1("mouse","invert_y",v);
  else if(!_stricmp(k,"gamepad_layout")) set1("gamepad","layout",v);
  else if(!_stricmp(k,"gamepad_deadzone")) set1("gamepad","deadzone",v);
  else return 0;
  return 1; }

static const char* key_name(int vk, char* buf){
  if((vk>='A' && vk<='Z') || (vk>='0' && vk<='9')){ buf[0]=(char)vk; buf[1]=0; return buf; }
  for(size_t i=0;i<sizeof k_names/sizeof k_names[0];i++) if(k_names[i].vk==vk) return k_names[i].n;
  return "?"; }

void kin_ini_write(FILE* f){
  ensure_defaults();
  fprintf(f,"\n[Keys]\n");
  fprintf(f,"; Keyboard and mouse buttons for player 1. Each line: <Switch Pro Controller button>=<key>, <key>, ... (up to 4).\n");
  fprintf(f,";   Buttons: A B X Y L R ZL ZR Plus Minus, the D-pad Up Down Left Right, LStick RStick (stick presses),\n");
  fprintf(f,";   MoveUp MoveDown MoveLeft MoveRight (left stick), CamUp CamDown CamLeft CamRight (right stick),\n");
  fprintf(f,";   AimCenter (puts the mouse-aim cursor back in the middle).\n");
  fprintf(f,";   Keys: letters and digits, Space Enter Tab Escape Backspace Shift LShift RShift Ctrl LCtrl RCtrl Alt CapsLock,\n");
  fprintf(f,";   Up Down Left Right (arrows), Insert Delete Home End PageUp PageDown, F2 F6 F9 F10 F12, Num0-Num9,\n");
  fprintf(f,";   Comma Period Minus Equals Semicolon Slash Backquote LBracket Backslash RBracket Quote,\n");
  fprintf(f,";   MouseLeft MouseRight MouseMiddle Mouse4 Mouse5 WheelUp WheelDown. Leave a value empty for no key.\n");
  fprintf(f,";   F1, F3, F4, F5, F7, F8, F9 and F11 belong to the runtime (help, screenshot, frame limit, dumps, overlay, capture, recording, fullscreen).\n");
  for(int t=0;t<T_N;t++){ char line[200]; int o=0; line[0]=0;
    for(int k=0;k<MAXK && g_bind[t][k];k++){ char b[4]; o+=snprintf(line+o,sizeof line-o,"%s%s",k?", ":"",key_name(g_bind[t][k],b)); }
    fprintf(f,"%s=%s\n",t_names[t],line); }
  fprintf(f,"\n[Mouse aim]\n");
  fprintf(f,"; gyro = the mouse turns the controller like a pointer. In the game, open the pause menu > Other Settings > Gyro\n");
  fprintf(f,";   and set Gyro Function to On and Cursor Control to Pointer (AimCenter recentres it).\n");
  fprintf(f,";   stick = the mouse moves the right stick (the camera), off = the mouse does nothing\n");
  fprintf(f,"mouse_aim=%s\n",g_aim==AIM_GYRO?"gyro":g_aim==AIM_STICK?"stick":"off");
  fprintf(f,"; How far the cursor moves per mouse movement, 0.1 to 10\nmouse_aim_sensitivity=%.2f\n",g_sens);
  fprintf(f,"; 1 = moving the mouse up aims down\nmouse_aim_invert_y=%d\n",g_invert_y);
  fprintf(f,"\n[Gamepad]\n");
  fprintf(f,"; Gamepads: the first is player 1 (with the keyboard and mouse), the second is player 2.\n");
  fprintf(f,"; position = the bottom face button is Switch B, like a Pro Controller; label = Xbox A is Switch A\n");
  fprintf(f,"gamepad_layout=%s\n",g_layout_label?"label":"position");
  fprintf(f,"; Left stick dead zone, 0 to 0.9\ngamepad_deadzone=%.2f\n",g_deadzone);
  const char* vals[9]; char b[5][16]; vals[0]=g_scheme_pad?"controller":"keyboard"; vals[1]=g_p1_kb?"keyboard":"gamepad"; snprintf(b[0],16,"%d",(int)(g_cam_x*10+.5)); snprintf(b[1],16,"%d",(int)(g_cam_y*10+.5)); vals[2]=b[0]; vals[3]=b[1]; vals[4]=g_cam_ix?"1":"0"; vals[5]=g_cam_iy?"1":"0"; snprintf(b[2],16,"%.2f",g_deadzone_r); vals[6]=b[2]; vals[7]=g_rumble?"1":"0"; snprintf(b[3],16,"%d",g_rumble_pct); vals[8]=b[3];
  for(int i=0;i<9;i++){ if(k_extra[i].help) fprintf(f,"; %s\n",k_extra[i].help); fprintf(f,"%s=%s\n",k_extra[i].key,vals[i]); }
  fprintf(f,"\n[Gamepad buttons]\n; Which gamepad button each Switch button listens to: East South North West (the face buttons by place), LB RB LT RT,\n;   LStick RStick (presses), Start Back, Left Up Right Down (D-pad), or none\n");
  for(int i=0;i<T_MOVE_UP;i++) fprintf(f,"pad_%s=%s\n",t_names[i],g_padmap[i]<0? "none" : pad_names[g_padmap[i]]); }
/* ---- the menu's remap pages */
int kin_actions(void){ return T_N; }
const char* kin_action(int i){ static const char* const n[T_N]={"Throw / confirm (A)","Whistle / back (B)","Charge (X)","Switch leader / use item (Y)","Left stick press","Right stick press","Pick what to throw, previous (L)","Pick what to throw, next (R)","Reset camera (ZL)","Lock on (ZR)","Pause (Plus)","KopPad (Minus)","Dodge left","Hints (D-pad up)","Dodge right","D-pad down","Move up","Move down","Move left","Move right","Camera up","Camera down","Camera left","Camera right","Mouse aim: to the middle"}; return i>=0&&i<T_N? n[i] : ""; }
const char* kin_action_key(int i){ static char o[200]; int n=0; o[0]=0; char b[4]; for(int k=0;k<MAXK&&g_bind[i][k];k++) n+=snprintf(o+n,sizeof o-n,"%s%s",k?", ":"",key_name(g_bind[i][k],b)); return o[0]? o : "none"; }
const char* kin_action_pad(int i){ return i<T_MOVE_UP && g_padmap[i]>=0? pad_names[g_padmap[i]] : "none"; }
const char* kin_action_name(int i){ return t_names[i]; }
int kin_key_ok(int vk){ if((vk>='A'&&vk<='Z')||(vk>='0'&&vk<='9')) return 1; for(size_t i=0;i<sizeof k_names/sizeof k_names[0];i++) if(k_names[i].vk==vk) return 1; return 0; }
void kin_bind_key(int a, int vk){ for(int t=0;t<T_N;t++) if(t!=a){ int w=0; for(int k=0;k<MAXK&&g_bind[t][k];k++) if(g_bind[t][k]!=vk) g_bind[t][w++]=g_bind[t][k]; while(w<MAXK) g_bind[t][w++]=0; }
  memset(g_bind[a],0,sizeof g_bind[a]); g_bind[a][0]=vk; }
void kin_bind_pad(int a, int p){ if(a>=T_MOVE_UP) return; for(int t=0;t<T_MOVE_UP;t++) if(t!=a && g_padmap[t]==p) g_padmap[t]=g_padmap[a]; g_padmap[a]=p; }
void kin_defaults(void){ memset(g_bind,0,sizeof g_bind); int a=g_aim, iy=g_invert_y, ll=g_layout_label; double s=g_sens, d=g_deadzone; parse_bindings(g_default_bindings); g_aim=a; g_invert_y=iy; g_layout_label=ll; g_sens=s; g_deadzone=d; padmap_default(); }
static u64 pad_remap(u64 b){ u64 o=0; for(int i=0;i<T_MOVE_UP;i++) if(g_padmap[i]>=0 && (b>>g_padmap[i]&1)) o|=1ull<<i; return o; }

static void load_bindings(void){
  ensure_defaults();
  /* a bindings.ini from an earlier version: taken over into Koppile.ini once, then renamed */
  FILE* f=fopen("bindings.ini","rb");
  if(f){ fseek(f,0,SEEK_END); long n=ftell(f); fseek(f,0,SEEK_SET);
    if(n>=0 && n<=1<<20){ char* t=malloc(n+1); if(t){ n=(long)fread(t,1,n,f); t[n]=0;
        if(!g_from_ini) parse_bindings(t);
        free(t); } }
    fclose(f);
    remove("bindings.ini.old"); rename("bindings.ini","bindings.ini.old");
    extern volatile int g_ini_dirty; g_ini_dirty=1;   /* rewrite Koppile.ini with them */
    LOG("input: %s the old bindings.ini (renamed bindings.ini.old); controls are in Koppile.ini now\n",g_from_ini?"left out":"took over"); }
  LOG("input: controls from Koppile.ini (mouse aim: %s, sensitivity %.2f)\n",g_aim==AIM_GYRO?"gyro":g_aim==AIM_STICK?"stick":"off",g_sens); }

/* ------------------------------------------------------------------ SDL3 gamepads */
#ifdef SWR_HAVE_SDL3
#define MAXPADS 8
static SDL_Gamepad* g_pads[MAXPADS];
static int g_pad_player[MAXPADS];   /* 0 player 1, 1 player 2, -1 none (a third pad) */
static int g_sdl_ok;
static u64 g_next_scan;

static int player_taken(int p){ for(int k=0;k<MAXPADS;k++) if(g_pads[k] && g_pad_player[k]==p) return 1; return 0; }

static void scan_pads(void){
  int n=0; SDL_JoystickID* ids=SDL_GetGamepads(&n); if(!ids) return;
  for(int i=0;i<n;i++){ int have=0;
    for(int k=0;k<MAXPADS;k++) if(g_pads[k] && SDL_GetGamepadID(g_pads[k])==ids[i]) have=1;
    if(have) continue;
    for(int k=0;k<MAXPADS;k++) if(!g_pads[k]){ g_pad_player[k]=-1; g_pads[k]=SDL_OpenGamepad(ids[i]);
      if(g_pads[k]){ g_pad_player[k]= !player_taken(0) && !g_p1_kb? 0 : !player_taken(1)? 1 : -1;
        if(g_pad_player[k]>=0) LOG("input: gamepad connected: %s (player %d)\n",SDL_GetGamepadName(g_pads[k]),g_pad_player[k]+1);
        else LOG("input: gamepad connected: %s (not used: two players already have one)\n",SDL_GetGamepadName(g_pads[k])); }
      break; } }
  SDL_free(ids);
  for(int k=0;k<MAXPADS;k++) if(g_pads[k] && !SDL_GamepadConnected(g_pads[k])){
    LOG("input: gamepad disconnected (player %d)\n",g_pad_player[k]+1); SDL_CloseGamepad(g_pads[k]); g_pads[k]=NULL; g_pad_player[k]=-1; } }

static i32 stick(Sint16 v, int flip, double dz){ double d=v/32767.0; if(flip) d=-d; if(d>1) d=1; if(d<-1) d=-1;
  double a=fabs(d); if(a<dz) return 0; d=(d>0?1:-1)*(a-dz)/(1-dz); return (i32)(d*32767); }

/* one pad's buttons (hid bits) and sticks */
static void read_pad(SDL_Gamepad* g, u64* bp, i32* plx, i32* ply, i32* prx, i32* pry){
  u64 b=0;
  int south=SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_SOUTH), east=SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_EAST);
  int west=SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_WEST), north=SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_NORTH);
  if(g_layout_label){ if(south) b|=1ull<<T_A; if(east) b|=1ull<<T_B; if(north) b|=1ull<<T_Y; if(west) b|=1ull<<T_X; }
  else { if(east) b|=1ull<<T_A; if(south) b|=1ull<<T_B; if(north) b|=1ull<<T_X; if(west) b|=1ull<<T_Y; }
  if(SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_LEFT_STICK)) b|=1ull<<T_LSTICK;
  if(SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_RIGHT_STICK)) b|=1ull<<T_RSTICK;
  if(SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) b|=1ull<<T_L;
  if(SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) b|=1ull<<T_R;
  if(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_LEFT_TRIGGER)>8000) b|=1ull<<T_ZL;
  if(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)>8000) b|=1ull<<T_ZR;
  if(SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_START)) b|=1ull<<T_PLUS;
  if(SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_BACK)) b|=1ull<<T_MINUS;
  if(SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_DPAD_LEFT)) b|=1ull<<T_LEFT;
  if(SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_DPAD_UP)) b|=1ull<<T_UP;
  if(SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) b|=1ull<<T_RIGHT;
  if(SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_DPAD_DOWN)) b|=1ull<<T_DOWN;
  *bp|=b;
  i32 a=stick(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_LEFTX),0,g_deadzone), c=stick(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_LEFTY),1,g_deadzone);
  if(a||c){ *plx=a; *ply=c; }
  a=stick(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_RIGHTX),0,g_deadzone_r); c=stick(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_RIGHTY),1,g_deadzone_r);
  if(a||c){ *prx=a; *pry=c; } }
#endif

/* the menu reads every pad as it is, without the player's own button mapping */
int kin_menu_pad(u64* b, i32* lx, i32* ly){ *b=0; *lx=*ly=0; int n=0;
#ifdef SWR_HAVE_SDL3
  extern int backend_focused(void); if(!g_sdl_ok || !backend_focused()) return 0;
  for(int k=0;k<MAXPADS;k++) if(g_pads[k]){ i32 rx=0, ry=0; int ll=g_layout_label; read_pad(g_pads[k],b,lx,ly,&rx,&ry); (void)ll; n++; }
#endif
  return n; }
/* how many gamepads are plugged in */
int kin_pads(void){ int n=0;
#ifdef SWR_HAVE_SDL3
  if(g_sdl_ok) for(int k=0;k<MAXPADS;k++) if(g_pads[k]) n++;
#endif
  return n; }
/* the game's vibration, on one player's pad: amplitudes 0 to 1 */
void kin_rumble(int player, float lo, float hi){
#ifdef SWR_HAVE_SDL3
  if(!g_sdl_ok) return; float s=g_rumble? g_rumble_pct/100.f : 0; if(lo>1) lo=1; if(hi>1) hi=1;
  for(int k=0;k<MAXPADS;k++) if(g_pads[k] && g_pad_player[k]==player) SDL_RumbleGamepad(g_pads[k],(Uint16)(lo*s*65535),(Uint16)(hi*s*65535),200);
#else
  (void)player; (void)lo; (void)hi;
#endif
}
/* SendVibrationValue: the handle's bytes are the style, the npad (0 No1, 1 No2, 0x20 handheld) and the side. the two
   sides are joined: a pad has one strong and one weak motor. sent on when the sum changes, or every 100 ms */
void hid_rumble(u32 h, const float* v){
  static float st[2][2][2], sent[2][2]; static u64 t[2]; int np=(h>>8)&0xFF, side=(h>>16)&1, p= np==1? 1 : 0; if(np!=0 && np!=1 && np!=0x20) return;
  st[p][side][0]=v[0]; st[p][side][1]=v[2]; float lo=st[p][0][0]>st[p][1][0]? st[p][0][0] : st[p][1][0], hi=st[p][0][1]>st[p][1][1]? st[p][0][1] : st[p][1][1];
  u64 now=plat_ns(); if(lo==sent[p][0] && hi==sent[p][1] && (now-t[p]<100000000ull || (lo<=0 && hi<=0))) return;
  sent[p][0]=lo; sent[p][1]=hi; t[p]=now; { static int said; if(!said && (lo>0||hi>0)){ said=1; LOG("input: the game vibrates (player %d, %.2f %.2f)\n",p+1,lo,hi); } }
  kin_rumble(p,lo,hi); }
/* player 2: the second gamepad only. returns 1 while one is plugged in (its state is idle while the window isn't
   focused). call after kin_poll, which scans the pads */
int kin_poll2(int focused, u64* buttons, i32* lx, i32* ly, i32* rx, i32* ry){
  *buttons=0; *lx=*ly=*rx=*ry=0;
#ifdef SWR_HAVE_SDL3
  if(!g_sdl_ok) return 0;
  for(int k=0;k<MAXPADS;k++) if(g_pads[k] && g_pad_player[k]==1){ if(focused){ read_pad(g_pads[k],buttons,lx,ly,rx,ry); *buttons=pad_remap(*buttons); } return 1; }
#else
  (void)focused;
#endif
  return 0; }

int kin_has_sdl(void){
#ifdef SWR_HAVE_SDL3
  return g_sdl_ok;
#else
  return 0;
#endif
}

void kin_init(void){
  load_bindings();
#ifdef SWR_HAVE_SDL3
  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");   /* the window is ours, not SDL's: focus is checked by the backend */
  if(SDL_Init(SDL_INIT_GAMEPAD)){ g_sdl_ok=1; LOG("input: SDL %d.%d.%d gamepads\n",SDL_MAJOR_VERSION,SDL_MINOR_VERSION,SDL_MICRO_VERSION); }
  else LOG("input: SDL gamepads unavailable: %s\n",SDL_GetError());
#endif
}

int kin_mouse_aim(void){ return g_scheme_pad? AIM_OFF : g_aim; }   /* 0 off, 1 gyro, 2 stick */

static double g_yaw, g_pitch;   /* where the virtual controller points, in revolutions from the centre */
void kin_recenter(void){ g_yaw=g_pitch=0; }

static volatile LONG g_wheel_up, g_wheel_down;
void kin_wheel(int delta){ if(delta>0) InterlockedIncrement(&g_wheel_up); else if(delta<0) InterlockedIncrement(&g_wheel_down); }

static int key_down(int vk, int wu, int wd){
  if(vk==VK_WHEEL_UP) return wu; if(vk==VK_WHEEL_DOWN) return wd;
  return (GetAsyncKeyState(vk)&0x8000)!=0; }

/* one poll per frame. dx/dy: raw mouse movement since the last poll, dt: seconds since then */
void kin_poll(int focused, long dx, long dy, double dt, u64* buttons, i32* lx, i32* ly, i32* rx, i32* ry, float gyro[3], int* recenter){
  u64 b=0; int axk[8]={0};
  /* the wheel holds its button for 3 polls per notch so the game sees it */
  static int wu_left, wd_left;
  LONG u=InterlockedExchange(&g_wheel_up,0), d=InterlockedExchange(&g_wheel_down,0);
  if(u) wu_left=3; if(d) wd_left=3;
  int wu=wu_left>0, wd=wd_left>0; if(wu_left>0) wu_left--; if(wd_left>0) wd_left--;
  *recenter=0;
  if(focused){
    if(!g_scheme_pad) for(int t=0;t<T_N;t++) for(int k=0;k<MAXK && g_bind[t][k];k++) if(key_down(g_bind[t][k],wu,wd)){
      if(t<=T_DOWN) b|=1ull<<t; else if(t<=T_CAM_RIGHT) axk[t-T_MOVE_UP]=1; else if(t==T_AIM_CENTER) *recenter=1; break; }
  }
  i32 klx=(axk[3]-axk[2])*32767, kly=(axk[0]-axk[1])*32767, krx=(axk[7]-axk[6])*32767, kry=(axk[4]-axk[5])*32767;
  i32 plx=0, ply=0, prx=0, pry=0;
#ifdef SWR_HAVE_SDL3
  if(g_sdl_ok){
    u64 now=plat_ns(); if(now>=g_next_scan){ g_next_scan=now+1000000000ull; scan_pads(); }
    SDL_UpdateGamepads();
    { static int was=-1; if(was!=g_p1_kb){ was=g_p1_kb; int p=g_p1_kb; for(int k=0;k<MAXPADS;k++) if(g_pads[k]){ g_pad_player[k]= p<2? p : -1; p++; } } }   /* player 1 device: the pads' players move over by one */
    u64 pb=0; if(focused) for(int k=0;k<MAXPADS;k++) if(g_pads[k] && g_pad_player[k]==0) read_pad(g_pads[k],&pb,&plx,&ply,&prx,&pry);
    b|=pad_remap(pb);
  }
#endif
  *lx= plx||ply? plx : klx; *ly= plx||ply? ply : kly;
  *rx= prx||pry? prx : krx; *ry= prx||pry? pry : kry;
  if(*rx||*ry){ double x=*rx*g_cam_x*(g_cam_ix?-1:1), y=*ry*g_cam_y*(g_cam_iy?-1:1); if(x>32767) x=32767; if(x<-32767) x=-32767; if(y>32767) y=32767; if(y<-32767) y=-32767; *rx=(i32)x; *ry=(i32)y; }
  gyro[0]=gyro[1]=gyro[2]=0;
  if(*recenter) g_yaw=g_pitch=0;
  double yaw=g_yaw, pitch=g_pitch;
  if(dt>0 && (dx||dy)){   /* the backend only collects mouse movement while the window has focus */
    double my= g_invert_y? dy : -dy;   /* screen y grows down: moving the mouse up aims up */
    if(g_scheme_pad) (void)my; else if(g_aim==AIM_GYRO){
      /* measured in Pikmin 3 Deluxe's pointer mode (docs/research.md): turning around the six-axis z axis
         moves the cursor right for a positive rate, around x moves it down, around y (roll) does nothing;
         near the middle one degree is about 59 pixels at 1280x720. 1.0 sensitivity: about one pixel per mouse
         count. no clamp here: the game takes its own pointer centre (it moves after scenes), so a limit counted
         from ours ended up blocking one side; the game keeps the cursor on screen itself */
      double rev=g_sens/(360.0*59.0);
      double ny=yaw+dx*rev, np=pitch-my*rev;
      gyro[2]=(float)((ny-yaw)/dt); gyro[0]=(float)((np-pitch)/dt);
      g_yaw=ny; g_pitch=np;
    } else if(g_aim==AIM_STICK && !(prx||pry)){
      double s=32767.0*0.004*g_sens/dt*0.016;   /* about full tilt at 250 counts per frame-time */
      double x=dx*s, y=my*s; if(x>32767) x=32767; if(x<-32767) x=-32767; if(y>32767) y=32767; if(y<-32767) y=-32767;
      *rx=(i32)x; *ry=(i32)y;
    }
  }
  *buttons=b;
}
