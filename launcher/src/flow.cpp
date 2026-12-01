// Koppile launcher: the main button (select the dump, verify, build, play). The steps themselves are tools/pipeline.py.
// Part of Koppile (AGPL-3.0).
#include "app.h"
#include <tlhelp32.h>

// ---------------------------------------------------------------- remembered paths (paths only, never key values)

static std::vector<std::pair<std::string, std::string>> g_paths;
static fs::path paths_file() { return g_work / L"launcher.txt"; }
static void paths_load() {
  g_paths.clear(); std::istringstream in(read_text(paths_file())); std::string l;
  while (std::getline(in, l)) { while (!l.empty() && l.back() == '\r') l.pop_back(); size_t e = l.find('='); if (e != std::string::npos) g_paths.emplace_back(l.substr(0, e), l.substr(e + 1)); }
}
static std::string path_of(const char* k) { for (auto& p : g_paths) if (p.first == k) return p.second; return {}; }
static void path_set(const char* k, const std::string& v) {
  for (auto& p : g_paths) if (p.first == k) { p.second = v; return; }
  g_paths.emplace_back(k, v);
}
static void paths_save() { std::string s; for (auto& p : g_paths) s += p.first + "=" + p.second + "\n"; write_text(paths_file(), s); }
static bool is_file(const std::string& p) { std::error_code e; return !p.empty() && fs::is_regular_file(wide(p), e); }
static bool paths_ok() { return is_file(path_of("base")) && is_file(path_of("update")) && is_file(path_of("keys")); }

// ---------------------------------------------------------------- python

static std::wstring find_python() {
  wchar_t b[2048];
  if (GetEnvironmentVariableW(L"KOPPILE_PYTHON", b, 2048) && fs::exists(b)) return b;
  std::error_code e;
  for (auto p : {g_root / L"toolchain" / L"python" / L"python.exe", g_root / L"python" / L"python.exe"}) if (fs::exists(p, e)) return p.wstring();
  wchar_t path[32768]; DWORD n = GetEnvironmentVariableW(L"PATH", path, 32768); if (!n || n >= 32768) return {};
  std::wistringstream in(path); std::wstring d;
  while (std::getline(in, d, L';')) {
    if (d.empty() || d.find(L"WindowsApps") != std::wstring::npos) continue;      // the Store's placeholder
    for (auto f : {L"python.exe", L"py.exe"}) { fs::path p = fs::path(d) / f; if (fs::exists(p, e)) return p.wstring(); }
  }
  return {};
}
static bool on_path(const wchar_t* exe) { wchar_t b[2048]; return SearchPathW(nullptr, exe, nullptr, 2048, b, nullptr) != 0; }
static bool have_nstool() {
  wchar_t b[2048]; std::error_code e;
  if (is_file(path_of("nstool")) || fs::exists(g_root / L"toolchain" / L"nstool.exe", e)) return true;
  if (GetEnvironmentVariableW(L"KOPPILE_NSTOOL", b, 2048) && fs::exists(b, e)) return true;
  return on_path(L"nstool.exe");
}

// ---------------------------------------------------------------- running the pipeline

static std::mutex g_m; static std::string g_log, g_what; static HANDLE g_job, g_proc; static bool g_stop;

std::string flow_log() { std::lock_guard<std::mutex> l(g_m); return g_log; }
bool flow_busy() { std::lock_guard<std::mutex> l(g_m); return g_proc && g_what == "build"; }
void flow_stop() {
  std::lock_guard<std::mutex> l(g_m); g_stop = true;
  if (g_job) { TerminateJobObject(g_job, 1); CloseHandle(g_job); g_job = nullptr; }      // and everything it started
}

static void reader(HANDLE pipe, HANDLE proc, std::string what) {
  std::string buf, err; char b[4096]; DWORD n;
  auto line = [&](std::string l) {
    while (!l.empty() && l.back() == '\r') l.pop_back();
    { std::lock_guard<std::mutex> k(g_m); if (g_log.size() < (8u << 20)) g_log += l + "\n"; }
    if (l.empty() || l[0] != '@') return;
    size_t s = l.find(' '); std::string k = l.substr(1, s == std::string::npos ? s : s - 1), v = s == std::string::npos ? "" : l.substr(s + 1);
    if (k == "error") { err = v; return; }
    if (k == "stage" || k == "progress" || k == "note") post_text(k.c_str(), v);
    else if (k == "state") post("{\"t\":\"state\",\"v\":" + js(v) + ",\"paths\":" + (paths_ok() ? "true" : "false") + "}");
  };
  while (ReadFile(pipe, b, sizeof b, &n, nullptr) && n) {
    buf.append(b, n); size_t e;
    while ((e = buf.find('\n')) != std::string::npos) { line(buf.substr(0, e)); buf.erase(0, e + 1); }
  }
  if (!buf.empty()) line(buf);
  WaitForSingleObject(proc, INFINITE); DWORD code = 1; GetExitCodeProcess(proc, &code);
  CloseHandle(pipe); bool stopped; std::string log;
  { std::lock_guard<std::mutex> k(g_m); CloseHandle(proc); g_proc = nullptr; if (g_job) CloseHandle(g_job); g_job = nullptr; stopped = g_stop; log = g_log; }
  if (what != "status") write_text(g_work / (what == "build" ? L"build.log" : L"verify.log"), log);
  if (stopped) return;
  if (code && err.empty()) err = what == "status" ? "" : "It stopped before it was finished.";
  post("{\"t\":\"end\",\"what\":" + js(what) + ",\"ok\":" + (code ? "false" : "true") + ",\"error\":" + js(err) + ",\"paths\":" + (paths_ok() ? "true" : "false") + "}");
}

static void fail(const std::string& what, const std::string& why) {
  { std::lock_guard<std::mutex> l(g_m); g_log = why + "\n"; }
  post("{\"t\":\"end\",\"what\":" + js(what) + ",\"ok\":false,\"error\":" + js(why) + ",\"paths\":" + (paths_ok() ? "true" : "false") + "}");
}

static void run(const std::string& what) {
  std::wstring py = find_python();
  if (py.empty()) { fail(what, "Python was not found. Install Python 3 from python.org, or put it in the toolchain folder."); return; }
  auto q = [](const std::wstring& s) { return L"\"" + s + L"\""; };
  std::wstring cmd = q(py) + L" -X utf8 " + q((g_root / L"tools" / L"pipeline.py").wstring()) + L" " + wide(what) + L" --work " + q(g_work.wstring());
  if (what != "status") for (auto k : {"base", "update", "keys", "nstool"}) { std::string v = path_of(k); if (!v.empty()) cmd += L" --" + wide(k) + L" " + q(wide(v)); }
  std::lock_guard<std::mutex> l(g_m);
  if (g_proc) return;
  g_log = "Koppile launcher " KOPPILE_VERSION ", " + what + "\n"; g_what = what; g_stop = false;
  std::error_code e; fs::create_directories(g_work / L"tmp", e);
  SetEnvironmentVariableW(L"TMP", (g_work / L"tmp").c_str()); SetEnvironmentVariableW(L"TEMP", (g_work / L"tmp").c_str());
  SetEnvironmentVariableW(L"PYTHONIOENCODING", L"utf-8"); SetEnvironmentVariableW(L"PYTHONUNBUFFERED", L"1"); SetEnvironmentVariableW(L"PYTHONDONTWRITEBYTECODE", L"1");
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE}; HANDLE rd, wr; CreatePipe(&rd, &wr, &sa, 1 << 16); SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
  HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
  // only these two handles go to the child, nothing else the launcher has open
  SIZE_T sz = 0; InitializeProcThreadAttributeList(nullptr, 1, 0, &sz); std::vector<char> ab(sz); auto* al = (LPPROC_THREAD_ATTRIBUTE_LIST)ab.data();
  InitializeProcThreadAttributeList(al, 1, 0, &sz); HANDLE inh[2] = {wr, nul};
  UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inh, sizeof inh, nullptr, nullptr);
  STARTUPINFOEXW si{}; si.StartupInfo.cb = sizeof si; si.lpAttributeList = al; si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = nul; si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = wr;
  PROCESS_INFORMATION pi{};
  BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | BELOW_NORMAL_PRIORITY_CLASS,
                           nullptr, g_root.c_str(), &si.StartupInfo, &pi);
  DeleteProcThreadAttributeList(al); CloseHandle(wr); CloseHandle(nul);
  if (!ok) { CloseHandle(rd); post("{\"t\":\"end\",\"what\":" + js(what) + ",\"ok\":false,\"error\":\"Python could not be started.\",\"paths\":false}"); return; }
  g_job = CreateJobObjectW(nullptr, nullptr); JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{}; li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &li, sizeof li); AssignProcessToJobObject(g_job, pi.hProcess);
  g_proc = pi.hProcess; ResumeThread(pi.hThread); CloseHandle(pi.hThread);
  std::thread(reader, rd, pi.hProcess, what).detach();
}

void flow_status() { paths_load(); run("status"); }

void flow_pick() {
  paths_load();
  static const COMDLG_FILTERSPEC dump[] = {{L"Switch dumps (NSP, XCI)", L"*.nsp;*.xci"}, {L"All files", L"*.*"}};
  static const COMDLG_FILTERSPEC keys[] = {{L"prod.keys", L"*.keys"}, {L"All files", L"*.*"}};
  static const COMDLG_FILTERSPEC tool[] = {{L"nstool.exe", L"nstool*.exe"}, {L"Programs", L"*.exe"}};
  std::wstring b = pick(L"1 of 3: your dump of the base game (NSP or XCI)", false, dump, 2, wide(path_of("base")));
  if (b.empty()) { post_text("cancelled", ""); return; }
  std::wstring u = pick(L"2 of 3: your dump of update 1.1.3 (NSP or XCI)", false, dump, 2, wide(path_of("update").empty() ? utf8(b) : path_of("update")));
  if (u.empty()) { path_set("base", utf8(b)); paths_save(); fail("verify", "The update is missing. Koppile needs update 1.1.3: pick it after the base game."); return; }
  std::wstring k = pick(L"3 of 3: prod.keys from your own Switch", false, keys, 2, wide(path_of("keys")));
  if (k.empty()) { path_set("base", utf8(b)); path_set("update", utf8(u)); paths_save(); fail("verify", "prod.keys is missing. It comes from your own Switch and stays on this PC."); return; }
  path_set("base", utf8(b)); path_set("update", utf8(u)); path_set("keys", utf8(k));
  if (!have_nstool()) {
    std::wstring t = pick(L"One more: nstool.exe, the free tool that reads your dump", false, tool, 2, L"");
    if (t.empty()) { paths_save(); fail("verify", "nstool.exe is missing. It's a free tool (jakcron/nstool) that reads your dump with your own keys."); return; }
    path_set("nstool", utf8(t));
  }
  paths_save(); post_text("verifying", ""); run("verify");
}

void flow_build() { paths_load(); run("build"); }

// ---------------------------------------------------------------- play

static HANDLE g_gproc;

bool game_running() {
  { std::lock_guard<std::mutex> l(g_m); if (g_gproc) return true; }
  fs::path exe = g_game / L"Koppile.exe"; bool yes = false;       // started some other way: look at the processes
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); if (snap == INVALID_HANDLE_VALUE) return false;
  PROCESSENTRY32W p{sizeof p};
  for (BOOL ok = Process32FirstW(snap, &p); ok && !yes; ok = Process32NextW(snap, &p)) {
    if (_wcsicmp(p.szExeFile, L"Koppile.exe")) continue;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p.th32ProcessID); if (!h) { yes = true; break; }
    wchar_t b[2048]; DWORD n = 2048; std::error_code e; if (QueryFullProcessImageNameW(h, 0, b, &n)) yes = fs::equivalent(b, exe, e);
    CloseHandle(h);
  }
  CloseHandle(snap); return yes;
}

struct Find { DWORD pid; bool found; };
static BOOL CALLBACK find_cb(HWND h, LPARAM p) {
  auto* f = (Find*)p; DWORD pid; GetWindowThreadProcessId(h, &pid);
  if (pid == f->pid && IsWindowVisible(h)) { f->found = true; return FALSE; } return TRUE;
}

void flow_play() {
  if (game_running()) { post_text("game", "running"); tell("The game is already running."); return; }
  fs::path exe = g_game / L"Koppile.exe"; std::wstring cmd = L"\"" + exe.wstring() + L"\""; wchar_t extra[512];
  if (!g_test.empty() && GetEnvironmentVariableW(L"KOPPILE_GAME_ARGS", extra, 512)) cmd += std::wstring(L" ") + extra;
  STARTUPINFOW si{sizeof si}; PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, g_game.c_str(), &si, &pi)) {
    post("{\"t\":\"game\",\"v\":\"ended\",\"error\":\"The game could not be started.\"}"); return; }
  CloseHandle(pi.hThread); { std::lock_guard<std::mutex> l(g_m); g_gproc = pi.hProcess; }
  HANDLE p = pi.hProcess; DWORD pid = pi.dwProcessId;
  std::thread([p, pid] {
    ULONGLONG t0 = GetTickCount64(); bool seen = false;
    while (WaitForSingleObject(p, seen ? INFINITE : 250) == WAIT_TIMEOUT) {
      Find f{pid, false}; EnumWindows(find_cb, (LPARAM)&f);
      if (f.found) { seen = true; post_text("game", "running"); if (g_test.empty()) PostMessageW(g_hwnd, WM_APP_MIN, 1, 0); }
    }
    DWORD code = 0; GetExitCodeProcess(p, &code); ULONGLONG ms = GetTickCount64() - t0;
    { std::lock_guard<std::mutex> l(g_m); CloseHandle(p); g_gproc = nullptr; }
    std::string err;
    if (code >= 0xC0000000u || (ms < 15000 && code)) err = "The game closed by itself. Koppile.log in the game folder says more.";
    post("{\"t\":\"game\",\"v\":\"ended\",\"error\":" + js(err) + "}");
    if (g_test.empty()) PostMessageW(g_hwnd, WM_APP_MIN, 0, 0);
    saves_send(); settings_send();
  }).detach();
}
