// Koppile launcher, shared between its files. Part of Koppile (AGPL-3.0).
#pragma once
#define NOMINMAX
#include <windows.h>
#include <shobjidl.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
namespace fs = std::filesystem;

#define KOPPILE_VERSION "0.1.0-dev"
enum { WM_APP_JSON = WM_APP + 1, WM_APP_CALL, WM_APP_TELL, WM_APP_MIN };

extern fs::path g_root, g_work, g_game, g_test;
extern HWND g_hwnd;

std::wstring wide(const std::string&);
std::string utf8(const std::wstring&);
std::string js(const std::string&);
std::string read_text(const fs::path&);
bool write_text(const fs::path&, const std::string&);
void post(const std::string& json);                      // to the page
void post_text(const char* type, const std::string& v);
int ask(const std::wstring& text, UINT flags);           // window thread only
void tell(const std::string& text);                      // any thread
void work(std::function<void()>);
std::vector<std::wstring> pick_many(const wchar_t* title, const COMDLG_FILTERSPEC* types, UINT ntypes, const std::wstring& last);
std::wstring pick(const wchar_t* title, bool folder, const COMDLG_FILTERSPEC* types, UINT ntypes, const std::wstring& last);

// flow.cpp: the main button
void flow_status();
void flow_pick();
void flow_build();
void flow_play();
bool flow_busy();
void flow_stop();
std::string flow_log();
bool game_running();

// files.cpp: Mods, Saves, Settings
void mods_send();
void mods_set(const std::string& name, bool on);
void mods_move(const std::string& name, int by);
void mods_remove(const std::string& name);
void mods_add(const std::wstring& folder);
void saves_send();
void saves_backup();
void saves_restore(const std::string& id);
void saves_delete(const std::string& id);
void saves_import(const std::wstring& folder);
void settings_send();
void settings_set(const std::string& key, const std::string& value);
