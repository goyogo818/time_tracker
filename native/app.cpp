#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <wtsapi32.h>
#include <oleacc.h>
#include <oleauto.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <string>
#include <vector>
#include <mutex>
#include <thread>
#include <sstream>
#include <algorithm>
#include <cwctype>
#include <ctime>
#include <utility>
#include "../vendor/sqlite-amalgamation-3530400/sqlite3.h"
#include "web_ui.h"

static sqlite3* g_db = nullptr;
static std::mutex g_db_mutex, g_state_mutex;
static HWND g_hwnd = nullptr, g_status_hwnd = nullptr, g_total_hwnd = nullptr;
static HICON g_icon = nullptr;
static HFONT g_ui_font = nullptr, g_ui_bold_font = nullptr, g_pin_font = nullptr;
struct MiniUIAutomationElement;
struct MiniUIAutomationElementArray;
struct MiniUIAutomationCondition : IUnknown {};
struct MiniUIAutomationElement : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetFocus() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY**) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindFirst(int, MiniUIAutomationCondition*, MiniUIAutomationElement**) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindAll(int, MiniUIAutomationCondition*, MiniUIAutomationElementArray**) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindFirstBuildCache(int, MiniUIAutomationCondition*, IUnknown*, MiniUIAutomationElement**) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindAllBuildCache(int, MiniUIAutomationCondition*, IUnknown*, MiniUIAutomationElementArray**) = 0;
    virtual HRESULT STDMETHODCALLTYPE BuildUpdatedCache(IUnknown*, MiniUIAutomationElement**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentPropertyValue(LONG, VARIANT*) = 0;
};
struct MiniUIAutomationElementArray : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_Length(int*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetElement(int, MiniUIAutomationElement**) = 0;
};
struct MiniUIAutomation : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CompareElements(MiniUIAutomationElement*, MiniUIAutomationElement*, BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE CompareRuntimeIds(SAFEARRAY*, SAFEARRAY*, BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetRootElement(MiniUIAutomationElement**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ElementFromHandle(HWND, MiniUIAutomationElement**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ElementFromPoint(POINT, MiniUIAutomationElement**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFocusedElement(MiniUIAutomationElement**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetRootElementBuildCache(IUnknown*, MiniUIAutomationElement**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ElementFromHandleBuildCache(HWND, IUnknown*, MiniUIAutomationElement**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ElementFromPointBuildCache(POINT, IUnknown*, MiniUIAutomationElement**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFocusedElementBuildCache(IUnknown*, MiniUIAutomationElement**) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateTreeWalker(MiniUIAutomationCondition*, IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ControlViewWalker(IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ContentViewWalker(IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RawViewWalker(IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RawViewCondition(MiniUIAutomationCondition**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ControlViewCondition(MiniUIAutomationCondition**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ContentViewCondition(MiniUIAutomationCondition**) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCacheRequest(IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateTrueCondition(MiniUIAutomationCondition**) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateFalseCondition(MiniUIAutomationCondition**) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreatePropertyCondition(LONG, VARIANT, MiniUIAutomationCondition**) = 0;
};
static const CLSID CLSID_MiniCUIAutomation = { 0xff48dba4, 0x60ef, 0x4201, { 0xaa, 0x87, 0x54, 0x10, 0x3e, 0xef, 0x59, 0x4e } };
static const IID IID_MiniUIAutomation = { 0x30cbe57d, 0xd9d0, 0x452a, { 0xab, 0x13, 0x7a, 0xc5, 0xac, 0x48, 0x25, 0xee } };
static MiniUIAutomation* g_uia = nullptr;
static std::wstring g_exe_path, g_base_dir;
static constexpr int PORT = 17832;
static constexpr UINT WM_TRAY = WM_APP + 7;
static int g_idle_seconds = 300;
static long long g_paused_until = 0; // -1: indefinite, 0: running, >0: unix time
static bool g_locked = false;
static bool g_topmost = false;
static std::string g_state = "starting";

struct CurrentSession {
    sqlite3_int64 id = 0;
    std::time_t start = 0;
    std::time_t last_write = 0;
    std::string process, title, url, label;
    bool active() const { return id != 0; }
} g_current;

static std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr); return s;
}
static std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n); return w;
}
static std::string json_escape(const char* text) {
    std::string out; if (!text) return out;
    for (unsigned char c : std::string(text)) { switch (c) { case '"': out += "\\\""; break; case '\\': out += "\\\\"; break; case '\n': out += "\\n"; break; case '\r': out += "\\r"; break; case '\t': out += "\\t"; break; default: if (c < 32) { char b[8]; sprintf_s(b, "\\u%04x", c); out += b; } else out += (char)c; } } return out;
}
static std::string iso(std::time_t t) { std::tm tm{}; localtime_s(&tm, &t); char b[32]; std::strftime(b, sizeof(b), "%Y-%m-%dT%H:%M:%S", &tm); return b; }
static std::string range_start(const std::string& range) {
    std::time_t t = std::time(nullptr); std::tm tm{}; localtime_s(&tm, &t); tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
    if (range == "week") { tm.tm_mday -= (tm.tm_wday + 6) % 7; std::mktime(&tm); } else if (range == "month") tm.tm_mday = 1;
    return iso(std::mktime(&tm));
}
static void exec_sql(const char* sql) { char* err = nullptr; sqlite3_exec(g_db, sql, nullptr, nullptr, &err); if (err) sqlite3_free(err); }
static bool has_column(const char* table, const char* column) { std::string sql = "PRAGMA table_info(" + std::string(table) + ")"; sqlite3_stmt* st = nullptr; bool found = false; sqlite3_prepare_v2(g_db, sql.c_str(), -1, &st, nullptr); while (sqlite3_step(st) == SQLITE_ROW) if (_stricmp((const char*)sqlite3_column_text(st, 1), column) == 0) { found = true; break; } sqlite3_finalize(st); return found; }
static std::string db_setting(const char* key, const char* fallback) {
    sqlite3_stmt* st = nullptr; std::string value = fallback; sqlite3_prepare_v2(g_db, "SELECT value FROM settings WHERE key=?", -1, &st, nullptr); sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC); if (sqlite3_step(st) == SQLITE_ROW) value = (const char*)sqlite3_column_text(st, 0); sqlite3_finalize(st); return value;
}
static void set_db_setting(const char* key, const std::string& value) {
    std::lock_guard<std::mutex> lock(g_db_mutex); sqlite3_stmt* st = nullptr; sqlite3_prepare_v2(g_db, "INSERT OR REPLACE INTO settings(key,value) VALUES(?,?)", -1, &st, nullptr); sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC); sqlite3_bind_text(st, 2, value.c_str(), -1, SQLITE_TRANSIENT); sqlite3_step(st); sqlite3_finalize(st);
}
static void init_db() {
    std::string path = utf8(g_base_dir + L"time_tracker.db"); sqlite3_open_v2(path.c_str(), &g_db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    exec_sql("PRAGMA journal_mode=DELETE; PRAGMA synchronous=NORMAL; CREATE TABLE IF NOT EXISTS metadata(key TEXT PRIMARY KEY,value TEXT NOT NULL); CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY,value TEXT NOT NULL); CREATE TABLE IF NOT EXISTS rules(id INTEGER PRIMARY KEY AUTOINCREMENT,process TEXT NOT NULL DEFAULT '',title TEXT NOT NULL DEFAULT '',label TEXT NOT NULL,priority INTEGER NOT NULL DEFAULT 0);");
    std::string version; sqlite3_stmt* st = nullptr; sqlite3_prepare_v2(g_db, "SELECT value FROM metadata WHERE key='schema_version'", -1, &st, nullptr); if (sqlite3_step(st) == SQLITE_ROW) version = (const char*)sqlite3_column_text(st, 0); sqlite3_finalize(st);
    if (version != "2") {
        exec_sql("BEGIN; DROP TABLE IF EXISTS activity; DROP TABLE IF EXISTS sessions; CREATE TABLE sessions(id INTEGER PRIMARY KEY AUTOINCREMENT,start_time TEXT NOT NULL,end_time TEXT NOT NULL,duration INTEGER NOT NULL,process TEXT NOT NULL,title TEXT NOT NULL,label TEXT NOT NULL); CREATE INDEX ix_sessions_start ON sessions(start_time); INSERT OR REPLACE INTO metadata(key,value) VALUES('schema_version','2'); COMMIT;");
    } else exec_sql("CREATE TABLE IF NOT EXISTS sessions(id INTEGER PRIMARY KEY AUTOINCREMENT,start_time TEXT NOT NULL,end_time TEXT NOT NULL,duration INTEGER NOT NULL,process TEXT NOT NULL,title TEXT NOT NULL,label TEXT NOT NULL); CREATE INDEX IF NOT EXISTS ix_sessions_start ON sessions(start_time);");
    sqlite3_prepare_v2(g_db, "SELECT count(*) FROM rules", -1, &st, nullptr); int count = 0; if (sqlite3_step(st) == SQLITE_ROW) count = sqlite3_column_int(st, 0); sqlite3_finalize(st);
    if (!count) exec_sql(u8"INSERT INTO rules(process,title,label,priority) VALUES('code.exe;devenv.exe;rider64.exe','','编程',10),('notepad.exe;cmd.exe;powershell.exe;windowsterminal.exe','','编程',20),('steam.exe;wechat.exe;qq.exe','','娱乐',30),('chrome.exe;msedge.exe;firefox.exe','YouTube;哔哩哔哩;Bilibili','娱乐',40),('chrome.exe;msedge.exe;firefox.exe','','瞎逛',50);");
    if (!has_column("rules", "rule_type")) exec_sql("ALTER TABLE rules ADD COLUMN rule_type TEXT NOT NULL DEFAULT 'process'");
    if (!has_column("sessions", "url")) exec_sql("ALTER TABLE sessions ADD COLUMN url TEXT NOT NULL DEFAULT ''");
    g_idle_seconds = std::max(60, atoi(db_setting("idle_seconds", "300").c_str())); g_paused_until = _atoi64(db_setting("pause_until", "0").c_str()); if (g_paused_until > 0 && g_paused_until <= (long long)std::time(nullptr)) g_paused_until = 0;
}
static bool term_match(const std::string& terms, const std::string& value, bool exact) {
    if (terms.empty()) return true; size_t pos = 0; std::string lv = value; std::transform(lv.begin(), lv.end(), lv.begin(), ::tolower);
    while (pos <= terms.size()) { size_t end = terms.find(';', pos); std::string term = terms.substr(pos, end == std::string::npos ? end : end - pos); std::transform(term.begin(), term.end(), term.begin(), ::tolower); if (!term.empty() && (exact ? lv == term : lv.find(term) != std::string::npos)) return true; if (end == std::string::npos) break; pos = end + 1; } return false;
}
static bool is_web_browser(const std::string& process) { return _stricmp(process.c_str(), "chrome.exe") == 0 || _stricmp(process.c_str(), "msedge.exe") == 0; }
struct RuleSnapshot { std::string type, process, condition, label; };
static bool rule_matches(const RuleSnapshot& rule, const std::string& process, const std::string& title, const std::string& url) {
    return rule.type == "browser" ? (is_web_browser(process) && !url.empty() && term_match(rule.condition, url, false)) : (term_match(rule.process, process, true) && term_match(rule.condition, title, false));
}
static std::string classify(const std::string& process, const std::string& title, const std::string& url) {
    std::lock_guard<std::mutex> lock(g_db_mutex); sqlite3_stmt* st = nullptr; std::string label = u8"未分类"; sqlite3_prepare_v2(g_db, "SELECT rule_type,process,title,label FROM rules ORDER BY priority,id", -1, &st, nullptr);
    while (sqlite3_step(st) == SQLITE_ROW) { RuleSnapshot rule{ (const char*)sqlite3_column_text(st, 0), (const char*)sqlite3_column_text(st, 1), (const char*)sqlite3_column_text(st, 2), (const char*)sqlite3_column_text(st, 3) }; if (rule_matches(rule, process, title, url)) { label = rule.label; break; } } sqlite3_finalize(st); return label;
}
static void reclassify_sessions_locked() {
    std::vector<RuleSnapshot> rules; sqlite3_stmt* st = nullptr; sqlite3_prepare_v2(g_db, "SELECT rule_type,process,title,label FROM rules ORDER BY priority,id", -1, &st, nullptr);
    while (sqlite3_step(st) == SQLITE_ROW) rules.push_back({ (const char*)sqlite3_column_text(st, 0), (const char*)sqlite3_column_text(st, 1), (const char*)sqlite3_column_text(st, 2), (const char*)sqlite3_column_text(st, 3) }); sqlite3_finalize(st);
    struct SessionLabel { sqlite3_int64 id; std::string process, title, url, oldLabel, newLabel; }; std::vector<SessionLabel> changes;
    sqlite3_prepare_v2(g_db, "SELECT id,process,title,url,label FROM sessions", -1, &st, nullptr);
    while (sqlite3_step(st) == SQLITE_ROW) { SessionLabel item{ sqlite3_column_int64(st, 0), (const char*)sqlite3_column_text(st, 1), (const char*)sqlite3_column_text(st, 2), (const char*)sqlite3_column_text(st, 3), (const char*)sqlite3_column_text(st, 4), u8"未分类" }; for (const auto& rule : rules) if (rule_matches(rule, item.process, item.title, item.url)) { item.newLabel = rule.label; break; } if (item.newLabel != item.oldLabel) changes.push_back(std::move(item)); } sqlite3_finalize(st);
    if (changes.empty()) return; exec_sql("BEGIN"); sqlite3_prepare_v2(g_db, "UPDATE sessions SET label=? WHERE id=?", -1, &st, nullptr); for (const auto& item : changes) { sqlite3_bind_text(st, 1, item.newLabel.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_int64(st, 2, item.id); sqlite3_step(st); sqlite3_reset(st); sqlite3_clear_bindings(st); } sqlite3_finalize(st); exec_sql("COMMIT");
}
static bool url_candidate(const std::wstring& value) { if (value.size() < 3 || value.size() > 4096 || value.find(L' ') != std::wstring::npos) return false; return value.find(L'.') != std::wstring::npos || value.rfind(L"http://", 0) == 0 || value.rfind(L"https://", 0) == 0 || value.rfind(L"localhost", 0) == 0; }
static bool variant_rect(const VARIANT& value, double& left, double& top, double& width, double& height) {
    if (value.vt != (VT_ARRAY | VT_R8) || !value.parray || SafeArrayGetDim(value.parray) != 1) return false;
    LONG low = 0, high = -1; if (FAILED(SafeArrayGetLBound(value.parray, 1, &low)) || FAILED(SafeArrayGetUBound(value.parray, 1, &high)) || high - low + 1 < 4) return false;
    double* data = nullptr; if (FAILED(SafeArrayAccessData(value.parray, (void**)&data)) || !data) return false; left = data[0]; top = data[1]; width = data[2]; height = data[3]; SafeArrayUnaccessData(value.parray); return true;
}
static std::wstring uia_browser_url(HWND hwnd) {
    if (!g_uia) return {}; MiniUIAutomationElement* root = nullptr; if (FAILED(g_uia->ElementFromHandle(hwnd, &root)) || !root) return {};
    VARIANT type{}; VariantInit(&type); type.vt = VT_I4; type.lVal = 50004; // UIA_EditControlTypeId
    MiniUIAutomationCondition* condition = nullptr; MiniUIAutomationElementArray* elements = nullptr; std::wstring best; int bestScore = -1;
    if (SUCCEEDED(g_uia->CreatePropertyCondition(30003, type, &condition)) && condition && SUCCEEDED(root->FindAll(4, condition, &elements)) && elements) { // ControlType, descendants
        RECT window{}; GetWindowRect(hwnd, &window); int count = 0; elements->get_Length(&count); count = std::min(count, 128);
        for (int i = 0; i < count; ++i) {
            MiniUIAutomationElement* element = nullptr; if (FAILED(elements->GetElement(i, &element)) || !element) continue;
            VARIANT value{}, rect{}, automationId{}, name{}; VariantInit(&value); VariantInit(&rect); VariantInit(&automationId); VariantInit(&name);
            element->GetCurrentPropertyValue(30045, &value); // UIA_ValueValuePropertyId
            std::wstring candidate = value.vt == VT_BSTR && value.bstrVal ? std::wstring(value.bstrVal, SysStringLen(value.bstrVal)) : std::wstring();
            if (url_candidate(candidate)) {
                int score = 0; double left = 0, top = 0, width = 0, height = 0; element->GetCurrentPropertyValue(30001, &rect); // BoundingRectangle
                if (variant_rect(rect, left, top, width, height) && top >= window.top && top < window.top + 240 && width >= 180 && height > 0 && height < 100) score += 100;
                element->GetCurrentPropertyValue(30011, &automationId); element->GetCurrentPropertyValue(30005, &name);
                std::wstring identity; if (automationId.vt == VT_BSTR && automationId.bstrVal) identity += automationId.bstrVal; if (name.vt == VT_BSTR && name.bstrVal) { identity += L' '; identity += name.bstrVal; }
                std::transform(identity.begin(), identity.end(), identity.begin(), ::towlower); if (identity.find(L"address") != std::wstring::npos || identity.find(L"omnibox") != std::wstring::npos || identity.find(L"地址") != std::wstring::npos) score += 50;
                if (score > bestScore) { bestScore = score; best = candidate; }
            }
            VariantClear(&value); VariantClear(&rect); VariantClear(&automationId); VariantClear(&name); element->Release();
        }
    }
    if (elements) elements->Release(); if (condition) condition->Release(); root->Release(); return bestScore >= 100 ? best : std::wstring();
}
static bool find_address_value(IAccessible* acc, const VARIANT& child, LONG windowTop, int depth, int& budget, std::wstring& result) {
    if (!acc || depth > 10 || --budget <= 0) return false; VARIANT role{}; VariantInit(&role); BSTR value = nullptr; LONG x = 0, y = 0, w = 0, h = 0; bool found = false;
    if (SUCCEEDED(acc->get_accRole(child, &role)) && role.vt == VT_I4 && role.lVal == ROLE_SYSTEM_TEXT && SUCCEEDED(acc->get_accValue(child, &value)) && value) { std::wstring candidate(value, SysStringLen(value)); if (y == 0) acc->accLocation(&x, &y, &w, &h, child); if (y >= windowTop && y < windowTop + 220 && h > 0 && h < 100 && url_candidate(candidate)) { result = candidate; found = true; } }
    if (value) SysFreeString(value); VariantClear(&role); if (found || child.vt != VT_I4 || child.lVal != CHILDID_SELF) return found;
    LONG count = 0; if (FAILED(acc->get_accChildCount(&count)) || count <= 0) return false; LONG obtained = 0; std::vector<VARIANT> children((size_t)std::min<LONG>(count, 256)); for (auto& v : children) VariantInit(&v); if (FAILED(AccessibleChildren(acc, 0, (LONG)children.size(), children.data(), &obtained))) return false;
    for (LONG i = 0; i < obtained && !found; ++i) { if (children[i].vt == VT_DISPATCH && children[i].pdispVal) { IAccessible* nested = nullptr; if (SUCCEEDED(children[i].pdispVal->QueryInterface(IID_IAccessible, (void**)&nested)) && nested) { VARIANT self{}; self.vt = VT_I4; self.lVal = CHILDID_SELF; found = find_address_value(nested, self, windowTop, depth + 1, budget, result); nested->Release(); } } else if (children[i].vt == VT_I4) found = find_address_value(acc, children[i], windowTop, depth + 1, budget, result); VariantClear(&children[i]); }
    for (LONG i = obtained; i < (LONG)children.size(); ++i) VariantClear(&children[i]); return found;
}
static std::string browser_url(HWND hwnd) { std::wstring value = uia_browser_url(hwnd); if (!value.empty()) return utf8(value); IAccessible* root = nullptr; if (FAILED(AccessibleObjectFromWindow(hwnd, OBJID_CLIENT, IID_IAccessible, (void**)&root)) || !root) return {}; RECT r{}; GetWindowRect(hwnd, &r); VARIANT self{}; self.vt = VT_I4; self.lVal = CHILDID_SELF; int budget = 1200; find_address_value(root, self, r.top, 0, budget, value); root->Release(); return utf8(value); }
static void update_current_locked(std::time_t end) {
    if (!g_current.active()) return; if (end <= g_current.start) end = g_current.start + 1; int duration = (int)(end - g_current.start); std::string endIso = iso(end);
    std::lock_guard<std::mutex> dbLock(g_db_mutex); sqlite3_stmt* st = nullptr; sqlite3_prepare_v2(g_db, "UPDATE sessions SET end_time=?,duration=? WHERE id=?", -1, &st, nullptr); sqlite3_bind_text(st, 1, endIso.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_int(st, 2, duration); sqlite3_bind_int64(st, 3, g_current.id); sqlite3_step(st); sqlite3_finalize(st); g_current.last_write = end;
}
static void close_current_locked(std::time_t end) { if (!g_current.active()) return; update_current_locked(end); g_current = {}; }
static void start_current_locked(std::time_t now, const std::string& process, const std::string& title, const std::string& url, const std::string& label) {
    std::string stamp = iso(now); std::lock_guard<std::mutex> dbLock(g_db_mutex); sqlite3_stmt* st = nullptr; sqlite3_prepare_v2(g_db, "INSERT INTO sessions(start_time,end_time,duration,process,title,url,label) VALUES(?,?,0,?,?,?,?)", -1, &st, nullptr); sqlite3_bind_text(st, 1, stamp.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_text(st, 2, stamp.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_text(st, 3, process.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_text(st, 4, title.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_text(st, 5, url.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_text(st, 6, label.c_str(), -1, SQLITE_TRANSIENT); sqlite3_step(st); g_current = { sqlite3_last_insert_rowid(g_db), now, now, process, title, url, label }; sqlite3_finalize(st);
}
static void checkpoint_current() { std::lock_guard<std::mutex> lock(g_state_mutex); if (g_current.active()) update_current_locked(std::time(nullptr)); }
static bool is_paused_locked(std::time_t now) { if (g_paused_until == -1) return true; if (g_paused_until > now) return true; if (g_paused_until > 0) { g_paused_until = 0; set_db_setting("pause_until", "0"); } return false; }
static void set_pause(int minutes) {
    std::time_t now = std::time(nullptr); { std::lock_guard<std::mutex> lock(g_state_mutex); close_current_locked(now); g_paused_until = minutes < 0 ? -1 : (minutes == 0 ? 0 : (long long)now + minutes * 60); g_state = g_paused_until ? "paused" : "running"; } set_db_setting("pause_until", std::to_string(g_paused_until));
}
static void set_locked(bool locked) { std::lock_guard<std::mutex> lock(g_state_mutex); g_locked = locked; if (locked) { close_current_locked(std::time(nullptr)); g_state = "locked"; } }
static void tracking_tick() {
    std::time_t now = std::time(nullptr); LASTINPUTINFO li{ sizeof(li) }; GetLastInputInfo(&li); DWORD idle = (GetTickCount() - li.dwTime) / 1000;
    { std::lock_guard<std::mutex> lock(g_state_mutex); if (g_locked) { g_state = "locked"; return; } if (is_paused_locked(now)) { close_current_locked(now); g_state = "paused"; return; } if ((int)idle >= g_idle_seconds) { close_current_locked(now); g_state = "idle"; return; } }
    HWND w = GetForegroundWindow(); if (!w) return; DWORD pid = 0; GetWindowThreadProcessId(w, &pid); HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid); if (!ph) return;
    wchar_t path[32768]{}, title[2048]{}; DWORD size = ARRAYSIZE(path); bool ok = QueryFullProcessImageNameW(ph, 0, path, &size); CloseHandle(ph); if (!ok) return; GetWindowTextW(w, title, ARRAYSIZE(title)); std::string proc = utf8(PathFindFileNameW(path)), ttl = utf8(title), url = is_web_browser(proc) ? browser_url(w) : std::string(); std::string label = classify(proc, ttl, url);
    std::lock_guard<std::mutex> lock(g_state_mutex); bool changed = !g_current.active() || g_current.process != proc || g_current.title != ttl || g_current.url != url || g_current.label != label || iso(g_current.start).substr(0, 10) != iso(now).substr(0, 10); if (changed) { close_current_locked(now); start_current_locked(now, proc, ttl, url, label); } else if (now - g_current.last_write >= 15) update_current_locked(now); g_state = "running";
}
static std::string url_decode(std::string s) { std::string out; for (size_t i = 0; i < s.size(); i++) { if (s[i] == '+') out += ' '; else if (s[i] == '%' && i + 2 < s.size()) { char h[3] = { s[i + 1], s[i + 2], 0 }; out += (char)strtol(h, nullptr, 16); i += 2; } else out += s[i]; } return out; }
static std::string param(const std::string& src, const std::string& key) { size_t pos = 0; while (pos <= src.size()) { size_t end = src.find('&', pos), eq = src.find('=', pos); if (eq != std::string::npos && (end == std::string::npos || eq < end) && src.substr(pos, eq - pos) == key) return url_decode(src.substr(eq + 1, (end == std::string::npos ? src.size() : end) - eq - 1)); if (end == std::string::npos) break; pos = end + 1; } return {}; }
static bool autostart_enabled() { HKEY key{}; if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &key) != ERROR_SUCCESS) return false; DWORD type = 0, size = 0; bool yes = RegQueryValueExW(key, L"TimeTrackerLite", nullptr, &type, nullptr, &size) == ERROR_SUCCESS; RegCloseKey(key); return yes; }
static void set_autostart(bool enabled) { HKEY key{}; RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr); if (enabled) { std::wstring value = L"\"" + g_exe_path + L"\" --minimized"; RegSetValueExW(key, L"TimeTrackerLite", 0, REG_SZ, (BYTE*)value.c_str(), (DWORD)((value.size() + 1) * sizeof(wchar_t))); } else RegDeleteValueW(key, L"TimeTrackerLite"); RegCloseKey(key); }
static std::string stats_json(const std::string& range, const std::string& date) {
    checkpoint_current(); std::lock_guard<std::mutex> lock(g_db_mutex); bool exact = range == "date" && date.size() == 10; std::string filter = exact ? date : range_start(range), out = "{\"labels\":["; sqlite3_stmt* st = nullptr; bool first = true;
    const char* q1 = exact ? "SELECT label,sum(duration) FROM sessions WHERE substr(start_time,1,10)=? GROUP BY label ORDER BY sum(duration) DESC" : "SELECT label,sum(duration) FROM sessions WHERE start_time>=? GROUP BY label ORDER BY sum(duration) DESC"; sqlite3_prepare_v2(g_db, q1, -1, &st, nullptr); sqlite3_bind_text(st, 1, filter.c_str(), -1, SQLITE_TRANSIENT); while (sqlite3_step(st) == SQLITE_ROW) { if (!first) out += ','; first = false; out += "{\"name\":\"" + json_escape((const char*)sqlite3_column_text(st, 0)) + "\",\"seconds\":" + std::to_string(sqlite3_column_int64(st, 1)) + "}"; } sqlite3_finalize(st); out += "],\"details\":["; first = true;
    const char* q2 = exact ? "SELECT label,process,title,url,sum(duration) FROM sessions WHERE substr(start_time,1,10)=? GROUP BY label,process,title,url ORDER BY sum(duration) DESC" : "SELECT label,process,title,url,sum(duration) FROM sessions WHERE start_time>=? GROUP BY label,process,title,url ORDER BY sum(duration) DESC"; sqlite3_prepare_v2(g_db, q2, -1, &st, nullptr); sqlite3_bind_text(st, 1, filter.c_str(), -1, SQLITE_TRANSIENT); while (sqlite3_step(st) == SQLITE_ROW) { if (!first) out += ','; first = false; out += "{\"label\":\"" + json_escape((const char*)sqlite3_column_text(st, 0)) + "\",\"process\":\"" + json_escape((const char*)sqlite3_column_text(st, 1)) + "\",\"title\":\"" + json_escape((const char*)sqlite3_column_text(st, 2)) + "\",\"url\":\"" + json_escape((const char*)sqlite3_column_text(st, 3)) + "\",\"seconds\":" + std::to_string(sqlite3_column_int64(st, 4)) + "}"; } sqlite3_finalize(st); out += "],\"timeline\":["; first = true;
    if (exact || range == "today") { const char* q3 = exact ? "SELECT start_time,end_time,label,duration FROM sessions WHERE substr(start_time,1,10)=? AND duration>0 ORDER BY start_time" : "SELECT start_time,end_time,label,duration FROM sessions WHERE start_time>=? AND duration>0 ORDER BY start_time"; sqlite3_prepare_v2(g_db, q3, -1, &st, nullptr); sqlite3_bind_text(st, 1, filter.c_str(), -1, SQLITE_TRANSIENT); while (sqlite3_step(st) == SQLITE_ROW) { if (!first) out += ','; first = false; out += "{\"start\":\"" + json_escape((const char*)sqlite3_column_text(st, 0)) + "\",\"end\":\"" + json_escape((const char*)sqlite3_column_text(st, 1)) + "\",\"label\":\"" + json_escape((const char*)sqlite3_column_text(st, 2)) + "\",\"seconds\":" + std::to_string(sqlite3_column_int64(st, 3)) + "}"; } sqlite3_finalize(st); } return out + "]}";
}
static std::string dates_json() { checkpoint_current(); std::lock_guard<std::mutex> lock(g_db_mutex); std::string out = "{\"dates\":["; sqlite3_stmt* st = nullptr; bool first = true; sqlite3_prepare_v2(g_db, "SELECT DISTINCT substr(start_time,1,10) FROM sessions WHERE duration>0 ORDER BY start_time DESC", -1, &st, nullptr); while (sqlite3_step(st) == SQLITE_ROW) { if (!first) out += ','; first = false; out += "\"" + json_escape((const char*)sqlite3_column_text(st, 0)) + "\""; } sqlite3_finalize(st); return out + "]}"; }
static std::pair<long long, long long> today_totals(const std::string& label, std::time_t now, std::time_t lastWrite, std::time_t sessionStart) {
    std::tm day{}; localtime_s(&day, &now); day.tm_hour = day.tm_min = day.tm_sec = 0; std::time_t startTime = std::mktime(&day); day.tm_mday += 1; std::time_t endTime = std::mktime(&day); std::string start = iso(startTime), end = iso(endTime); long long all = 0, category = 0;
    { std::lock_guard<std::mutex> lock(g_db_mutex); sqlite3_stmt* st = nullptr; sqlite3_prepare_v2(g_db, "SELECT coalesce(sum(duration),0),coalesce(sum(CASE WHEN label=? THEN duration ELSE 0 END),0) FROM sessions WHERE start_time>=? AND start_time<?", -1, &st, nullptr); sqlite3_bind_text(st, 1, label.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_text(st, 2, start.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_text(st, 3, end.c_str(), -1, SQLITE_TRANSIENT); if (sqlite3_step(st) == SQLITE_ROW) { all = sqlite3_column_int64(st, 0); category = sqlite3_column_int64(st, 1); } sqlite3_finalize(st); }
    if (sessionStart >= startTime && sessionStart < endTime && now > lastWrite) { long long pending = now - lastWrite; all += pending; category += pending; } return { category, all };
}
static std::string status_json() { std::string state, process, title, url, label; std::time_t now = std::time(nullptr), lastWrite = now, sessionStart = now; long long pausedUntil = 0; int elapsed = 0; bool active = false; { std::lock_guard<std::mutex> lock(g_state_mutex); state = g_state; process = g_current.process; title = g_current.title; url = g_current.url; label = g_current.label; pausedUntil = g_paused_until; active = g_current.active(); if (active) { elapsed = (int)(now - g_current.start); lastWrite = g_current.last_write; sessionStart = g_current.start; } } auto totals = active ? today_totals(label, now, lastWrite, sessionStart) : std::pair<long long,long long>{ 0, 0 }; return "{\"state\":\"" + state + "\",\"process\":\"" + json_escape(process.c_str()) + "\",\"title\":\"" + json_escape(title.c_str()) + "\",\"url\":\"" + json_escape(url.c_str()) + "\",\"label\":\"" + json_escape(label.c_str()) + "\",\"elapsed\":" + std::to_string(elapsed) + ",\"pausedUntil\":" + std::to_string(pausedUntil) + ",\"todayCategory\":" + std::to_string(totals.first) + ",\"todayTotal\":" + std::to_string(totals.second) + "}"; }
static std::string rules_json() { std::lock_guard<std::mutex> lock(g_db_mutex); std::string out = "{\"autostart\":" + std::string(autostart_enabled() ? "true" : "false") + ",\"idleMinutes\":" + std::to_string(g_idle_seconds / 60) + ",\"rules\":["; sqlite3_stmt* st = nullptr; bool first = true; sqlite3_prepare_v2(g_db, "SELECT id,rule_type,process,title,label FROM rules ORDER BY priority,id", -1, &st, nullptr); while (sqlite3_step(st) == SQLITE_ROW) { if (!first) out += ','; first = false; out += "{\"id\":" + std::to_string(sqlite3_column_int(st, 0)) + ",\"type\":\"" + json_escape((const char*)sqlite3_column_text(st, 1)) + "\",\"process\":\"" + json_escape((const char*)sqlite3_column_text(st, 2)) + "\",\"title\":\"" + json_escape((const char*)sqlite3_column_text(st, 3)) + "\",\"label\":\"" + json_escape((const char*)sqlite3_column_text(st, 4)) + "\"}"; } sqlite3_finalize(st); return out + "]}"; }
static void save_rule(const std::string& body) { int id = atoi(param(body, "id").c_str()); std::string type = param(body, "type") == "browser" ? "browser" : "process", p = param(body, "process"), t = param(body, "title"), l = param(body, "label"); if (l.empty()) l = u8"未分类"; std::lock_guard<std::mutex> lock(g_db_mutex); sqlite3_stmt* st = nullptr; if (id) { sqlite3_prepare_v2(g_db, "UPDATE rules SET rule_type=?,process=?,title=?,label=? WHERE id=?", -1, &st, nullptr); sqlite3_bind_int(st, 5, id); } else sqlite3_prepare_v2(g_db, "INSERT INTO rules(rule_type,process,title,label,priority) VALUES(?,?,?,?,(SELECT coalesce(max(priority),0)+10 FROM rules))", -1, &st, nullptr); sqlite3_bind_text(st, 1, type.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_text(st, 2, p.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_text(st, 3, t.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_text(st, 4, l.c_str(), -1, SQLITE_TRANSIENT); sqlite3_step(st); sqlite3_finalize(st); reclassify_sessions_locked(); }
static void delete_rule(int id) { std::lock_guard<std::mutex> lock(g_db_mutex); sqlite3_stmt* st = nullptr; sqlite3_prepare_v2(g_db, "DELETE FROM rules WHERE id=?", -1, &st, nullptr); sqlite3_bind_int(st, 1, id); sqlite3_step(st); sqlite3_finalize(st); reclassify_sessions_locked(); }
static void move_rule(int id, bool up) { std::lock_guard<std::mutex> lock(g_db_mutex); sqlite3_stmt* st = nullptr; sqlite3_prepare_v2(g_db, "SELECT priority FROM rules WHERE id=?", -1, &st, nullptr); sqlite3_bind_int(st, 1, id); int priority = 0; if (sqlite3_step(st) == SQLITE_ROW) priority = sqlite3_column_int(st, 0); sqlite3_finalize(st); const char* sql = up ? "SELECT id,priority FROM rules WHERE priority<? ORDER BY priority DESC,id DESC LIMIT 1" : "SELECT id,priority FROM rules WHERE priority>? ORDER BY priority,id LIMIT 1"; sqlite3_prepare_v2(g_db, sql, -1, &st, nullptr); sqlite3_bind_int(st, 1, priority); int other = 0, otherPriority = 0; if (sqlite3_step(st) == SQLITE_ROW) { other = sqlite3_column_int(st, 0); otherPriority = sqlite3_column_int(st, 1); } sqlite3_finalize(st); if (other) { sqlite3_prepare_v2(g_db, "UPDATE rules SET priority=CASE id WHEN ? THEN ? WHEN ? THEN ? END WHERE id IN (?,?)", -1, &st, nullptr); sqlite3_bind_int(st, 1, id); sqlite3_bind_int(st, 2, otherPriority); sqlite3_bind_int(st, 3, other); sqlite3_bind_int(st, 4, priority); sqlite3_bind_int(st, 5, id); sqlite3_bind_int(st, 6, other); sqlite3_step(st); sqlite3_finalize(st); reclassify_sessions_locked(); } }
static void reply(SOCKET s, const std::string& body, const char* type = "application/json; charset=utf-8", int status = 200) { std::ostringstream h; h << "HTTP/1.1 " << status << (status == 200 ? " OK" : " Not Found") << "\r\nContent-Type: " << type << "\r\nContent-Length: " << body.size() << "\r\nConnection: close\r\nX-Content-Type-Options: nosniff\r\n\r\n"; std::string data = h.str() + body; send(s, data.data(), (int)data.size(), 0); }
static void handle_client(SOCKET s) {
    std::string req; char buf[8192]; int n; while (req.find("\r\n\r\n") == std::string::npos && (n = recv(s, buf, sizeof(buf), 0)) > 0) req.append(buf, n); if (req.empty()) return; size_t a = req.find(' '), b = req.find(' ', a + 1); std::string method = req.substr(0, a), target = req.substr(a + 1, b - a - 1), body; size_t headerEnd = req.find("\r\n\r\n"), contentLength = 0, cl = req.find("Content-Length:"); if (cl != std::string::npos) contentLength = atoi(req.c_str() + cl + 15); body = req.substr(headerEnd + 4); while (body.size() < contentLength && (n = recv(s, buf, sizeof(buf), 0)) > 0) body.append(buf, n); std::string path = target, query; size_t q = target.find('?'); if (q != std::string::npos) { path = target.substr(0, q); query = target.substr(q + 1); }
    if (path == "/" || path == "/index.html") reply(s, WEB_UI, "text/html; charset=utf-8"); else if (path == "/api/stats") reply(s, stats_json(param(query, "range"), param(query, "date"))); else if (path == "/api/dates") reply(s, dates_json()); else if (path == "/api/status") reply(s, status_json()); else if (path == "/api/rules") reply(s, rules_json()); else if (path == "/api/rule" && method == "POST") { save_rule(body); reply(s, "{\"ok\":true}"); } else if (path == "/api/rule" && method == "DELETE") { delete_rule(atoi(param(query, "id").c_str())); reply(s, "{\"ok\":true}"); } else if (path == "/api/rule/move" && method == "POST") { move_rule(atoi(param(query, "id").c_str()), param(query, "direction") == "up"); reply(s, "{\"ok\":true}"); } else if (path == "/api/autostart" && method == "POST") { set_autostart(param(query, "enabled") == "1"); reply(s, "{\"ok\":true}"); } else if (path == "/api/pause" && method == "POST") { set_pause(atoi(param(query, "minutes").c_str())); reply(s, "{\"ok\":true}"); } else if (path == "/api/idle" && method == "POST") { int minutes = std::clamp(atoi(param(query, "minutes").c_str()), 1, 120); g_idle_seconds = minutes * 60; set_db_setting("idle_seconds", std::to_string(g_idle_seconds)); reply(s, "{\"ok\":true}"); } else reply(s, "not found", "text/plain", 404);
}
static void server_loop() { WSADATA wd{}; WSAStartup(MAKEWORD(2, 2), &wd); SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); sockaddr_in addr{}; addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); addr.sin_port = htons(PORT); if (bind(server, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) return; listen(server, 8); while (true) { SOCKET client = accept(server, nullptr, nullptr); if (client != INVALID_SOCKET) { handle_client(client); closesocket(client); } } }
static void open_page(const wchar_t* hash) { std::wstring url = L"http://127.0.0.1:" + std::to_wstring(PORT) + L"/" + hash; ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
static void show_tray(bool add) { NOTIFYICONDATAW ni{ sizeof(ni) }; ni.hWnd = g_hwnd; ni.uID = 1; ni.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; ni.uCallbackMessage = WM_TRAY; ni.hIcon = g_icon; wcscpy_s(ni.szTip, L"时间统计"); Shell_NotifyIconW(add ? NIM_ADD : NIM_DELETE, &ni); }
static void update_native_status() {
    std::string text, totalText; std::string label; std::time_t now = std::time(nullptr), lastWrite = now, sessionStart = now; bool active = false;
    { std::lock_guard<std::mutex> lock(g_state_mutex); if (g_state == "paused") text = u8"已暂停记录"; else if (g_state == "idle") text = u8"离开状态"; else if (g_state == "locked") text = u8"锁屏中"; else text = g_current.active() ? g_current.label + " · " + g_current.process : u8"正在等待活动窗口"; active = g_current.active(); if (active) { label = g_current.label; lastWrite = g_current.last_write; sessionStart = g_current.start; } }
    if (active) {
        auto totals = today_totals(label, now, lastWrite, sessionStart); long long category = totals.first, all = totals.second;
        double ratio = all > 0 ? category * 100.0 / all : 0; char b[256]; sprintf_s(b, u8"今日%s %02lld:%02lld:%02lld · %.1f%%", label.c_str(), category / 3600, category % 3600 / 60, category % 60, ratio); totalText = b;
    } else totalText = u8"当前未计时";
    if (g_status_hwnd) SetWindowTextW(g_status_hwnd, wide(text).c_str()); if (g_total_hwnd) SetWindowTextW(g_total_hwnd, wide(totalText).c_str());
}
static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: { g_ui_font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI"); g_ui_bold_font = CreateFontW(-16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI"); g_pin_font = CreateFontW(-18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe MDL2 Assets"); g_status_hwnd = CreateWindowW(L"STATIC", L"正在启动", WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS, 16, 13, 218, 22, hwnd, nullptr, nullptr, nullptr); g_total_hwnd = CreateWindowW(L"STATIC", L"正在计算今日数据", WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS, 16, 38, 218, 22, hwnd, nullptr, nullptr, nullptr); HWND statsButton = CreateWindowW(L"BUTTON", L"查看统计", WS_CHILD | WS_VISIBLE, 16, 68, 165, 34, hwnd, (HMENU)100, nullptr, nullptr); HWND pinButton = CreateWindowW(L"BUTTON", L"\xE718", WS_CHILD | WS_VISIBLE | BS_PUSHLIKE | BS_AUTOCHECKBOX, 188, 68, 46, 34, hwnd, (HMENU)102, nullptr, nullptr); SendMessageW(g_status_hwnd, WM_SETFONT, (WPARAM)g_ui_bold_font, TRUE); SendMessageW(g_total_hwnd, WM_SETFONT, (WPARAM)g_ui_font, TRUE); SendMessageW(statsButton, WM_SETFONT, (WPARAM)g_ui_font, TRUE); SendMessageW(pinButton, WM_SETFONT, (WPARAM)g_pin_font, TRUE); SetTimer(hwnd, 1, 1000, nullptr); WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION); show_tray(true); return 0; }
    case WM_TIMER: tracking_tick(); update_native_status(); return 0;
    case WM_COMMAND: if (LOWORD(wp) == 100) open_page(L"#stats"); else if (LOWORD(wp) == 102) { g_topmost = SendMessageW((HWND)lp, BM_GETCHECK, 0, 0) == BST_CHECKED; SetWindowPos(hwnd, g_topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); } return 0;
    case WM_WTSSESSION_CHANGE: if (wp == WTS_SESSION_LOCK) set_locked(true); else if (wp == WTS_SESSION_UNLOCK) set_locked(false); return 0;
    case WM_POWERBROADCAST: if (wp == PBT_APMSUSPEND) { std::lock_guard<std::mutex> lock(g_state_mutex); close_current_locked(std::time(nullptr)); } return TRUE;
    case WM_CLOSE: ShowWindow(hwnd, SW_HIDE); return 0;
    case WM_TRAY: if (lp == WM_LBUTTONDBLCLK) { ShowWindow(hwnd, SW_SHOW); SetForegroundWindow(hwnd); } else if (lp == WM_RBUTTONUP) { POINT p; GetCursorPos(&p); HMENU menu = CreatePopupMenu(); AppendMenuW(menu, MF_STRING, 200, L"显示"); AppendMenuW(menu, MF_STRING, 201, L"统计"); AppendMenuW(menu, MF_SEPARATOR, 0, nullptr); AppendMenuW(menu, MF_STRING, 203, L"暂停 15 分钟"); AppendMenuW(menu, MF_STRING, 204, L"恢复记录"); AppendMenuW(menu, MF_SEPARATOR, 0, nullptr); AppendMenuW(menu, MF_STRING, 202, L"退出"); SetForegroundWindow(hwnd); int id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd, nullptr); DestroyMenu(menu); if (id == 200) ShowWindow(hwnd, SW_SHOW); else if (id == 201) open_page(L"#stats"); else if (id == 203) set_pause(15); else if (id == 204) set_pause(0); else if (id == 202) DestroyWindow(hwnd); } return 0;
    case WM_DESTROY: { std::lock_guard<std::mutex> lock(g_state_mutex); close_current_locked(std::time(nullptr)); } KillTimer(hwnd, 1); WTSUnRegisterSessionNotification(hwnd); show_tray(false); if (g_ui_font) DeleteObject(g_ui_font); if (g_ui_bold_font) DeleteObject(g_ui_bold_font); if (g_pin_font) DeleteObject(g_pin_font); if (g_db) sqlite3_close(g_db); PostQuitMessage(0); return 0;
    } return DefWindowProcW(hwnd, msg, wp, lp);
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR cmd, int show) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"TimeTrackerLite.SingleInstance"); if (GetLastError() == ERROR_ALREADY_EXISTS) { HWND existing = nullptr; for (int i = 0; i < 20 && !existing; ++i) { existing = FindWindowW(L"TimeTrackerLiteWindow", nullptr); if (!existing) Sleep(50); } if (existing) { ShowWindow(existing, SW_RESTORE); ShowWindow(existing, SW_SHOW); SetForegroundWindow(existing); } CloseHandle(mutex); return 0; } CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); CoCreateInstance(CLSID_MiniCUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_MiniUIAutomation, (void**)&g_uia); wchar_t path[32768]{}; GetModuleFileNameW(nullptr, path, ARRAYSIZE(path)); g_exe_path = path; g_base_dir = path; g_base_dir.resize(g_base_dir.find_last_of(L"\\/") + 1); init_db(); std::thread(server_loop).detach(); g_icon = LoadIconW(instance, MAKEINTRESOURCEW(1)); WNDCLASSW wc{}; wc.lpfnWndProc = wnd_proc; wc.hInstance = instance; wc.hIcon = g_icon; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); wc.lpszClassName = L"TimeTrackerLiteWindow"; RegisterClassW(&wc); g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"时间统计", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, 260, 146, nullptr, nullptr, instance, nullptr); bool minimized = wcsstr(cmd, L"--minimized") != nullptr; ShowWindow(g_hwnd, minimized ? SW_HIDE : show); UpdateWindow(g_hwnd); MSG message{}; while (GetMessageW(&message, nullptr, 0, 0)) { TranslateMessage(&message); DispatchMessageW(&message); } if (g_uia) g_uia->Release(); CoUninitialize(); ReleaseMutex(mutex); CloseHandle(mutex); return 0;
}
