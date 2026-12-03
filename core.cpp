// core.cpp - processes, HTTP, files, settings, jobs.
#include "core.h"

#include <iphlpapi.h>

#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <iterator>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>


namespace fs = std::filesystem;

namespace kopac {

Settings g_set;
Job g_job;

namespace {

bool ValidUtf8(const std::string& s) {
    int need = 0;
    for (unsigned char ch : s) {
        if (need == 0) {
            if (ch < 0x80) continue;
            if ((ch & 0xE0) == 0xC0) need = 1;
            else if ((ch & 0xF0) == 0xE0) need = 2;
            else if ((ch & 0xF8) == 0xF0) need = 3;
            else return false;
        } else {
            if ((ch & 0xC0) != 0x80) return false;
            need--;
        }
    }
    return need == 0;
}

std::wstring QuoteArg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            slashes++;
        } else if (ch == L'"') {
            out.append(slashes * 2 + 1, L'\\');
            out.push_back(L'"');
            slashes = 0;
        } else {
            out.append(slashes, L'\\');
            slashes = 0;
            out.push_back(ch);
        }
    }
    out.append(slashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

std::wstring EnvironmentBlock(const std::vector<std::pair<std::wstring, std::wstring>>& extra) {
    std::vector<std::pair<std::wstring, std::wstring>> vars;
    LPWCH block = GetEnvironmentStringsW();
    if (block) {
        for (LPWCH p = block; *p;) {
            std::wstring entry(p);
            p += entry.size() + 1;
            size_t eq = entry.find(L'=');
            if (eq != std::wstring::npos && eq > 0) vars.emplace_back(entry.substr(0, eq), entry.substr(eq + 1));
        }
        FreeEnvironmentStringsW(block);
    }
    for (const auto& [key, value] : extra) {
        bool found = false;
        for (auto& [k, v] : vars) {
            if (Lower(k) == Lower(key)) {
                v = value;
                found = true;
                break;
            }
        }
        if (!found) vars.emplace_back(key, value);
    }
    std::wstring out;
    for (const auto& [k, v] : vars) {
        out += k + L"=" + v;
        out.push_back(L'\0');
    }
    out.push_back(L'\0');
    return out;
}

}  // namespace

std::wstring Widen(const std::string& s) {
    if (s.empty()) return L"";
    UINT cp = ValidUtf8(s) ? CP_UTF8 : CP_ACP;
    int n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring out(n, 0);
    MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), out.data(), n);
    return out;
}

std::string Narrow(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return L"";
    size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::wstring Lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) { return (wchar_t)towlower(ch); });
    return s;
}

bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix) {
    if (suffix.size() > s.size()) return false;
    return Lower(s.substr(s.size() - suffix.size())) == Lower(suffix);
}

std::wstring Join(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    wchar_t last = a.back();
    if (last == L'\\' || last == L'/') return a + b;
    return a + L"\\" + b;
}

std::wstring Parent(const std::wstring& path) {
    fs::path p(path);
    return p.parent_path().wstring();
}

std::wstring Name(const std::wstring& path) {
    fs::path p(path);
    return p.filename().wstring();
}

std::wstring HumanBytes(unsigned long long bytes) {
    const wchar_t* units[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    double v = (double)bytes;
    int u = 0;
    while (v >= 1000.0 && u < 4) {
        v /= 1000.0;
        u++;
    }
    wchar_t buf[64];
    if (u == 0) swprintf(buf, 64, L"%.0f %s", v, units[u]);
    else swprintf(buf, 64, L"%.1f %s", v, units[u]);
    return buf;
}

std::wstring HumanAgo(long long seconds) {
    if (seconds < 60) return L"just now";
    wchar_t buf[64];
    if (seconds < 3600) swprintf(buf, 64, L"%lld min ago", seconds / 60);
    else if (seconds < 86400) swprintf(buf, 64, L"%lld h ago", seconds / 3600);
    else swprintf(buf, 64, L"%lld d ago", seconds / 86400);
    return buf;
}

bool DirExists(const std::wstring& path) {
    std::error_code ec;
    return fs::is_directory(fs::path(path), ec);
}

bool FileExists(const std::wstring& path) {
    std::error_code ec;
    return fs::is_regular_file(fs::path(path), ec);
}

bool EnsureDir(const std::wstring& path) {
    std::error_code ec;
    fs::create_directories(fs::path(path), ec);
    return DirExists(path);
}

std::wstring ExeDir() {
    wchar_t buf[MAX_PATH * 2] = {0};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    if (!n) return L".";
    return Parent(std::wstring(buf, n));
}

std::wstring AppDataDir() {
    // The checks point this at a scratch folder, the same way KOPAC_AUTH_DIR points the
    // account store at one, so a test run never edits the settings of the person running it.
    wchar_t forced[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"KOPAC_DATA_DIR", forced, MAX_PATH) > 0 && forced[0])
        return forced;
    wchar_t buf[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, buf)))
        return Join(buf, L"KOPAC colibry");
    return Join(ExeDir(), L"data");
}

std::wstring ReadTextFile(const std::wstring& path) {
    std::ifstream f(fs::path(path), std::ios::binary);
    if (!f) return L"";
    std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    // Another editor (Notepad, a PowerShell here-string) can put a UTF-8 byte order mark in
    // front of the first line. Every text file this app reads is its own format, and a mark
    // would turn "kopac-subagents 1" into a header it does not recognise, so it never reaches
    // the caller.
    if (data.size() >= 3 && (unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB &&
        (unsigned char)data[2] == 0xBF)
        data.erase(0, 3);
    return Widen(data);
}

bool WriteTextFile(const std::wstring& path, const std::wstring& text) {
    EnsureDir(Parent(path));
    std::ofstream f(fs::path(path), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    std::string data = Narrow(text);
    f.write(data.data(), (std::streamsize)data.size());
    return (bool)f;
}

unsigned long long DirSize(const std::wstring& path, std::atomic<bool>* cancel) {
    unsigned long long total = 0;
    std::error_code ec;
    if (!DirExists(path)) return 0;
    for (fs::recursive_directory_iterator it(fs::path(path), fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) break;
        if (cancel && cancel->load()) break;
        std::error_code fec;
        if (it->is_regular_file(fec)) total += (unsigned long long)it->file_size(fec);
    }
    return total;
}

unsigned long long DiskFree(const std::wstring& path) {
    ULARGE_INTEGER freeBytes{}, totalBytes{}, avail{};
    if (!GetDiskFreeSpaceExW(path.c_str(), &avail, &totalBytes, &freeBytes)) return 0;
    return freeBytes.QuadPart;
}

unsigned long long DiskTotal(const std::wstring& path) {
    ULARGE_INTEGER freeBytes{}, totalBytes{}, avail{};
    if (!GetDiskFreeSpaceExW(path.c_str(), &avail, &totalBytes, &freeBytes)) return 0;
    return totalBytes.QuadPart;
}


// The listener table knows which process owns a port, which is what makes "the port is
// taken" actionable instead of mysterious.
std::wstring ListeningProcess(int port) {
    if (port <= 0 || port > 65535) return L"";
    // AF_INET without pulling winsock.h into a file whose first include is windows.h
    constexpr DWORD kIPv4 = 2;
    DWORD size = 0;
    if (GetExtendedTcpTable(nullptr, &size, FALSE, kIPv4, TCP_TABLE_OWNER_PID_LISTENER, 0) !=
        ERROR_INSUFFICIENT_BUFFER)
        return L"";
    std::vector<unsigned char> buffer(size);
    if (GetExtendedTcpTable(buffer.data(), &size, FALSE, kIPv4, TCP_TABLE_OWNER_PID_LISTENER, 0) !=
        NO_ERROR)
        return L"";
    const auto* table = (const MIB_TCPTABLE_OWNER_PID*)buffer.data();
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        const MIB_TCPROW_OWNER_PID& row = table->table[i];
        // dwLocalPort is the port in network order in its low two bytes
        const int local = (int)(((row.dwLocalPort & 0xFF) << 8) | ((row.dwLocalPort >> 8) & 0xFF));
        if (local != port) continue;
        std::wstring name;
        if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, row.dwOwningPid)) {
            wchar_t path[MAX_PATH] = L"";
            DWORD length = MAX_PATH;
            if (QueryFullProcessImageNameW(process, 0, path, &length)) name = Name(path);
            CloseHandle(process);
        }
        if (name.empty()) name = L"another process";
        return name + L" (pid " + std::to_wstring((unsigned long long)row.dwOwningPid) + L")";
    }
    return L"";
}

std::wstring FilterLog(const std::wstring& text, const std::wstring& needle) {
    const std::wstring want = Lower(Trim(needle));
    if (want.empty()) return text;
    std::wstring out;
    int shown = 0;
    size_t at = 0;
    while (at <= text.size()) {
        const size_t newline = text.find(L'\n', at);
        const std::wstring line =
            text.substr(at, newline == std::wstring::npos ? std::wstring::npos : newline - at);
        if (Lower(line).find(want) != std::wstring::npos) {
            out += line + L'\n';
            ++shown;
        }
        if (newline == std::wstring::npos) break;
        at = newline + 1;
    }
    if (shown == 0) return L"no line matches \"" + Trim(needle) + L"\"";
    return out;
}

bool SetClipboardText(HWND owner, const std::wstring& text) {
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) return false;
    void* target = GlobalLock(memory);
    if (!target) {
        GlobalFree(memory);
        return false;
    }
    memcpy(target, text.c_str(), bytes);
    GlobalUnlock(memory);
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (!OpenClipboard(owner)) {
            Sleep(30);   // another window holds it for a moment
            continue;
        }
        EmptyClipboard();
        const bool ok = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
        CloseClipboard();
        if (ok) return true;   // the clipboard owns the memory now
        break;
    }
    GlobalFree(memory);
    return false;
}

bool DeleteTree(const std::wstring& path, const std::function<void(float, const std::wstring&)>& progress,
                std::atomic<bool>* cancel, std::wstring* error) {
    std::error_code ec;
    if (!DirExists(path)) {
        if (error) *error = L"folder not found";
        return false;
    }
    unsigned long long total = DirSize(path, cancel);
    if (total == 0) total = 1;
    unsigned long long done = 0;
    std::vector<fs::path> files, dirs;
    for (fs::recursive_directory_iterator it(fs::path(path), fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) break;
        if (cancel && cancel->load()) {
            if (error) *error = L"cancelled";
            return false;
        }
        if (it->is_directory(ec)) dirs.push_back(it->path());
        else files.push_back(it->path());
    }
    for (const auto& f : files) {
        if (cancel && cancel->load()) {
            if (error) *error = L"cancelled";
            return false;
        }
        std::error_code fec;
        auto sz = (unsigned long long)fs::file_size(f, fec);
        fs::remove(f, fec);
        if (fec) {
            if (error) *error = f.wstring() + L": " + Widen(fec.message());
            return false;
        }
        done += sz;
        if (progress) progress(std::min(1.f, (float)done / total), Name(f.wstring()));
    }
    for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) {
        std::error_code dec;
        fs::remove(*it, dec);
    }
    std::error_code dec;
    fs::remove(fs::path(path), dec);
    if (dec) {
        if (error) *error = Widen(dec.message());
        return false;
    }
    if (progress) progress(1.f, Name(path));
    return true;
}

bool CopyTree(const std::wstring& from, const std::wstring& to, const std::function<void(float, const std::wstring&)>& progress,
              std::atomic<bool>* cancel, std::wstring* error) {
    std::error_code ec;
    unsigned long long total = DirSize(from, cancel);
    if (total == 0) total = 1;
    unsigned long long done = 0;
    for (fs::recursive_directory_iterator it(fs::path(from), fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) break;
        if (cancel && cancel->load()) {
            if (error) *error = L"cancelled";
            return false;
        }
        fs::path rel = fs::relative(it->path(), fs::path(from), ec);
        fs::path dst = fs::path(to) / rel;
        if (it->is_directory(ec)) {
            std::error_code mec;
            fs::create_directories(dst, mec);
            continue;
        }
        std::error_code mec;
        fs::create_directories(dst.parent_path(), mec);
        std::ifstream in(it->path(), std::ios::binary);
        std::ofstream out(dst, std::ios::binary | std::ios::trunc);
        if (!in || !out) {
            if (error) *error = L"cannot copy " + it->path().wstring();
            return false;
        }
        std::vector<char> buf(1 << 20);
        while (in) {
            in.read(buf.data(), (std::streamsize)buf.size());
            std::streamsize got = in.gcount();
            if (got <= 0) break;
            out.write(buf.data(), got);
            done += (unsigned long long)got;
            if (progress) progress(std::min(1.f, (float)done / total), Name(it->path().wstring()));
            if (cancel && cancel->load()) {
                if (error) *error = L"cancelled";
                return false;
            }
        }
    }
    if (progress) progress(1.f, Name(from));
    return true;
}

bool MoveTree(const std::wstring& from, const std::wstring& to, const std::function<void(float, const std::wstring&)>& progress,
              std::atomic<bool>* cancel, std::wstring* error) {
    if (!DirExists(from)) {
        if (error) *error = L"folder not found";
        return false;
    }
    if (DirExists(to)) {
        if (error) *error = L"a folder with that name already exists";
        return false;
    }
    std::error_code ec;
    EnsureDir(Parent(to));
    fs::rename(fs::path(from), fs::path(to), ec);
    if (!ec) {
        if (progress) progress(1.f, Name(to));
        return true;
    }
    // another volume: copy with progress, then drop the source
    if (!CopyTree(from, to, progress, cancel, error)) return false;
    std::wstring cleanup;
    if (!DeleteTree(from, nullptr, nullptr, &cleanup)) {
        if (error) *error = L"copied, but the old copy stays: " + cleanup;
    }
    return true;
}

bool PickFolder(HWND owner, std::wstring& out, const wchar_t* title) {
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return false;
    wchar_t path[MAX_PATH] = {0};
    bool ok = SHGetPathFromIDListW(pidl, path) != FALSE;
    CoTaskMemFree(pidl);
    if (ok) out = path;
    return ok;
}

bool PickFile(HWND owner, std::wstring& out, const wchar_t* title, bool save,
              const wchar_t* filter) {
    wchar_t path[MAX_PATH] = {0};
    if (!out.empty()) wcsncpy_s(path, out.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{sizeof(OPENFILENAMEW)};
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = title;
    ofn.lpstrDefExt = L"ini";
    ofn.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR |
                (save ? OFN_OVERWRITEPROMPT
                      : (OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST));
    const BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
    if (!ok) return false;
    out = path;
    return true;
}

bool LooksLikeSettings(const std::wstring& text) {
    // Keys Settings::Save writes. One is enough: a text file picked by mistake has none.
    static const wchar_t* const keys[] = {L"python=", L"colibri=", L"port=", L"root="};
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find(L'\n', at);
        if (end == std::wstring::npos) end = text.size();
        const std::wstring line = Lower(Trim(text.substr(at, end - at)));
        for (const wchar_t* key : keys)
            if (line.rfind(key, 0) == 0) return true;
        at = end + 1;
    }
    return false;
}

int ResetAppData(const std::wstring& folder, std::wstring* failed) {
    // What this PC keeps about the console, as opposed to the models: the settings, the
    // remembered accounts so the next launch can offer them back, the kept session and
    // the account store. The engine log is left alone - it is evidence, not state.
    static const wchar_t* const names[] = {L"settings.ini", L"remembered.txt", L"session.dat", L"accounts.txt"};
    int removed = 0;
    for (const wchar_t* name : names) {
        const std::wstring path = Join(folder, name);
        if (!FileExists(path)) continue;
        if (DeleteFileW(path.c_str())) {
            ++removed;
            continue;
        }
        if (failed) *failed += (failed->empty() ? L"" : L", ") + std::wstring(name);
    }
    return removed;
}

void RevealInExplorer(const std::wstring& path) {
    if (!DirExists(path) && !FileExists(path)) return;
    std::wstring args = L"/select,\"" + path + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

void ShowError(HWND owner, const std::wstring& title, const std::wstring& text) {
    MessageBoxW(owner, text.c_str(), title.c_str(), MB_ICONERROR | MB_OK);
}

// ---------------------------------------------------------------- settings
std::wstring FindColibriRoot() {
    std::wstring dir = ExeDir();
    for (int i = 0; i < 6; ++i) {
        std::wstring candidate = Join(dir, L"colibri-main");
        if (FileExists(Join(candidate, L"c\\coli"))) return candidate;
        candidate = dir;
        if (FileExists(Join(candidate, L"c\\coli"))) return candidate;
        std::wstring up = Parent(dir);
        if (up == dir) break;
        dir = up;
    }
    wchar_t profile[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, 0, profile))) {
        std::wstring candidate = Join(profile, L"colibri");
        if (FileExists(Join(candidate, L"c\\coli"))) return candidate;
    }
    return L"";
}

std::wstring Settings::ColiPath() const {
    std::wstring root = colibriRoot.empty() ? FindColibriRoot() : colibriRoot;
    if (root.empty()) return L"";
    std::wstring direct = Join(root, L"c\\coli");
    if (FileExists(direct)) return direct;
    std::wstring flat = Join(root, L"coli");
    if (FileExists(flat)) return flat;
    return direct;
}

std::wstring Settings::PrimaryRoot() const {
    if (!roots.empty()) return roots.front();
    wchar_t profile[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, 0, profile)))
        return Join(profile, L"colibri-models");
    return L"C:\\colibri-models";
}

std::wstring Settings::DownloadDir() const {
    return Trim(downloadDir).empty() ? PrimaryRoot() : downloadDir;
}

bool RectOnScreen(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return false;
    // The strip the caption lives in, not the middle of the window: a window whose body
    // overlaps a monitor but whose title bar sits off the desktop cannot be moved or
    // closed with the mouse. That is exactly what a saved placement looks like after the
    // monitor it was on has been unplugged.
    RECT probe{x, y, x + (w < 240 ? w : 240), y + (h < 30 ? h : 30)};
    return MonitorFromRect(&probe, MONITOR_DEFAULTTONULL) != nullptr;
}

bool FitToWorkArea(const RECT& work, int& x, int& y, int& w, int& h) {
    const int areaW = work.right - work.left, areaH = work.bottom - work.top;
    if (areaW <= 0 || areaH <= 0) return false;   // no usable work area: leave the rect as it is
    const int wasX = x, wasY = y, wasW = w, wasH = h;
    if (w > areaW) w = areaW;
    if (h > areaH) h = areaH;
    if (x + w > work.right) x = work.right - w;
    if (y + h > work.bottom) y = work.bottom - h;
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    return x != wasX || y != wasY || w != wasW || h != wasH;
}

bool DarkThemeFrom(bool haveValue, DWORD appsUseLightTheme) {
    return haveValue ? appsUseLightTheme == 0 : true;
}

bool SystemPrefersDarkTheme() {
    DWORD value = 0, size = sizeof(value), type = 0;
    bool have = false;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                      KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        if (RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type, (BYTE*)&value, &size) ==
                ERROR_SUCCESS &&
            type == REG_DWORD)
            have = true;
        RegCloseKey(key);
    }
    return DarkThemeFrom(have, value);
}

void Settings::Load(const std::wstring& given) {
    std::wstring path = given.empty() ? Join(AppDataDir(), L"settings.ini") : given;
    std::wstring text = ReadTextFile(path);
    roots.clear();
    if (!text.empty()) {
        size_t pos = 0;
        while (pos < text.size()) {
            size_t end = text.find(L'\n', pos);
            if (end == std::wstring::npos) end = text.size();
            std::wstring line = Trim(text.substr(pos, end - pos));
            pos = end + 1;
            size_t eq = line.find(L'=');
            if (eq == std::wstring::npos) continue;
            std::wstring key = Lower(Trim(line.substr(0, eq)));
            std::wstring value = Trim(line.substr(eq + 1));
            if (key == L"python") python = value;
            else if (key == L"colibri") colibriRoot = value;
            else if (key == L"port") port = _wtoi(value.c_str());
            else if (key == L"servepid") servePid = _wtoi(value.c_str());
            else if (key == L"lastmodel") lastModel = value;
            else if (key == L"agentfolder") agentFolder = value;
            else if (key == L"agentkey") agentKey = value;
            else if (key == L"download") downloadDir = value;
            else if (key == L"gpu") useGpu = value != L"0";
            else if (key == L"idlelock") idleLock = value != L"0";
            else if (key == L"winx") winX = _wtoi(value.c_str());
            else if (key == L"winy") winY = _wtoi(value.c_str());
            else if (key == L"winw") winW = _wtoi(value.c_str());
            else if (key == L"winh") winH = _wtoi(value.c_str());
            else if (key == L"maximized") maximized = value != L"0";
            else if (key == L"page") page = _wtoi(value.c_str());
            else if (key == L"update_url") updateUrl = value;
            else if (key.rfind(L"serve.", 0) == 0 && value.size()) serve[key.substr(6)] = value;
            else if (key == L"root" && !value.empty()) roots.push_back(value);
        }
    }
    if (winW < 400 || winH < 300 || !RectOnScreen(winX, winY, winW, winH)) {
        winX = winY = -1;   // forget a placement that no longer lands on a monitor
        winW = winH = 0;
        maximized = false;
    }
    if (page < 0) page = 0;
    if (colibriRoot.empty()) colibriRoot = FindColibriRoot();
    if (python.empty()) python = L"python";
    if (port < 1 || port > 65535) port = 8000;
    if (roots.empty()) roots.push_back(PrimaryRoot());
    if (agentFolder.empty()) {
        wchar_t profile[MAX_PATH] = {0};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, 0, profile))) agentFolder = profile;
    }
}

std::wstring Settings::ServeFlags(const std::wstring& modelName) const {
    const auto found = serve.find(Lower(modelName));
    return found == serve.end() ? std::wstring() : found->second;
}

void Settings::RememberServe(const std::wstring& modelName, bool gpu, int port) {
    if (Trim(modelName).empty()) return;
    serve[Lower(modelName)] = std::wstring(L"gpu=") + (gpu ? L"1" : L"0") + L";port=" + std::to_wstring(port);
}

void Settings::Save(const std::wstring& given) const {
    std::wstring path = given.empty() ? Join(AppDataDir(), L"settings.ini") : given;
    std::wstring text;
    text += L"python=" + python + L"\n";
    text += L"colibri=" + colibriRoot + L"\n";
    wchar_t num[32];
    swprintf(num, 32, L"%d", port);
    text += L"port=" + std::wstring(num) + L"\n";
    swprintf(num, 32, L"%d", servePid);
    text += L"servepid=" + std::wstring(num) + L"\n";
    text += L"lastmodel=" + lastModel + L"\n";
    text += L"agentfolder=" + agentFolder + L"\n";
    text += L"agentkey=" + agentKey + L"\n";
    text += L"download=" + downloadDir + L"\n";
    text += std::wstring(L"gpu=") + (useGpu ? L"1" : L"0") + L"\n";
    text += std::wstring(L"idlelock=") + (idleLock ? L"1" : L"0") + L"\n";
    text += L"winx=" + std::to_wstring(winX) + L"\n";
    text += L"winy=" + std::to_wstring(winY) + L"\n";
    text += L"winw=" + std::to_wstring(winW) + L"\n";
    text += L"winh=" + std::to_wstring(winH) + L"\n";
    text += std::wstring(L"maximized=") + (maximized ? L"1" : L"0") + L"\n";
    text += L"page=" + std::to_wstring(page) + L"\n";
    text += L"update_url=" + updateUrl + L"\n";
    for (const auto& r : roots) text += L"root=" + r + L"\n";
    for (const auto& [model, flags] : serve) text += L"serve." + model + L"=" + flags + L"\n";
    WriteTextFile(path, text);
}

// ---------------------------------------------------------------- processes
ProcResult RunProcess(const std::wstring& exe, const std::vector<std::wstring>& args, const std::wstring& cwd,
                      DWORD timeoutMs, std::atomic<bool>* cancel,
                      const std::vector<std::pair<std::wstring, std::wstring>>& env) {
    ProcResult result;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE readEnd = nullptr, writeEnd = nullptr;
    if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) {
        result.error = L"CreatePipe failed";
        return result;
    }
    SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);

    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = writeEnd;
    si.hStdError = writeEnd;
    si.hStdInput = nul != INVALID_HANDLE_VALUE ? nul : GetStdHandle(STD_INPUT_HANDLE);

    std::wstring cmdline = QuoteArg(exe);
    for (const auto& a : args) cmdline += L" " + QuoteArg(a);
    std::vector<wchar_t> mutableCmd(cmdline.begin(), cmdline.end());
    mutableCmd.push_back(L'\0');

    std::wstring envBlock;
    LPVOID envPtr = nullptr;
    DWORD flags = CREATE_NO_WINDOW;
    if (!env.empty()) {
        envBlock = EnvironmentBlock(env);
        envPtr = (LPVOID)envBlock.data();
        flags |= CREATE_UNICODE_ENVIRONMENT;
    }

    PROCESS_INFORMATION pi{};
    // no lpApplicationName: the command line's first token is searched on PATH too
    BOOL ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE, flags, envPtr,
                             cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    CloseHandle(writeEnd);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        result.error = L"cannot start " + exe + L" (error " + std::to_wstring(GetLastError()) + L")";
        CloseHandle(readEnd);
        return result;
    }
    result.started = true;
    result.pid = pi.dwProcessId;
    CloseHandle(pi.hThread);

    std::string out;
    unsigned long long startTick = GetTickCount64();
    bool timedOut = false;
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(readEnd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            char buf[16384];
            DWORD got = 0;
            DWORD want = avail < sizeof(buf) ? avail : (DWORD)sizeof(buf);
            if (ReadFile(readEnd, buf, want, &got, nullptr) && got > 0) {
                out.append(buf, got);
                continue;
            }
        }
        DWORD waited = WaitForSingleObject(pi.hProcess, 40);
        if (waited == WAIT_OBJECT_0) break;
        if (cancel && cancel->load()) {
            TerminateProcess(pi.hProcess, 2);
            WaitForSingleObject(pi.hProcess, 3000);
            break;
        }
        if (timeoutMs && GetTickCount64() - startTick > timeoutMs) {
            timedOut = true;
            TerminateProcess(pi.hProcess, 3);
            WaitForSingleObject(pi.hProcess, 3000);
            break;
        }
    }
    for (;;) {
        char buf[16384];
        DWORD got = 0;
        if (!ReadFile(readEnd, buf, sizeof(buf), &got, nullptr) || got == 0) break;
        out.append(buf, got);
    }
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    result.code = (int)code;
    result.out = out;
    if (timedOut && result.error.empty()) result.error = L"timed out";
    CloseHandle(pi.hProcess);
    CloseHandle(readEnd);
    return result;
}

ProcResult RunColi(const std::vector<std::wstring>& args, DWORD timeoutMs, std::atomic<bool>* cancel,
                   const std::vector<std::pair<std::wstring, std::wstring>>& env) {
    std::wstring coli = g_set.ColiPath();
    if (coli.empty() || !FileExists(coli)) {
        ProcResult r;
        r.error = L"colibri not found: set the colibri folder in Settings";
        return r;
    }
    std::vector<std::wstring> full;
    full.push_back(coli);
    for (const auto& a : args) full.push_back(a);
    auto extras = env;
    extras.emplace_back(L"PYTHONUTF8", L"1");
    extras.emplace_back(L"PYTHONIOENCODING", L"utf-8");
    std::wstring python = g_set.python.empty() ? L"python" : g_set.python;
    return RunProcess(python, full, Join(g_set.colibriRoot, L"c"), timeoutMs, cancel, extras);
}

bool StartProcess(const std::wstring& exe, const std::vector<std::wstring>& args, const std::wstring& cwd,
                  const std::wstring& logPath, DWORD* pid, const std::wstring& header) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    EnsureDir(Parent(logPath));
    // The log is the only record of what the engine said, so a start appends to it rather
    // than wiping it; one roll keeps a server left running for days from filling the disk.
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(logPath.c_str(), GetFileExInfoStandard, &info)) {
        const unsigned long long size = ((unsigned long long)info.nFileSizeHigh << 32) | info.nFileSizeLow;
        if (size >= 4ULL * 1024 * 1024)
            MoveFileExW(logPath.c_str(), (logPath + L".1").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    HANDLE log = CreateFileW(logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, &sa, OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    // after the roll, before the child: this run's output sits under its own line, never above
    if (log != INVALID_HANDLE_VALUE && !header.empty()) {
        const std::string bytes = Narrow(header + L"\r\n");
        DWORD written = 0;
        WriteFile(log, bytes.data(), (DWORD)bytes.size(), &written, nullptr);
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = log != INVALID_HANDLE_VALUE ? log : nullptr;
    si.hStdError = log != INVALID_HANDLE_VALUE ? log : nullptr;
    si.hStdInput = nullptr;

    std::wstring cmdline = QuoteArg(exe);
    for (const auto& a : args) cmdline += L" " + QuoteArg(a);
    std::vector<wchar_t> mutableCmd(cmdline.begin(), cmdline.end());
    mutableCmd.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, nullptr, cwd.empty() ? nullptr : cwd.c_str(),
                             &si, &pi);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (!ok) return false;
    if (pid) *pid = pi.dwProcessId;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool ProcessAlive(DWORD pid) {
    if (!pid) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    DWORD code = 0;
    bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}

namespace {
void KillSubtree(DWORD pid) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        std::vector<DWORD> kids;
        if (Process32FirstW(snap, &pe)) {
            do {
                if (pe.th32ParentProcessID == pid) kids.push_back(pe.th32ProcessID);
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        for (DWORD kid : kids) KillSubtree(kid);
    }
    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (h) {
        TerminateProcess(h, 0);
        CloseHandle(h);
    }
}
}  // namespace

void KillProcessTree(DWORD pid) {
    if (pid) KillSubtree(pid);
}

// ---------------------------------------------------------------- HTTP
HttpResult HttpGet(const std::wstring& host, int port, const std::wstring& path, int timeoutMs) {
    HttpResult out;
    HINTERNET session = WinHttpOpen(L"KOPAC-colibri-gui/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        out.error = L"WinHttpOpen failed";
        return out;
    }
    WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    HINTERNET conn = WinHttpConnect(session, host.c_str(), (INTERNET_PORT)port, 0);
    if (!conn) {
        out.error = L"cannot connect";
        WinHttpCloseHandle(session);
        return out;
    }
    HINTERNET req = WinHttpOpenRequest(conn, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!req) {
        out.error = L"cannot open request";
        WinHttpCloseHandle(conn);
        WinHttpCloseHandle(session);
        return out;
    }
    if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, len = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        out.status = (int)status;
        DWORD avail = 0;
        do {
            avail = 0;
            if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
            std::string chunk(avail, 0);
            DWORD read = 0;
            if (!WinHttpReadData(req, chunk.data(), avail, &read) || read == 0) break;
            chunk.resize(read);
            out.body += chunk;
        } while (avail > 0);
        if (out.body.size() > 4 * 1024 * 1024) out.body.resize(4 * 1024 * 1024);
    } else {
        out.error = L"no response (error " + std::to_wstring(GetLastError()) + L")";
    }
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return out;
}

HttpResult HttpPost(const std::wstring& host, int port, const std::wstring& path, const std::string& body,
                    int timeoutMs) {
    HttpResult out;
    HINTERNET session = WinHttpOpen(L"KOPAC-colibri-gui/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        out.error = L"WinHttpOpen failed";
        return out;
    }
    WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    HINTERNET conn = WinHttpConnect(session, host.c_str(), (INTERNET_PORT)port, 0);
    if (!conn) {
        out.error = L"cannot connect";
        WinHttpCloseHandle(session);
        return out;
    }
    HINTERNET req = WinHttpOpenRequest(conn, L"POST", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!req) {
        out.error = L"cannot open request";
        WinHttpCloseHandle(conn);
        WinHttpCloseHandle(session);
        return out;
    }
    static const wchar_t kHeaders[] = L"Content-Type: application/json; charset=utf-8";
    if (WinHttpSendRequest(req, kHeaders, (DWORD)-1L, (LPVOID)body.data(), (DWORD)body.size(), (DWORD)body.size(),
                           0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, len = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        out.status = (int)status;
        DWORD avail = 0;
        do {
            avail = 0;
            if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
            std::string chunk(avail, 0);
            DWORD read = 0;
            if (!WinHttpReadData(req, chunk.data(), avail, &read) || read == 0) break;
            chunk.resize(read);
            out.body += chunk;
        } while (avail > 0);
        if (out.body.size() > 4 * 1024 * 1024) out.body.resize(4 * 1024 * 1024);
    } else {
        out.error = L"no response (error " + std::to_wstring(GetLastError()) + L")";
    }
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return out;
}

// ---------------------------------------------------------------- jobs
void Job::Report(const std::wstring& msg, float value, bool unknown) {
    std::lock_guard<std::mutex> lock(mu);
    message = msg;
    progress = std::clamp(value, 0.f, 1.f);
    indeterminate = unknown;
    running = true;
}

void Job::Fail(const std::wstring& msg) {
    std::lock_guard<std::mutex> lock(mu);
    message = msg;
    running = false;
    ok = false;
}

void Job::Done(const std::wstring& msg) {
    std::lock_guard<std::mutex> lock(mu);
    message = msg;
    progress = 1.f;
    running = false;
    indeterminate = false;
    ok = true;
}

bool JobRunning() {
    std::lock_guard<std::mutex> lock(g_job.mu);
    return g_job.running;
}

bool StartJob(HWND notify, UINT msg, const std::wstring& title, std::function<void(Job&)> fn) {
    {
        std::lock_guard<std::mutex> lock(g_job.mu);
        if (g_job.running) return false;
        g_job.title = title;
        g_job.message.clear();
        g_job.progress = 0.f;
        g_job.indeterminate = true;
        g_job.running = true;
        g_job.ok = true;
        g_job.started = GetTickCount64();
        g_job.cancel = false;
    }
    std::thread([notify, msg, fn = std::move(fn)] {
        try {
            fn(g_job);
        } catch (const std::exception& e) {
            g_job.Fail(Widen(e.what()));
        } catch (...) {
            g_job.Fail(L"unexpected error");
        }
        {
            std::lock_guard<std::mutex> lock(g_job.mu);
            g_job.running = false;
            g_job.indeterminate = false;
        }
        if (notify) PostMessageW(notify, msg, 0, 0);
    }).detach();
    return true;
}

void RequestCancelJob() { g_job.cancel = true; }

void JobQueue::Push(const std::wstring& title, std::function<void(Job&)> run) {
    m_items.push_back(JobRequest{title, std::move(run)});
}

bool JobQueue::Pop(JobRequest& out) {
    if (m_items.empty()) return false;
    out = std::move(m_items.front());
    m_items.pop_front();
    return true;
}

std::wstring JobQueue::Summary() const {
    std::wstring text;
    for (const auto& item : m_items) {
        if (!text.empty()) text += L", ";
        text += item.title;
    }
    return text;
}

// ---------------------------------------------------------------- downloads
bool DownloadSet::Add(const std::wstring& id, const std::wstring& title, std::function<void(Job&)> run) {
    std::lock_guard<std::mutex> lock(m_mu);
    for (const auto& d : m_items)
        if (!d->finished && d->id == id) return false;
    auto d = std::make_shared<Download>();
    d->id = id;
    d->title = title;
    d->run = std::move(run);
    d->job.title = title;
    m_items.push_back(d);
    Pump();
    return true;
}

void DownloadSet::SetNotify(HWND hwnd, UINT msg) {
    std::lock_guard<std::mutex> lock(m_mu);
    m_notify = hwnd;
    m_msg = msg;
}

void DownloadSet::Pump() {
    for (const auto& d : m_items) {
        if (m_running >= kParallel) break;
        if (d->started || d->finished) continue;
        Start(d);
    }
}

void DownloadSet::Start(std::shared_ptr<Download> d) {
    d->started = true;
    ++m_running;
    {
        std::lock_guard<std::mutex> lock(d->job.mu);
        d->job.running = true;
        d->job.progress = 0.f;
        d->job.indeterminate = true;
        d->job.ok = true;
        d->job.started = GetTickCount64();
    }
    d->job.cancel = false;
    // The worker owns the set for as long as it runs, so a window that closes mid-download
    // leaves nobody to post to instead of a dangling set.
    auto self = shared_from_this();
    const HWND notify = m_notify;
    const UINT msg = m_msg;
    std::thread([self, d, notify, msg] {
        try {
            d->run(d->job);
        } catch (const std::exception& e) {
            d->job.Fail(Widen(e.what()));
        } catch (...) {
            d->job.Fail(L"unexpected error");
        }
        {
            std::lock_guard<std::mutex> lock(d->job.mu);
            d->job.running = false;
            d->job.indeterminate = false;
        }
        {
            std::lock_guard<std::mutex> lock(self->m_mu);
            d->finished = true;
            if (self->m_running > 0) --self->m_running;
            self->Pump();   // the freed slot goes to the next one waiting
        }
        if (notify) PostMessageW(notify, msg, 0, 0);
    }).detach();
}

std::vector<std::shared_ptr<Download>> DownloadSet::Items() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return std::vector<std::shared_ptr<Download>>(m_items.begin(), m_items.end());
}

bool DownloadSet::Has(const std::wstring& id) const {
    std::lock_guard<std::mutex> lock(m_mu);
    for (const auto& d : m_items)
        if (!d->finished && d->id == id) return true;
    return false;
}

size_t DownloadSet::Running() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_running;
}

size_t DownloadSet::Waiting() const {
    std::lock_guard<std::mutex> lock(m_mu);
    size_t waiting = 0;
    for (const auto& d : m_items)
        if (!d->finished && !d->started) ++waiting;
    return waiting;
}

bool DownloadSet::Any() const {
    std::lock_guard<std::mutex> lock(m_mu);
    for (const auto& d : m_items)
        if (!d->finished) return true;
    return false;
}

std::wstring DownloadSet::Summary() const {
    std::lock_guard<std::mutex> lock(m_mu);
    std::wstring text;
    for (const auto& d : m_items) {
        if (d->finished) continue;
        if (!text.empty()) text += L", ";
        text += d->title;
    }
    return text;
}

bool DownloadSet::Cancel(const std::wstring& id) {
    std::lock_guard<std::mutex> lock(m_mu);
    for (auto it = m_items.begin(); it != m_items.end(); ++it) {
        const auto& d = *it;
        if (d->id != id || d->finished) continue;
        if (!d->started) {
            // never began: there is nothing to stop, so it leaves the queue instead of
            // starting later and ignoring the click
            m_items.erase(it);
            return true;
        }
        d->job.cancel = true;
        return true;
    }
    return false;
}

void DownloadSet::CancelAll() {
    std::lock_guard<std::mutex> lock(m_mu);
    for (const auto& d : m_items)
        if (!d->finished) d->job.cancel = true;
}

std::vector<std::shared_ptr<Download>> DownloadSet::TakeFinished() {
    std::lock_guard<std::mutex> lock(m_mu);
    std::vector<std::shared_ptr<Download>> out;
    for (auto it = m_items.begin(); it != m_items.end();) {
        if ((*it)->finished) {
            out.push_back(*it);
            it = m_items.erase(it);
        } else {
            ++it;
        }
    }
    return out;
}

}  // namespace kopac
