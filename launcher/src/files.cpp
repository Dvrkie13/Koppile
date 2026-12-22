// Koppile launcher: the Mods, Saves and Settings tabs, on the game's real folders. Part of Koppile (AGPL-3.0).
#include "app.h"
#include <shellapi.h>
#include <cwctype>

// ---------------------------------------------------------------- helpers

static size_t count_files(const fs::path& d) {
  size_t n = 0; std::error_code e;
  for (fs::recursive_directory_iterator it(d, fs::directory_options::skip_permission_denied, e), end; it != end && !e; it.increment(e)) if (it->is_regular_file(e)) n++;
  return n;
}
static bool same_name(const std::wstring& a, const std::wstring& b) { return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL; }
// Copies a folder; throws when a file can't be copied. Never overwrites.
static size_t copy_tree(const fs::path& a, const fs::path& b) {
  size_t n = 0; fs::create_directories(b);
  for (auto& d : fs::directory_iterator(a)) {
    if (d.is_directory()) n += copy_tree(d.path(), b / d.path().filename());
    else if (d.is_regular_file()) { fs::copy_file(d.path(), b / d.path().filename()); n++; }
  }
  return n;
}
static std::wstring stamp() {
  SYSTEMTIME t; GetLocalTime(&t); wchar_t b[40];
  swprintf(b, 40, L"%04d-%02d-%02d %02d.%02d.%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond); return b;
}
static std::wstring clean(std::wstring s, size_t max) {
  for (auto& c : s) if (c < 32 || wcschr(L"<>:\"/\\|?*=", c)) c = L'_';
  if (s.size() > max) s.resize(max);
  while (!s.empty() && (s.back() == L' ' || s.back() == L'.')) s.pop_back();
  return s.empty() ? L"unnamed" : s;
}
// A name the page sent back must be a plain folder name, nothing that leads elsewhere.
static bool plain(const std::wstring& n) { return !n.empty() && n != L"." && n != L".." && n.find_first_of(L"\\/:*?\"<>|") == std::wstring::npos; }

// ---------------------------------------------------------------- mods
// <game>\mods\<name>\romfs\...; mods.txt holds the order (top wins) as "on|off|removed" + '|' + name. The game reads it too.

struct Mod { std::wstring name; std::string state; };
static fs::path mods_dir() { return g_game / L"mods"; }
static std::vector<Mod> mods_load() {
  std::vector<Mod> v; std::error_code e; std::istringstream in(read_text(mods_dir() / L"mods.txt")); std::string l;
  while (std::getline(in, l)) {
    while (!l.empty() && l.back() == '\r') l.pop_back();
    size_t s = l.find('|'); if (l.empty() || l[0] == '#' || s == std::string::npos) continue;
    Mod m{wide(l.substr(s + 1)), l.substr(0, s)};
    if (plain(m.name) && fs::is_directory(mods_dir() / m.name, e)) v.push_back(m);
  }
  // folders put there by hand show up too, turned off
  for (fs::directory_iterator it(mods_dir(), e), end; !e && it != end; it.increment(e)) {
    std::wstring n = it->path().filename().wstring(); if (!it->is_directory(e) || n[0] == L'.') continue;
    if (std::none_of(v.begin(), v.end(), [&](const Mod& m) { return same_name(m.name, n); })) v.push_back({n, "off"});
  }
  return v;
}
static void mods_save(const std::vector<Mod>& v) {
  std::string s = "# Koppile mods: the higher one wins. on|name, off|name, or removed|name (hidden in the launcher, files kept)\r\n";
  for (auto& m : v) s += m.state + "|" + utf8(m.name) + "\r\n";
  if (!write_text(mods_dir() / L"mods.txt", s)) tell("The mod list could not be saved.");
}
static void mods_show(const std::vector<Mod>& v) {
  std::string o; std::error_code e;
  for (auto& m : v) {
    if (m.state == "removed") continue; fs::path d = mods_dir() / m.name;
    o += std::string(o.empty() ? "" : ",") + "{\"name\":" + js(utf8(m.name)) + ",\"files\":" + std::to_string(count_files(d)) + ",\"on\":" + (m.state == "on" ? "true" : "false") +
         ",\"code\":" + (fs::is_directory(d / L"exefs", e) ? "true" : "false") + ",\"data\":" + (fs::is_directory(d / L"romfs", e) ? "true" : "false") + "}";
  }
  post("{\"t\":\"mods\",\"list\":[" + o + "]}");
}
void mods_send() { work([] { mods_show(mods_load()); }); }
void mods_set(const std::string& n, bool on) {
  work([=] { auto v = mods_load(); for (auto& m : v) if (utf8(m.name) == n) m.state = on ? "on" : "off"; mods_save(v); });
}
void mods_move(const std::string& n, int by) {
  work([=] {
    auto v = mods_load(); std::vector<size_t> shown; for (size_t i = 0; i < v.size(); i++) if (v[i].state != "removed") shown.push_back(i);
    for (size_t k = 0; k < shown.size(); k++) if (utf8(v[shown[k]].name) == n) {
      size_t t = k + (by < 0 ? -1 : 1); if (t < shown.size()) std::swap(v[shown[k]], v[shown[t]]); break; }
    mods_save(v); mods_show(v); });
}
void mods_remove(const std::string& n) {
  work([=] { auto v = mods_load(); for (auto& m : v) if (utf8(m.name) == n) m.state = "removed"; mods_save(v); mods_show(v); });
}
static bool has_layout(const fs::path& p) { std::error_code e; return fs::is_directory(p / L"romfs", e) || fs::is_directory(p / L"exefs", e); }
void mods_add(const std::wstring& folder) {
  work([=] {
    std::error_code e; fs::path p = folder; while (!p.has_filename() && p.has_parent_path()) p = p.parent_path();
    std::wstring leaf = p.filename().wstring();
    // the romfs folder itself, or a folder around the mod, is fine too
    if ((same_name(leaf, L"romfs") || same_name(leaf, L"exefs")) && p.has_parent_path()) p = p.parent_path();
    else if (!has_layout(p)) {
      std::vector<fs::path> in;
      for (fs::directory_iterator it(p, e), end; !e && it != end; it.increment(e)) if (it->is_directory(e) && has_layout(it->path())) in.push_back(it->path());
      if (in.size() == 1) p = in[0];
      else if (in.size() > 1) { tell("That folder holds " + std::to_string(in.size()) + " mods. Add them one at a time."); return; }
      else { tell("That folder isn't a mod: it has no romfs or exefs folder inside."); return; }
    }
    auto v = mods_load(); std::wstring name = clean(p.filename().wstring(), 60); fs::path to = mods_dir() / name;
    fs::path full = fs::weakly_canonical(p, e), home = fs::weakly_canonical(mods_dir(), e);
    if (same_name(full.parent_path().wstring(), home.wstring())) name = p.filename().wstring();                     // already in the mods folder
    else {
      auto hs = home.wstring(), fsx = full.wstring();
      if (hs.size() >= fsx.size() && same_name(hs.substr(0, fsx.size()), fsx)) { tell("That folder holds Koppile's own mods folder. Pick the mod itself."); return; }
      if (fs::exists(to, e)) {                          // a different one with that name: keep both
        bool hidden = std::any_of(v.begin(), v.end(), [&](const Mod& m) { return same_name(m.name, name) && m.state == "removed"; });
        if (!hidden || count_files(to) != count_files(p)) { for (int i = 2;; i++) { std::wstring n = name + L" (" + std::to_wstring(i) + L")"; if (!fs::exists(mods_dir() / n, e)) { name = n; break; } } to = mods_dir() / name; }
      }
      if (!fs::exists(to, e)) {                         // copied under another name first, so a half-copied mod never counts
        fs::path part = mods_dir() / (L".adding " + name); fs::remove_all(part, e);
        try { for (auto sub : {L"romfs", L"exefs"}) if (fs::is_directory(p / sub, e)) copy_tree(p / sub, part / sub); }
        catch (...) { fs::remove_all(part, e); throw; }
        fs::rename(part, to);
      }
    }
    v = mods_load(); v.erase(std::remove_if(v.begin(), v.end(), [&](const Mod& m) { return same_name(m.name, name) || m.name.rfind(L".adding ", 0) == 0; }), v.end());
    v.insert(v.begin(), {name, "on"}); mods_save(v); mods_show(v);
    if (fs::is_directory(mods_dir() / name / L"exefs", e))
      tell(fs::is_directory(mods_dir() / name / L"romfs", e)
        ? "This mod also changes the game's code (exefs). Koppile's game code is compiled on your PC, so that part does nothing here. Its romfs files work."
        : "This mod only changes the game's code (exefs). Koppile's game code is compiled on your PC, so it does nothing here.");
  });
}

// ---------------------------------------------------------------- saves
// The game's save is <game>\Koppile_data\save\user; backups are folders in save\backups, shared with the in-game menu.

static const wchar_t* TITLE = L"0100F4C009322000";
static fs::path save_dir() { return g_game / L"Koppile_data" / L"save" / L"user"; }
static fs::path backup_dir() { return g_game / L"Koppile_data" / L"save" / L"backups"; }

static void saves_show() {
  std::vector<std::wstring> v; std::error_code e;
  for (fs::directory_iterator it(backup_dir(), e), end; !e && it != end; it.increment(e)) {
    std::wstring n = it->path().filename().wstring(); if (it->is_directory(e) && n[0] != L'.') v.push_back(n); }
  std::sort(v.rbegin(), v.rend()); std::string o;
  for (auto& n : v) {
    bool dated = n.size() >= 19 && iswdigit(n[0]) && n[4] == L'-' && n[7] == L'-' && n[10] == L' ' && n[13] == L'.' && n[16] == L'.';
    std::string name = "Backup", when;
    if (dated) { when = utf8(n.substr(0, 10) + L"T" + n.substr(11, 2) + L":" + n.substr(14, 2) + L":" + n.substr(17, 2)); if (n.size() > 22) name = utf8(n.substr(22)); }
    else name = utf8(n);
    o += std::string(o.empty() ? "" : ",") + "{\"id\":" + js(utf8(n)) + ",\"name\":" + js(name) + ",\"when\":" + js(when) + "}";
  }
  // The story slots: <slot>single<day>.sav, one file per day played, so the highest day is where a slot is.
  int day[3] = {}, last = -1; fs::file_time_type at[3]{}; std::error_code se;
  for (fs::directory_iterator it(save_dir(), se), end; !se && it != end; it.increment(se)) {
    std::wstring n = it->path().filename().wstring(); int s, d; wchar_t tail[8] = {};
    if (swscanf_s(n.c_str(), L"%1dsingle%d%7ls", &s, &d, tail, 8) == 3 && s >= 0 && s < 3 && !wcscmp(tail, L".sav") && d > day[s]) {
      day[s] = d; std::error_code te; at[s] = it->last_write_time(te); }
  }
  std::string sl;
  for (int s = 0; s < 3; s++) if (day[s] && (last < 0 || at[s] > at[last])) last = s;
  for (int s = 0; s < 3; s++) if (day[s])
    sl += std::string(sl.empty() ? "" : ",") + "{\"slot\":" + std::to_string(s + 1) + ",\"day\":" + std::to_string(day[s]) + ",\"last\":" + (s == last ? "true" : "false") + "}";
  post("{\"t\":\"saves\",\"list\":[" + o + "],\"slots\":[" + sl + "]}");
}
void saves_send() { work(saves_show); }

static fs::path new_backup(const std::wstring& label) {    // a free name
  for (int i = 0;; i++) { fs::path p = backup_dir() / (stamp() + (label.empty() ? L"" : L" - " + label) + (i ? L" " + std::to_wstring(i + 1) : L"")); std::error_code e; if (!fs::exists(p, e)) return p; }
}
// Copies a save into a new backup folder: complete or not there at all.
static fs::path keep_copy(const fs::path& from, const std::wstring& label) {
  fs::path to = new_backup(label), part = backup_dir() / (L".copying " + to.filename().wstring()); std::error_code e;
  try { size_t want = count_files(from); if (copy_tree(from, part) != want) throw std::runtime_error("the copy isn't complete"); }
  catch (...) { fs::remove_all(part, e); throw; }
  fs::rename(part, to); return to;
}
void saves_backup() {
  work([] { if (!count_files(save_dir())) { tell("There's no save to back up yet. Play the game first, or import one."); return; } keep_copy(save_dir(), L""); saves_show(); });
}
// The current save is moved whole into the backups and the chosen one copied in its place: nothing is deleted or overwritten.
void saves_restore(const std::string& id) {
  work([=] {
    if (game_running()) { tell("Close the game first, then restore the save."); return; }
    std::wstring n = wide(id); std::error_code e; fs::path from = backup_dir() / n;
    if (!plain(n) || !count_files(from)) { tell("That backup isn't there any more."); saves_show(); return; }
    fs::path fresh = save_dir(); fresh += L".new";
    fs::remove_all(fresh, e);                            // our own unfinished copy from an earlier try, never a save
    if (copy_tree(from, fresh) != count_files(from)) throw std::runtime_error("the copy isn't complete");
    if (count_files(save_dir())) {
      fs::path old = new_backup(L"Auto backup before restore"); fs::rename(save_dir(), old);
      fs::rename(fresh, save_dir(), e);
      if (e) { fs::rename(old, save_dir()); throw std::runtime_error("the save could not be put in place; your current one is back"); }
    } else { fs::remove(save_dir(), e); fs::rename(fresh, save_dir()); }       // an empty folder at most
    saves_show(); post_text("note_saves", "Restored. Your save from before is in the list as a backup.");
  });
}
void saves_delete(const std::string& id) {               // asked in the page first; goes to the Recycle Bin
  work([=] {
    std::wstring n = wide(id); if (!plain(n)) return; std::error_code e;
    std::wstring from = fs::absolute(backup_dir() / n, e).wstring(); if (!fs::is_directory(from, e)) { saves_show(); return; }
    from.push_back(0); from.push_back(0);
    SHFILEOPSTRUCTW o{}; o.wFunc = FO_DELETE; o.pFrom = from.c_str(); o.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    if (SHFileOperationW(&o)) tell("The backup could not be deleted.");
    saves_show();
  });
}

// A Pikmin 3 Deluxe save folder: it has the game's own file names.
static bool is_save(const fs::path& d) {
  std::error_code e; bool gen = false, single = false;
  for (fs::directory_iterator it(d, e), end; !e && it != end; it.increment(e)) {
    if (!it->is_regular_file(e)) continue; std::wstring n = it->path().filename().wstring(); size_t i = 0;
    while (i < n.size() && iswdigit(n[i])) i++;
    if (!i || n.size() < 5 || n.substr(n.size() - 4) != L".sav") continue;
    if (n.compare(i, 3, L"gen") == 0) gen = true; if (n.compare(i, 6, L"single") == 0) single = true;
  }
  return gen || single;
}
static fs::file_time_type newest(const fs::path& d) {
  fs::file_time_type t = fs::file_time_type::min(); std::error_code e;
  for (fs::directory_iterator it(d, e), end; !e && it != end; it.increment(e)) if (it->is_regular_file(e)) t = std::max(t, it->last_write_time(e));
  return t;
}
static void find_saves(const fs::path& d, int depth, int& budget, std::vector<fs::path>& out) {
  if (budget-- <= 0) return;
  if (is_save(d)) { out.push_back(d); return; }
  std::error_code e; if (depth <= 0) return;
  if (is_save(d / L"0")) { out.push_back(d / L"0"); return; }          // Ryujinx: 0 is the save, 1 its working copy
  for (fs::directory_iterator it(d, fs::directory_options::skip_permission_denied, e), end; !e && it != end; it.increment(e))
    if (it->is_directory(e) && !it->is_symlink(e)) find_saves(it->path(), depth - 1, budget, out);
}
void saves_import(const std::wstring& folder) {
  work([=] {
    int budget = 20000; std::vector<fs::path> v; find_saves(folder, 7, budget, v);
    if (v.empty()) { tell(std::string("No Pikmin 3 Deluxe save was found in that folder. Pick the save folder of Yuzu or Ryujinx for title ") + utf8(TITLE) + "."); return; }
    std::sort(v.begin(), v.end(), [](const fs::path& a, const fs::path& b) { return newest(a) > newest(b); });
    fs::path f = folder; while (!f.has_filename() && f.has_parent_path()) f = f.parent_path();
    keep_copy(v[0], L"Imported - " + clean(f.filename().wstring(), 28)); saves_show();
    post_text("note_saves", "Imported into the list. Press its restore button to play it; your current save is backed up first.");
  });
}

// ---------------------------------------------------------------- settings: the same Koppile.ini as the in-game menu

static const char* KEYS[][2] = {                        // what the page may change: key and the ini section it's kept in
  {"fullscreen", "Display"}, {"language", "Display"}, {"fps_mode", "Performance"}, {"forced_vsync", "Performance"}, {"show_fps", "Display"},
  {"resolution", "Graphics"}, {"anti_aliasing", "Graphics"}, {"shadows", "Graphics"}, {"control_scheme", "Input"}, {"vibration", "Input"},
  // the new engine's own (its F1 menu's keys and sections)
  {"frame_mode", "Motion smoothing"}, {"render_scale", "Graphics"}, {"upscale", "Graphics"}, {"aa", "Graphics"}, {"tex_filter", "Graphics"}, {"vsync", "Display"}};
static fs::path ini_path() { return g_game / L"Koppile.ini"; }
static bool key_line(const std::string& l, const std::string& k) { return l.compare(0, k.size(), k) == 0 && l.size() > k.size() && l[k.size()] == '='; }
static std::vector<std::string> ini_lines() {
  std::vector<std::string> v; std::istringstream in(read_text(ini_path())); std::string l;
  while (std::getline(in, l)) { while (!l.empty() && l.back() == '\r') l.pop_back(); v.push_back(l); } return v;
}
void settings_send() {
  work([] {
    auto v = ini_lines(); std::string o;
    for (auto& k : KEYS) for (auto& l : v) if (key_line(l, k[0])) { o += std::string(o.empty() ? "" : ",") + js(k[0]) + ":" + js(l.substr(strlen(k[0]) + 1)); break; }
    std::error_code e;
    if (fs::exists(g_game / L"koppile_engine.exe", e)) o += std::string(o.empty() ? "" : ",") + "\"engine\":" + js(engine_choice());
    post(std::string("{\"t\":\"settings\",\"built\":") + (fs::exists(ini_path(), e) ? "true" : "false") + ",\"values\":{" + o + "}}");
  });
}
// The engine choice is the launcher's own, in engine.txt next to launcher.txt: not in Koppile.ini, which the classic exe rewrites.
// M7: the new engine is the default once it is built; "classic" (Legacy) only when picked.
std::string engine_choice() { std::error_code e; return read_text(g_work / L"engine.txt").rfind("classic", 0) != 0 && fs::exists(g_game / L"koppile_engine.exe", e) ? "new" : "classic"; }

void settings_set(const std::string& key, const std::string& value) {
  work([=] {
    if (key == "engine") { if (value == "new" || value == "classic") write_text(g_work / L"engine.txt", value); settings_send(); return; }
    if (game_running()) { tell("The game is running: change settings there with F1."); settings_send(); return; }
    const char* sec = nullptr; for (auto& k : KEYS) if (key == k[0]) sec = k[1];
    if (!sec || value.size() > 40 || value.find_first_of("\r\n") != std::string::npos) return;
    auto v = ini_lines(); bool done = false;
    for (auto& l : v) if (key_line(l, key)) { l = key + "=" + value; done = true; break; }
    if (!done) { std::string h = std::string("[") + sec + "]"; auto it = std::find(v.begin(), v.end(), h);
      if (it == v.end()) { v.push_back(h); v.push_back(key + "=" + value); } else v.insert(it + 1, key + "=" + value); }
    std::string s; for (auto& l : v) s += l + "\r\n";
    if (!write_text(ini_path(), s)) tell("The settings could not be saved.");
    settings_send();
  });
}
