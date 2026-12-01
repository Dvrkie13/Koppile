// Koppile launcher: a native window that shows launcher/launcher.html in WebView2 and does the real work behind it.
// It holds no game data and downloads nothing itself. Part of Koppile (AGPL-3.0).
//
//   KoppileLauncher.exe [--root <repo>] [--work <folder>]
//
// root: the folder with launcher/, tools/ and recompiler/ (default: looked for upwards from the exe).
// work: where the dump, the build and the game folder go (default <root>\build).
// KOPPILE_LAUNCHER_TEST=<folder>: scripted test mode, see launcher/README.md.
#include "app.h"
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>
#include <wrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <dwmapi.h>
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

fs::path g_root, g_work, g_game, g_test;
HWND g_hwnd;
static ComPtr<ICoreWebView2Controller> g_ctl;
static ComPtr<ICoreWebView2> g_web;
static bool g_page_ready;
static std::vector<std::wstring> g_queue;
static const wchar_t* HOST = L"https://koppile.launcher/";

// ---------------------------------------------------------------- strings

std::wstring wide(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n); return w;
}
std::string utf8(const std::wstring& w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr); return s;
}
std::string js(const std::string& s) {                    // a JSON string
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
    else if (c < 32) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
    else o += (char)c;
  }
  return o + "\"";
}
std::string read_text(const fs::path& p) {
  std::ifstream f(p, std::ios::binary); std::string s((std::istreambuf_iterator<char>(f)), {}); return s;
}
bool write_text(const fs::path& p, const std::string& s) { // whole file or nothing
  std::error_code e; fs::create_directories(p.parent_path(), e);
  fs::path t = p; t += L".tmp";
  { std::ofstream f(t, std::ios::binary | std::ios::trunc); f << s; f.flush(); if (!f) return false; }
  return MoveFileExW(t.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

// ---------------------------------------------------------------- to the page

void post(const std::string& json) { PostMessageW(g_hwnd, WM_APP_JSON, 0, (LPARAM) new std::wstring(wide(json))); }
void post_text(const char* type, const std::string& v) { post(std::string("{\"t\":") + js(type) + ",\"v\":" + js(v) + "}"); }

static std::wstring test_answer(const char* file, const wchar_t* dflt) {  // test mode: next line of <file>
  fs::path p = g_test / file; std::string s = read_text(p); if (s.empty()) return dflt;
  size_t e = s.find('\n'); std::string l = s.substr(0, e); while (!l.empty() && l.back() == '\r') l.pop_back();
  write_text(p, e == std::string::npos ? "" : s.substr(e + 1)); return wide(l);
}
static void test_log(const std::string& s) { std::ofstream f(g_test / "out.txt", std::ios::app | std::ios::binary); f << s << "\n"; }

int ask(const std::wstring& text, UINT flags) {            // a message box; scripted in test mode
  if (!g_test.empty()) {
    test_log("dialog: " + utf8(text));
    if ((flags & MB_TYPEMASK) == MB_OK) return IDOK;
    return test_answer("ask.txt", L"yes") == L"yes" ? ((flags & MB_TYPEMASK) == MB_YESNO ? IDYES : IDOK)
                                                    : ((flags & MB_TYPEMASK) == MB_YESNO ? IDNO : IDCANCEL);
  }
  return MessageBoxW(g_hwnd, text.c_str(), L"Koppile", flags);
}
void tell(const std::string& text) { PostMessageW(g_hwnd, WM_APP_TELL, 0, (LPARAM) new std::wstring(wide(text))); }

// Slow file work goes one at a time on its own thread, never on the window's.
void work(std::function<void()> f) {
  std::thread([f] {
    static std::mutex m; std::lock_guard<std::mutex> l(m);
    try { f(); } catch (const std::exception& e) { tell(std::string("That didn't work: ") + e.what()); }
  }).detach();
}

// ---------------------------------------------------------------- pickers

// One file or folder. Empty when cancelled.
std::wstring pick(const wchar_t* title, bool folder, const COMDLG_FILTERSPEC* types, UINT ntypes, const std::wstring& last) {
  if (!g_test.empty()) { std::wstring a = test_answer("pick.txt", L""); test_log("pick: " + utf8(title) + " -> " + utf8(a)); return a; }
  ComPtr<IFileOpenDialog> d; std::wstring out;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
  DWORD o = 0; d->GetOptions(&o);
  d->SetOptions(o | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST) | FOS_DONTADDTORECENT);
  d->SetTitle(title);
  if (!folder && ntypes) d->SetFileTypes(ntypes, types);
  if (!last.empty()) {
    fs::path p(last); ComPtr<IShellItem> dir; fs::path at = folder ? p : p.parent_path();
    if (SUCCEEDED(SHCreateItemFromParsingName(at.c_str(), nullptr, IID_PPV_ARGS(&dir)))) d->SetFolder(dir.Get());
    if (!folder) d->SetFileName(p.filename().c_str());
  }
  if (FAILED(d->Show(g_hwnd))) return out;
  ComPtr<IShellItem> it; if (FAILED(d->GetResult(&it))) return out;
  PWSTR s = nullptr; if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &s)) && s) { out = s; CoTaskMemFree(s); }
  return out;
}
// Any number of files.
std::vector<std::wstring> pick_many(const wchar_t* title, const COMDLG_FILTERSPEC* types, UINT ntypes, const std::wstring& last) {
  std::vector<std::wstring> out;
  if (!g_test.empty()) {                                  // test mode: one line, files separated by |
    std::wstring a = test_answer("pick.txt", L""), f; test_log("pick: " + utf8(title) + " -> " + utf8(a));
    std::wistringstream in(a); while (std::getline(in, f, L'|')) if (!f.empty()) out.push_back(f);
    return out;
  }
  ComPtr<IFileOpenDialog> d;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
  DWORD o = 0; d->GetOptions(&o); d->SetOptions(o | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_ALLOWMULTISELECT | FOS_DONTADDTORECENT);
  d->SetTitle(title); d->SetFileTypes(ntypes, types);
  ComPtr<IShellItem> dir; if (!last.empty() && SUCCEEDED(SHCreateItemFromParsingName(fs::path(last).parent_path().c_str(), nullptr, IID_PPV_ARGS(&dir)))) d->SetFolder(dir.Get());
  if (FAILED(d->Show(g_hwnd))) return out;
  ComPtr<IShellItemArray> items; DWORD n = 0; if (FAILED(d->GetResults(&items)) || FAILED(items->GetCount(&n))) return out;
  for (DWORD i = 0; i < n; i++) {
    ComPtr<IShellItem> it; PWSTR s = nullptr;
    if (SUCCEEDED(items->GetItemAt(i, &it)) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &s)) && s) { out.push_back(s); CoTaskMemFree(s); }
  }
  return out;
}
void open_folder(const fs::path& p) {
  std::error_code e; fs::create_directories(p, e);
  if (!g_test.empty()) { test_log("open: " + utf8(p.wstring())); return; }
  ShellExecuteW(g_hwnd, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

static void copy_to_clipboard(const std::string& text) {
  if (!g_test.empty()) { write_text(g_test / "clipboard.txt", text); return; }
  if (!OpenClipboard(g_hwnd)) return;
  EmptyClipboard(); std::wstring w = wide(text); size_t n = (w.size() + 1) * 2;
  if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, n)) { memcpy(GlobalLock(h), w.c_str(), n); GlobalUnlock(h); SetClipboardData(CF_UNICODETEXT, h); }
  CloseClipboard();
}

// ---------------------------------------------------------------- from the page

static std::vector<std::string> split(const std::string& s) {
  std::vector<std::string> o; size_t a = 0;
  for (;;) { size_t b = s.find('\t', a); o.push_back(s.substr(a, b - a)); if (b == std::string::npos) return o; a = b + 1; }
}

static void on_message(const std::string& msg) {
  auto a = split(msg); const std::string& op = a[0]; std::string x = a.size() > 1 ? a[1] : "", y = a.size() > 2 ? a[2] : "";
  if (op == "ready") {
    g_page_ready = true; for (auto& q : g_queue) g_web->PostWebMessageAsJson(q.c_str()); g_queue.clear();
    post(std::string("{\"t\":\"hello\",\"version\":") + js(KOPPILE_VERSION) + "}");
    flow_status(); mods_send(); saves_send(); settings_send();
  }
  else if (op == "pick") flow_pick();
  else if (op == "build") flow_build();
  else if (op == "play") flow_play();
  else if (op == "copylog") { copy_to_clipboard(flow_log()); post_text("copied", ""); }
  else if (op == "mods") mods_send();
  else if (op == "mod_on") mods_set(x, y == "1");
  else if (op == "mod_move") mods_move(x, atoi(y.c_str()));
  else if (op == "mod_remove") mods_remove(x);
  else if (op == "mod_add") { std::wstring p = pick(L"Add a mod: pick its folder (with romfs or exefs inside)", true, nullptr, 0, L""); if (!p.empty()) mods_add(p); }
  else if (op == "mods_open") open_folder(g_game / L"mods");
  else if (op == "saves") saves_send();
  else if (op == "backup") saves_backup();
  else if (op == "restore") saves_restore(x);
  else if (op == "save_delete") saves_delete(x);
  else if (op == "import") { std::wstring p = pick(L"Import a save: pick the Yuzu or Ryujinx save folder", true, nullptr, 0, L""); if (!p.empty()) saves_import(p); }
  else if (op == "saves_open") open_folder(g_game / L"Koppile_data" / L"save");
  else if (op == "settings") settings_send();
  else if (op == "set") settings_set(x, y);
}

// ---------------------------------------------------------------- test mode (KOPPILE_LAUNCHER_TEST)

static void test_shot(const std::string& name) {
  ComPtr<IStream> st; fs::path p = g_test / (name + ".png");
  if (FAILED(SHCreateStreamOnFileEx(p.c_str(), STGM_READWRITE | STGM_CREATE, FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &st))) return;
  g_web->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, st.Get(),
    Callback<ICoreWebView2CapturePreviewCompletedHandler>([name, st](HRESULT r) -> HRESULT {
      st->Commit(STGC_DEFAULT); test_log("shot " + name + (SUCCEEDED(r) ? " ok" : " failed")); return S_OK; }).Get());
}
static void test_poll() {
  fs::path p = g_test / "cmd.txt"; std::error_code e; if (!g_web || !fs::exists(p, e)) return;
  std::string s = read_text(p); fs::remove(p, e); std::istringstream in(s); std::string l;
  while (std::getline(in, l)) {
    while (!l.empty() && l.back() == '\r') l.pop_back();
    if (l.rfind("js ", 0) == 0) {
      std::string code = l.substr(3);
      g_web->ExecuteScript(wide(code).c_str(), Callback<ICoreWebView2ExecuteScriptCompletedHandler>([code](HRESULT, LPCWSTR r) -> HRESULT {
        test_log("js " + code.substr(0, 60) + " = " + utf8(r ? r : L"")); return S_OK; }).Get());
    }
    else if (l.rfind("shot ", 0) == 0) test_shot(l.substr(5));
    else if (l == "quit") PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
  }
}

// ---------------------------------------------------------------- the window

static void fit() { if (g_ctl) { RECT r; GetClientRect(g_hwnd, &r); g_ctl->put_Bounds(r); } }

static void script_dialog(ICoreWebView2ScriptDialogOpeningEventArgs* a) {   // confirm() and alert() from the page
  ComPtr<ICoreWebView2ScriptDialogOpeningEventArgs> args(a); ComPtr<ICoreWebView2Deferral> d; a->GetDeferral(&d);
  PostMessageW(g_hwnd, WM_APP_CALL, 0, (LPARAM) new std::function<void()>([args, d] {
    COREWEBVIEW2_SCRIPT_DIALOG_KIND k; args->get_Kind(&k); PWSTR m = nullptr; args->get_Message(&m);
    std::wstring text = m ? m : L""; CoTaskMemFree(m);
    if (k == COREWEBVIEW2_SCRIPT_DIALOG_KIND_CONFIRM) { if (ask(text, MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) == IDOK) args->Accept(); }
    else { if (k == COREWEBVIEW2_SCRIPT_DIALOG_KIND_ALERT) ask(text, MB_OK | MB_ICONINFORMATION); args->Accept(); }
    d->Complete();
  }));
}

static void web_ready() {
  ComPtr<ICoreWebView2Settings> s; g_web->get_Settings(&s);
  s->put_AreDevToolsEnabled(FALSE); s->put_AreDefaultContextMenusEnabled(FALSE); s->put_IsStatusBarEnabled(FALSE);
  s->put_IsZoomControlEnabled(FALSE); s->put_AreDefaultScriptDialogsEnabled(FALSE); s->put_AreHostObjectsAllowed(FALSE);
  ComPtr<ICoreWebView2Settings3> s3; if (SUCCEEDED(s.As(&s3))) s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
  ComPtr<ICoreWebView2Settings4> s4; if (SUCCEEDED(s.As(&s4))) { s4->put_IsPasswordAutosaveEnabled(FALSE); s4->put_IsGeneralAutofillEnabled(FALSE); }
  ComPtr<ICoreWebView2Settings8> s8; if (SUCCEEDED(s.As(&s8))) s8->put_IsReputationCheckingRequired(FALSE);
  ComPtr<ICoreWebView2Controller2> c2; if (SUCCEEDED(g_ctl.As(&c2))) { COREWEBVIEW2_COLOR c{255, 10, 36, 18}; c2->put_DefaultBackgroundColor(c); }
  ComPtr<ICoreWebView2_3> w3; if (FAILED(g_web.As(&w3))) return;
  w3->SetVirtualHostNameToFolderMapping(L"koppile.launcher", (g_root / L"launcher").c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
  g_web->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>([](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* a) -> HRESULT {
    PWSTR u = nullptr; a->get_Uri(&u); if (!u || wcsncmp(u, HOST, wcslen(HOST))) a->put_Cancel(TRUE); CoTaskMemFree(u); return S_OK; }).Get(), nullptr);
  g_web->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>([](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) -> HRESULT {
    a->put_Handled(TRUE); return S_OK; }).Get(), nullptr);
  g_web->add_ScriptDialogOpening(Callback<ICoreWebView2ScriptDialogOpeningEventHandler>([](ICoreWebView2*, ICoreWebView2ScriptDialogOpeningEventArgs* a) -> HRESULT {
    script_dialog(a); return S_OK; }).Get(), nullptr);
  g_web->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>([](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* a) -> HRESULT {
    PWSTR u = nullptr; a->get_Source(&u); bool ok = u && !wcsncmp(u, HOST, wcslen(HOST)); CoTaskMemFree(u);
    PWSTR m = nullptr; if (ok && SUCCEEDED(a->TryGetWebMessageAsString(&m)) && m) {
      std::string s = utf8(m); CoTaskMemFree(m);       // dialogs must not open inside the event
      PostMessageW(g_hwnd, WM_APP_CALL, 0, (LPARAM) new std::function<void()>([s] { on_message(s); })); }
    return S_OK; }).Get(), nullptr);
  g_web->Navigate((std::wstring(HOST) + L"launcher.html").c_str());
}

static void fatal(const std::wstring& t) { if (!g_test.empty()) test_log("fatal: " + utf8(t)); else MessageBoxW(g_hwnd, t.c_str(), L"Koppile", MB_OK | MB_ICONERROR); PostQuitMessage(1); }

static void web_start() {
  auto o = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
  if (!g_test.empty()) o->put_AdditionalBrowserArguments(L"--disable-features=CalculateNativeWinOcclusion --disable-background-networking");
  else o->put_AdditionalBrowserArguments(L"--disable-background-networking");
  std::wstring data = (g_work / L"webview2").wstring();
  HRESULT r = CreateCoreWebView2EnvironmentWithOptions(nullptr, data.c_str(), o.Get(),
    Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([](HRESULT r, ICoreWebView2Environment* env) -> HRESULT {
      if (FAILED(r) || !env) { fatal(L"The launcher window could not start (WebView2)."); return S_OK; }
      env->CreateCoreWebView2Controller(g_hwnd, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([](HRESULT r, ICoreWebView2Controller* c) -> HRESULT {
        if (FAILED(r) || !c) { fatal(L"The launcher window could not start (WebView2)."); return S_OK; }
        g_ctl = c; g_ctl->get_CoreWebView2(&g_web); fit(); web_ready(); return S_OK; }).Get());
      return S_OK; }).Get());
  if (FAILED(r)) fatal(L"Microsoft's WebView2 Runtime is missing. It comes with Windows 11 and Edge. Install it from Microsoft and start Koppile again.");
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_SIZE: fit(); if (g_ctl) g_ctl->put_IsVisible(w != SIZE_MINIMIZED); return 0;
    case WM_DPICHANGED: { RECT* r = (RECT*)l; SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); return 0; }
    case WM_MOVE: if (g_ctl) g_ctl->NotifyParentWindowPositionChanged(); return 0;
    case WM_SETFOCUS: if (g_ctl) g_ctl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC); return 0;
    case WM_TIMER: if (!g_test.empty()) test_poll(); return 0;
    case WM_APP_JSON: { std::unique_ptr<std::wstring> s((std::wstring*)l);
      if (g_web && g_page_ready) g_web->PostWebMessageAsJson(s->c_str()); else g_queue.push_back(*s); return 0; }
    case WM_APP_CALL: { std::unique_ptr<std::function<void()>> f((std::function<void()>*)l); (*f)(); return 0; }
    case WM_APP_TELL: { std::unique_ptr<std::wstring> s((std::wstring*)l); ask(*s, MB_OK | MB_ICONINFORMATION); return 0; }
    case WM_APP_MIN: ShowWindow(h, w ? SW_MINIMIZE : SW_RESTORE); return 0;
    case WM_CLOSE:
      if (flow_busy() && ask(L"Koppile is still building. Stop it and close? The next build carries on from what's finished.", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return 0;
      flow_stop(); DestroyWindow(h); return 0;
    case WM_DESTROY: if (g_ctl) g_ctl->Close(); PostQuitMessage(0); return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

static fs::path find_root(fs::path p) {
  for (; !p.empty(); p = p.parent_path()) {
    std::error_code e;
    if (fs::exists(p / L"launcher" / L"launcher.html", e) && fs::exists(p / L"tools" / L"pipeline.py", e)) return p;
    if (p == p.root_path()) break;
  }
  return {};
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  wchar_t exe[2048]; GetModuleFileNameW(nullptr, exe, 2048);
  int n = 0; LPWSTR* av = CommandLineToArgvW(GetCommandLineW(), &n);
  for (int i = 1; i + 1 < n; i++) {
    if (!wcscmp(av[i], L"--root")) g_root = fs::absolute(av[++i]);
    else if (!wcscmp(av[i], L"--work")) g_work = fs::absolute(av[++i]);
  }
  wchar_t t[1024]; if (GetEnvironmentVariableW(L"KOPPILE_LAUNCHER_TEST", t, 1024)) g_test = t;
  if (g_root.empty()) g_root = find_root(fs::path(exe).parent_path());
  if (g_root.empty()) { MessageBoxW(nullptr, L"Koppile's files were not found next to the launcher.", L"Koppile", MB_OK | MB_ICONERROR); return 1; }
  if (g_work.empty()) g_work = g_root / L"build";
  g_game = g_work / L"recomp";
  std::error_code e; fs::create_directories(g_work, e);

  // one launcher per work folder: a second one only brings the first forward
  std::wstring key = L"KoppileLauncher_" + std::to_wstring(std::hash<std::wstring>{}(g_work.wstring()));
  HANDLE mx = CreateMutexW(nullptr, FALSE, key.c_str());
  if (mx && GetLastError() == ERROR_ALREADY_EXISTS) {
    if (HWND o = FindWindowW(L"KoppileLauncher", nullptr)) { if (IsIconic(o)) ShowWindow(o, SW_RESTORE); SetForegroundWindow(o); }
    return 0;
  }

  WNDCLASSEXW c{sizeof c}; c.lpfnWndProc = wnd_proc; c.hInstance = inst; c.lpszClassName = L"KoppileLauncher";
  c.hCursor = LoadCursorW(nullptr, IDC_ARROW); c.hbrBackground = CreateSolidBrush(RGB(10, 36, 18));
  c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1)); c.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, 0);
  RegisterClassExW(&c);
  // 1280x720 for the page, smaller when the screen is
  RECT wk; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wk, 0); UINT dpi = GetDpiForSystem();
  RECT r{0, 0, MulDiv(1280, dpi, 96), MulDiv(720, dpi, 96)}; AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
  int w = r.right - r.left, h = r.bottom - r.top, aw = wk.right - wk.left, ah = wk.bottom - wk.top;
  if (w > aw) { h = h * aw / w; w = aw; } if (h > ah) { w = w * ah / h; h = ah; }
  bool hidden = !g_test.empty();          // test mode: off screen, never in front of what you're doing
  g_hwnd = CreateWindowExW(hidden ? WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW : 0, L"KoppileLauncher", L"Koppile", WS_OVERLAPPEDWINDOW,
                           hidden ? -8000 : wk.left + (aw - w) / 2, hidden ? -8000 : wk.top + (ah - h) / 2, w, h, nullptr, nullptr, inst, nullptr);
  BOOL dark = TRUE; DwmSetWindowAttribute(g_hwnd, 20, &dark, sizeof dark);
  ShowWindow(g_hwnd, hidden ? SW_SHOWNOACTIVATE : show); UpdateWindow(g_hwnd);
  if (hidden) SetTimer(g_hwnd, 1, 200, nullptr);
  web_start();
  MSG m; while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
  flow_stop(); return (int)m.wParam;
}
