// KoppileSetup.exe: one file that installs the packaged Koppile (tools/make_package.py appends it), makes shortcuts and
// starts the launcher. No admin rights, no downloads, no game data. Part of Koppile (AGPL-3.0).
//
//   KoppileSetup.exe [--silent --dir <folder> [--no-shortcuts]]
//   Uninstall.exe    (the same program without the package; --silent --remove <program|all>)
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <compressapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
namespace fs = std::filesystem;
typedef unsigned char u8; typedef unsigned int u32; typedef unsigned long long u64;

static const wchar_t* REG = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Koppile";
static const u64 NEED = 22ull << 30;                      // the package, the game data while it's merged, and the build
static bool g_silent, g_shortcuts = true; static fs::path g_dir; static std::atomic<int> g_pct; static std::wstring g_err;

static std::wstring wide(const std::string& s) { int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0); std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n); return w; }
static std::string utf8(const std::wstring& w) { int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr); std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr); return s; }
static fs::path self() { wchar_t b[4096]; GetModuleFileNameW(nullptr, b, 4096); return b; }
static bool ascii(const std::wstring& s) { for (wchar_t c : s) if (c > 126 || c < 32) return false; return true; }
static u64 free_space(fs::path p) { std::error_code e; while (!p.empty() && !fs::exists(p, e)) { if (p == p.parent_path()) break; p = p.parent_path(); } ULARGE_INTEGER f{}; GetDiskFreeSpaceExW(p.c_str(), &f, nullptr, nullptr); return f.QuadPart; }
static std::wstring gb(u64 n) { wchar_t b[32]; swprintf(b, 32, L"%.0f GB", n / 1073741824.0); return b; }
static std::runtime_error bad(const std::string& s) { return std::runtime_error(s); }

// ---------------------------------------------------------------- the package at the end of this exe

#pragma pack(push, 1)
struct Foot { char magic[8]; u64 off, size; u8 sha[32]; };
#pragma pack(pop)
static bool foot(Foot& f, HANDLE h) {
  LARGE_INTEGER n; DWORD g; GetFileSizeEx(h, &n); if (n.QuadPart < (LONGLONG)sizeof f) return false;
  LARGE_INTEGER at; at.QuadPart = n.QuadPart - sizeof f; SetFilePointerEx(h, at, nullptr, FILE_BEGIN);
  return ReadFile(h, &f, sizeof f, &g, nullptr) && g == sizeof f && !memcmp(f.magic, "KOPPKG01", 8) && f.off + f.size + sizeof f == (u64)n.QuadPart;
}
struct Reader {                                           // reads the package and hashes it on the way
  HANDLE h; u64 left; BCRYPT_ALG_HANDLE a{}; BCRYPT_HASH_HANDLE hash{};
  Reader(HANDLE f, u64 n) : h(f), left(n) { BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0); BCryptCreateHash(a, &hash, nullptr, 0, nullptr, 0, 0); }
  ~Reader() { BCryptDestroyHash(hash); BCryptCloseAlgorithmProvider(a, 0); }
  void get(void* p, u64 n) {
    if (n > left) throw bad("The setup file is damaged. Get it again."); u8* q = (u8*)p; left -= n;
    while (n) { DWORD g = 0; if (!ReadFile(h, q, (DWORD)std::min<u64>(n, 1 << 24), &g, nullptr) || !g) throw bad("The setup file could not be read."); BCryptHashData(hash, q, g, 0); q += g; n -= g; }
  }
  template <class T> T num() { T t; get(&t, sizeof t); return t; }
};
struct Item { std::string path; u64 size; };

static bool safe(const std::string& p) {                  // a path inside the install folder, nothing else
  if (p.empty() || p[0] == '/' || p.find(':') != std::string::npos || p.find('\\') != std::string::npos) return false;
  std::istringstream in(p); std::string s; while (std::getline(in, s, '/')) if (s.empty() || s == "." || s == "..") return false;
  return p.rfind("build/", 0) != 0;                       // build/ is the player's: game, saves, mods
}

static void check_open(const fs::path& p) {               // in use? then say so before anything is changed
  std::error_code e; if (!fs::exists(p, e)) return;
  HANDLE h = CreateFileW(p.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) throw bad("Koppile is open. Close the launcher and the game, then try again.");
  CloseHandle(h);
}

static void install() {
  fs::create_directories(g_dir); std::error_code e;
  check_open(g_dir / L"KoppileLauncher.exe"); check_open(g_dir / L"build" / L"recomp" / L"koppile_engine.exe");
  HANDLE h = CreateFileW(self().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  Foot f; if (h == INVALID_HANDLE_VALUE || !foot(f, h)) throw bad("This setup file is incomplete. Get it again.");
  struct Close { HANDLE h; ~Close() { CloseHandle(h); } } cl{h};
  // first pass: the whole package is checked before the first file is written
  LARGE_INTEGER at; at.QuadPart = f.off; SetFilePointerEx(h, at, nullptr, FILE_BEGIN);
  { Reader r(h, f.size); std::vector<u8> b(4 << 20); u64 n = f.size; while (n) { u64 k = std::min<u64>(n, b.size()); r.get(b.data(), k); n -= k; g_pct = (int)(15 - 15 * n / f.size); }
    u8 d[32]; BCryptFinishHash(r.hash, d, 32, 0); if (memcmp(d, f.sha, 32)) throw bad("The setup file is damaged. Get it again."); }
  SetFilePointerEx(h, at, nullptr, FILE_BEGIN); Reader r(h, f.size);
  std::vector<Item> items(r.num<u32>()); u64 total = 0;
  for (auto& i : items) { u32 n = r.num<u32>(); if (n > 1000) throw bad("The setup file is damaged."); i.path.resize(n); r.get(i.path.data(), n); i.size = r.num<u64>(); total += i.size; if (!safe(i.path)) throw bad("The setup file is damaged."); }
  if (free_space(g_dir) < total + (200ull << 20)) throw bad("There isn't enough free space in that folder.");
  // files of an older version that aren't in this one go away at the end
  std::set<std::string> old; { std::ifstream in(g_dir / L"install.txt"); std::string l; while (std::getline(in, l)) { while (!l.empty() && l.back() == '\r') l.pop_back(); if (safe(l)) old.insert(l); } }
  DECOMPRESSOR_HANDLE dc; if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &dc)) throw bad("This Windows can't unpack the setup (Windows 10 or later is needed).");
  struct Dc { DECOMPRESSOR_HANDLE d; ~Dc() { CloseDecompressor(d); } } dcl{dc};
  u32 blocks = r.num<u32>(); std::vector<u8> in, outb; size_t it = 0; u64 have = 0; std::ofstream o; fs::path cur; std::string list;
  auto finish = [&] { o.close(); if (!o) throw bad("The disk is full or can't be written to."); fs::path part = cur; part += L".new";
    if (!MoveFileExW(part.c_str(), cur.c_str(), MOVEFILE_REPLACE_EXISTING)) throw bad("A file could not be replaced: " + cur.string() + ". Close Koppile and try again."); };
  auto begin = [&] { cur = g_dir / fs::path(wide(items[it].path)).make_preferred(); fs::create_directories(cur.parent_path()); fs::path part = cur; part += L".new"; o.clear(); o.open(part, std::ios::binary | std::ios::trunc); if (!o) throw bad("Nothing can be written to that folder. Choose another one."); list += items[it].path + "\n"; old.erase(items[it].path); have = 0; };
  auto skip_empty = [&] { while (it < items.size()) { begin(); if (items[it].size) return; finish(); it++; } };
  skip_empty();
  for (u32 b = 0; b < blocks; b++) {
    u32 raw = r.num<u32>(), comp = r.num<u32>(); if (raw > (256u << 20) || comp > (256u << 20)) throw bad("The setup file is damaged.");
    in.resize(comp); outb.resize(raw); r.get(in.data(), comp); SIZE_T got = 0;
    if (comp == raw) outb = in; else if (!Decompress(dc, in.data(), comp, outb.data(), raw, &got) || got != raw) throw bad("The setup file is damaged.");
    size_t p = 0;
    while (p < raw && it < items.size()) {
      size_t n = (size_t)std::min<u64>(raw - p, items[it].size - have); o.write((char*)outb.data() + p, n); p += n; have += n;
      if (have == items[it].size) { finish(); it++; skip_empty(); }
    }
    g_pct = 15 + (int)(83ull * (b + 1) / blocks);
  }
  if (it != items.size()) throw bad("The setup file is damaged.");
  for (auto& p : old) fs::remove(g_dir / wide(p), e);
  // Uninstall.exe: this program without its package
  SetFilePointerEx(h, LARGE_INTEGER{}, nullptr, FILE_BEGIN); std::vector<u8> stub((size_t)f.off); DWORD g; ReadFile(h, stub.data(), (DWORD)stub.size(), &g, nullptr);
  { std::ofstream u(g_dir / L"Uninstall.exe", std::ios::binary | std::ios::trunc); u.write((char*)stub.data(), stub.size()); }
  list += "Uninstall.exe\ninstall.txt\n"; { std::ofstream m(g_dir / L"install.txt", std::ios::binary | std::ios::trunc); m << list; }
  g_pct = 100;
}

// ---------------------------------------------------------------- shortcuts and the Apps list (this user only)

static void shortcut(const fs::path& lnk) {
  IShellLinkW* l; if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l)))) return;
  l->SetPath((g_dir / L"KoppileLauncher.exe").c_str()); l->SetWorkingDirectory(g_dir.c_str()); l->SetDescription(L"Koppile, an unofficial PC recompilation");
  IPersistFile* f; if (SUCCEEDED(l->QueryInterface(&f))) { f->Save(lnk.c_str(), TRUE); f->Release(); } l->Release();
}
static fs::path folder(REFKNOWNFOLDERID id) { PWSTR s = nullptr; fs::path p; if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &s))) p = s; CoTaskMemFree(s); return p; }
static void reg_s(HKEY k, const wchar_t* n, const std::wstring& v) { RegSetValueExW(k, n, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)(v.size() + 1) * 2); }
static void add_shortcuts() {
  shortcut(folder(FOLDERID_Programs) / L"Koppile.lnk"); shortcut(folder(FOLDERID_Desktop) / L"Koppile.lnk");
  HKEY k; if (RegCreateKeyExW(HKEY_CURRENT_USER, REG, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr)) return;
  reg_s(k, L"DisplayName", L"Koppile"); reg_s(k, L"InstallLocation", g_dir.wstring()); reg_s(k, L"Publisher", L"Dvrkie13 (unofficial, not affiliated with Nintendo)");
  reg_s(k, L"UninstallString", L"\"" + (g_dir / L"Uninstall.exe").wstring() + L"\""); reg_s(k, L"DisplayIcon", (g_dir / L"KoppileLauncher.exe").wstring());
  DWORD one = 1; RegSetValueExW(k, L"NoModify", 0, REG_DWORD, (BYTE*)&one, 4); RegSetValueExW(k, L"NoRepair", 0, REG_DWORD, (BYTE*)&one, 4); RegCloseKey(k);
}
static std::wstring installed_at() { wchar_t b[2048]; DWORD n = sizeof b; return RegGetValueW(HKEY_CURRENT_USER, REG, L"InstallLocation", RRF_RT_REG_SZ, nullptr, b, &n) ? L"" : b; }

static void launch() {
  std::wstring c = L"\"" + (g_dir / L"KoppileLauncher.exe").wstring() + L"\""; STARTUPINFOW si{sizeof si}; PROCESS_INFORMATION pi{};
  if (CreateProcessW(nullptr, c.data(), nullptr, nullptr, FALSE, 0, nullptr, g_dir.c_str(), &si, &pi)) { CloseHandle(pi.hProcess); CloseHandle(pi.hThread); }
}

// ---------------------------------------------------------------- where

static bool ours(const fs::path& p) { std::error_code e; return fs::exists(p / L"install.txt", e) && fs::exists(p / L"KoppileLauncher.exe", e); }
static fs::path adjust(fs::path p) { std::error_code e; if (fs::exists(p, e) && !fs::is_empty(p, e) && !ours(p)) p /= L"Koppile"; return p; }
static fs::path default_dir() {
  std::wstring was = installed_at(); if (!was.empty() && ours(was)) return was;
  fs::path p = folder(FOLDERID_LocalAppData) / L"Koppile"; if (ascii(p.wstring()) && free_space(p) >= NEED + (8ull << 30)) return p;
  u64 best = 0; fs::path at = ascii(p.wstring()) ? p : fs::path(L"C:\\Games\\Koppile");
  for (wchar_t d = L'C'; d <= L'Z'; d++) { std::wstring r = std::wstring(1, d) + L":\\"; if (GetDriveTypeW(r.c_str()) != DRIVE_FIXED) continue; u64 f = free_space(r); if (f > best) { best = f; if (f >= NEED) at = r + L"Games\\Koppile"; } }
  return at;
}
static std::wstring problem(const fs::path& p) {
  std::error_code e; if (!ascii(p.wstring())) return L"Choose a folder whose name uses plain letters only (no accents), the game can't start otherwise.";
  if (fs::exists(p / L".git", e) || (fs::exists(p, e) && !fs::is_empty(p, e) && !ours(p))) return L"That folder already holds something else. Choose an empty one.";
  if (!ours(p) && free_space(p) < NEED) return L"That drive has " + gb(free_space(p)) + L" free. Koppile needs about " + gb(NEED) + L" to build the game.";
  return L"";
}
static void choose(HWND h) {
  IFileOpenDialog* d; if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
  DWORD o; d->GetOptions(&o); d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM); d->SetTitle(L"Where should Koppile go?");
  IShellItem* i; if (SUCCEEDED(d->Show(h)) && SUCCEEDED(d->GetResult(&i))) { PWSTR s; if (SUCCEEDED(i->GetDisplayName(SIGDN_FILESYSPATH, &s))) { g_dir = adjust(s); CoTaskMemFree(s); } i->Release(); }
  d->Release();
}

// ---------------------------------------------------------------- the window (task dialog pages)

enum { B_GO = 100, B_CHANGE, B_OPEN, B_KEEP, B_ALL };
static std::atomic<int> g_state;                          // 0 asking, 1 working, 2 done, 3 failed
static void show_start(HWND); static void show_done(HWND);
static std::wstring g_text;

static std::wstring start_text() {
  return L"Folder: " + g_dir.wstring() + L"\nFree there: " + gb(free_space(g_dir)) + L" (about " + gb(NEED) + L" needed to build the game)";
}
static HRESULT CALLBACK cb(HWND h, UINT m, WPARAM w, LPARAM, LONG_PTR) {
  if (m == TDN_BUTTON_CLICKED) {
    if (w == B_CHANGE) { choose(h); show_start(h); return S_FALSE; }
    if (w == B_GO) {
      std::wstring p = problem(g_dir); if (!p.empty()) { MessageBoxW(h, p.c_str(), L"Koppile", MB_OK | MB_ICONINFORMATION); return S_FALSE; }
      static const TASKDIALOG_BUTTON wait[] = {{B_OPEN, L"Please wait"}};
      TASKDIALOGCONFIG c{sizeof c}; c.dwFlags = TDF_SHOW_PROGRESS_BAR | TDF_CALLBACK_TIMER | TDF_SIZE_TO_CONTENT; c.pszWindowTitle = L"Koppile"; c.pszMainInstruction = L"Installing Koppile";
      c.pszContent = L"This takes a minute or two."; c.pButtons = wait; c.cButtons = 1; c.pfCallback = cb; c.hInstance = GetModuleHandleW(nullptr); c.pszMainIcon = MAKEINTRESOURCEW(1);
      g_state = 1; SendMessageW(h, TDM_NAVIGATE_PAGE, 0, (LPARAM)&c); SendMessageW(h, TDM_ENABLE_BUTTON, B_OPEN, FALSE);
      std::thread([] { CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); try { install(); if (g_shortcuts) add_shortcuts(); g_state = 2; } catch (const std::exception& e) { g_err = wide(e.what()); g_state = 3; } CoUninitialize(); }).detach();
      return S_FALSE;
    }
    if (w == B_OPEN && g_state == 2) { launch(); return S_OK; }
    if (g_state == 1) return S_FALSE;                     // not in the middle of it
    return S_OK;
  }
  if (m == TDN_TIMER && g_state == 1) SendMessageW(h, TDM_SET_PROGRESS_BAR_POS, g_pct, 0);
  if (m == TDN_TIMER && (g_state == 2 || g_state == 3)) { static bool shown; if (!shown) { shown = true; show_done(h); } }
  return S_OK;
}
static TASKDIALOGCONFIG start_page() {
  static const TASKDIALOG_BUTTON b[] = {{B_GO, L"Install"}, {B_CHANGE, L"Change folder"}};
  TASKDIALOGCONFIG c{sizeof c}; c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT; c.pszWindowTitle = L"Koppile"; c.pszMainInstruction = L"Install Koppile";
  g_text = L"Everything it needs is in this file. Afterwards you only need your own dump of Pikmin 3 Deluxe, its update 1.1.3 and your prod.keys.\n\n" + start_text();
  c.pszContent = g_text.c_str(); c.pszFooter = L"Unofficial. Not affiliated with Nintendo. No game data is included."; c.pButtons = b; c.cButtons = 2; c.nDefaultButton = B_GO;
  c.dwCommonButtons = TDCBF_CANCEL_BUTTON; c.pfCallback = cb; c.hInstance = GetModuleHandleW(nullptr); c.pszMainIcon = MAKEINTRESOURCEW(1); return c;
}
static void show_start(HWND h) { TASKDIALOGCONFIG c = start_page(); SendMessageW(h, TDM_NAVIGATE_PAGE, 0, (LPARAM)&c); }
static void show_done(HWND h) {
  static const TASKDIALOG_BUTTON b[] = {{B_OPEN, L"Open Koppile"}};
  TASKDIALOGCONFIG c{sizeof c}; c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT; c.pszWindowTitle = L"Koppile"; c.hInstance = GetModuleHandleW(nullptr); c.pszMainIcon = MAKEINTRESOURCEW(1);
  if (g_state == 2) { c.pszMainInstruction = L"Koppile is installed"; c.pszContent = L"Next: select your game files in Koppile and press Build. Building happens once and takes a while."; c.pButtons = b; c.cButtons = 1; c.dwCommonButtons = TDCBF_CLOSE_BUTTON; }
  else { c.pszMainInstruction = L"Koppile could not be installed"; c.pszContent = g_err.c_str(); c.dwCommonButtons = TDCBF_CLOSE_BUTTON; }
  c.pfCallback = cb; SendMessageW(h, TDM_NAVIGATE_PAGE, 0, (LPARAM)&c);
}

// ---------------------------------------------------------------- uninstall: saves and mods are never removed

static void drop(const fs::path& p) {                     // a file or folder; a link is removed, not what it points to
  DWORD a = GetFileAttributesW(p.c_str()); if (a == INVALID_FILE_ATTRIBUTES) return;
  if (a & FILE_ATTRIBUTE_REPARSE_POINT) { if (a & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(p.c_str()); else DeleteFileW(p.c_str()); return; }
  if (a & FILE_ATTRIBUTE_DIRECTORY) { std::error_code e; std::vector<fs::path> v; for (auto& d : fs::directory_iterator(p, e)) v.push_back(d.path()); for (auto& d : v) drop(d); RemoveDirectoryW(p.c_str()); }
  else { if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(p.c_str(), a & ~FILE_ATTRIBUTE_READONLY); DeleteFileW(p.c_str()); }
}
static void uninstall(bool all) {
  check_open(g_dir / L"KoppileLauncher.exe"); check_open(g_dir / L"build" / L"recomp" / L"koppile_engine.exe");
  std::vector<std::string> list; { std::ifstream in(g_dir / L"install.txt"); std::string l; while (std::getline(in, l)) { while (!l.empty() && l.back() == '\r') l.pop_back(); if (safe(l)) list.push_back(l); } }
  std::set<fs::path> dirs;
  for (auto& l : list) { fs::path p = g_dir / fs::path(wide(l)).make_preferred(); drop(p); for (fs::path d = p.parent_path(); d != g_dir && d.wstring().size() > g_dir.wstring().size(); d = d.parent_path()) dirs.insert(d); }
  for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) RemoveDirectoryW(it->c_str());        // only the empty ones go
  fs::path b = g_dir / L"build", r = b / L"recomp", d = r / L"Koppile_data"; std::error_code e;
  for (auto n : {L"tmp", L"webview2"}) drop(b / n);
  if (all) {
    for (auto n : {L"launcher.txt", L"build.log", L"verify.log"}) drop(b / n);
    drop(d / L"romfs"); drop(d / L"exefs");               // romfs is a link into dump
    drop(b / L"dump"); drop(r / L"Koppile_build"); drop(r / L"engine_build");
    for (auto n : {L"koppile_engine.exe", L"engine.json", L"koppile_engine.log", L"Koppile.exe", L"Koppile_code.dll", L"build.json", L"Koppile.hints",
                   L"Koppile.log", L"openh264-2.4.1-win64.dll"}) drop(r / n);   // (the last five: from builds before 0.1.0's own engine only)
    drop(r / L"patches");
    for (auto p : {d / L"save" / L"user", d / L"save" / L"backups", d / L"save", r / L"mods", d, r, b}) RemoveDirectoryW(p.c_str());   // only if empty
  }
  RemoveDirectoryW(g_dir.c_str());
  if (installed_at() == g_dir.wstring()) { for (auto& p : {folder(FOLDERID_Programs), folder(FOLDERID_Desktop)}) DeleteFileW((p / L"Koppile.lnk").c_str()); RegDeleteKeyW(HKEY_CURRENT_USER, REG); }
}
static int uninstall_main(const std::wstring& how) {
  if (!ours(g_dir)) { if (!g_silent) MessageBoxW(nullptr, L"Koppile was not found here.", L"Koppile", MB_OK); return 1; }
  bool all = how == L"all";
  if (!g_silent) {
    static const TASKDIALOG_BUTTON b[] = {{B_KEEP, L"Remove Koppile, keep the built game\nFor updating or moving to another version"}, {B_ALL, L"Remove Koppile and the built game\nYour saves, backups, mods and settings stay in the folder"}};
    TASKDIALOGCONFIG c{sizeof c}; c.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION; c.pszWindowTitle = L"Koppile"; c.pszMainInstruction = L"Uninstall Koppile"; c.pszContent = g_dir.c_str();
    c.pButtons = b; c.cButtons = 2; c.dwCommonButtons = TDCBF_CANCEL_BUTTON; c.hInstance = GetModuleHandleW(nullptr); c.pszMainIcon = MAKEINTRESOURCEW(1); int r = 0; TaskDialogIndirect(&c, &r, nullptr, nullptr);
    if (r != B_KEEP && r != B_ALL) return 0; all = r == B_ALL;
  }
  try { uninstall(all); } catch (const std::exception& e) { if (!g_silent) MessageBoxW(nullptr, wide(e.what()).c_str(), L"Koppile", MB_OK | MB_ICONERROR); return 1; }
  if (!g_silent) MessageBoxW(nullptr, L"Koppile was removed.", L"Koppile", MB_OK | MB_ICONINFORMATION);
  return 0;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  int n = 0; LPWSTR* av = CommandLineToArgvW(GetCommandLineW(), &n); std::wstring from, how = L"program";
  for (int i = 1; i < n; i++) {
    std::wstring a = av[i]; if (a == L"--silent") g_silent = true; else if (a == L"--no-shortcuts") g_shortcuts = false;
    else if (a == L"--dir" && i + 1 < n) g_dir = fs::absolute(av[++i]); else if (a == L"--from" && i + 1 < n) from = av[++i]; else if (a == L"--remove" && i + 1 < n) how = av[++i];
  }
  HANDLE h = CreateFileW(self().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); Foot f; bool pkg = h != INVALID_HANDLE_VALUE && foot(f, h); CloseHandle(h);
  if (!pkg) {                                             // the uninstaller; it runs from a copy so it can remove itself
    if (!from.empty()) { g_dir = from; Sleep(700); return uninstall_main(how); }
    wchar_t t[MAX_PATH]; GetTempPathW(MAX_PATH, t); fs::path c = fs::path(t) / L"KoppileUninstall.exe"; CopyFileW(self().c_str(), c.c_str(), FALSE);
    std::wstring cmd = L"\"" + c.wstring() + L"\" --from \"" + self().parent_path().wstring() + L"\"" + (g_silent ? L" --silent --remove " + how : L"");
    STARTUPINFOW si{sizeof si}; PROCESS_INFORMATION pi{}; CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, t, &si, &pi); return 0;
  }
  if (g_silent) {
    if (g_dir.empty()) return 2; std::wstring p = problem(g_dir);
    try { if (!p.empty()) throw bad(utf8(p)); install(); if (g_shortcuts) add_shortcuts(); return 0; }
    catch (const std::exception& e) { std::ofstream(fs::path(self()).replace_extension(L".log")) << e.what() << "\n"; return 1; }
  }
  CreateMutexW(nullptr, FALSE, L"KoppileSetup"); if (GetLastError() == ERROR_ALREADY_EXISTS) { MessageBoxW(nullptr, L"The setup is already open.", L"Koppile", MB_OK | MB_ICONINFORMATION); return 1; }
  g_dir = g_dir.empty() ? default_dir() : g_dir; TASKDIALOGCONFIG c = start_page(); TaskDialogIndirect(&c, nullptr, nullptr, nullptr); return g_state == 3;
}
