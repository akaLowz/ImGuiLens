#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace util {

namespace fs = std::filesystem;

inline std::string to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), n, nullptr, nullptr);
    return out;
}

inline std::wstring to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
    return out;
}

inline fs::path path_from_utf8(const std::string& s) {
    return fs::path(to_wide(s));
}

inline std::wstring quote(const std::wstring& s) {
    return L"\"" + s + L"\"";
}

inline std::wstring quote_dir(const std::wstring& dir) {
    std::wstring s = dir;
    while (!s.empty() && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return L"\"" + s + L"\\\\\"";
}

inline bool file_exists(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

inline bool dir_exists(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

inline void ensure_dir(const fs::path& p) {
    std::error_code ec;
    fs::create_directories(p, ec);
}

inline fs::path app_data_dir() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    std::wstring base;
    if (n > 0 && n < (DWORD)(sizeof(buf) / sizeof(buf[0]))) base.assign(buf, n);
    else {
        n = GetEnvironmentVariableW(L"TEMP", buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
        if (n > 0 && n < (DWORD)(sizeof(buf) / sizeof(buf[0]))) base.assign(buf, n);
        else base = L".";
    }
    fs::path dir = fs::path(base) / L"ImGuiLens";
    std::error_code ec;
    if (!fs::exists(dir, ec)) {
        fs::path legacy = fs::path(base) / L"ImguiTester";
        if (fs::is_directory(legacy, ec)) {
            std::error_code rec;
            fs::rename(legacy, dir, rec);
            if (rec) return legacy;
        }
    }
    return dir;
}

inline std::string trim(std::string s) {
    size_t a = 0;
    while (a < s.size() && (unsigned char)s[a] <= ' ') a++;
    size_t b = s.size();
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

inline std::wstring trim_w(std::wstring s) {
    size_t a = 0;
    while (a < s.size() && (unsigned char)s[a] <= ' ') a++;
    size_t b = s.size();
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

inline std::string to_lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

inline bool contains(const std::string& s, const std::string& needle) {
    return s.find(needle) != std::string::npos;
}

inline std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        size_t nl = text.find('\n', start);
        std::string line = (nl == std::string::npos) ? text.substr(start) : text.substr(start, nl - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return lines;
}

inline std::string join(const std::vector<std::string>& parts, const std::string& sep) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += sep;
        out += parts[i];
    }
    return out;
}

inline std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

inline std::string escape_value(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': break;
            default: out += c; break;
        }
    }
    return out;
}

inline std::string unescape_value(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            if (n == 'n') out += '\n';
            else if (n == '\\') out += '\\';
            else { out += '\\'; out += n; }
        } else {
            out += s[i];
        }
    }
    return out;
}

inline std::map<std::string, std::string> parse_kv(const std::string& text) {
    std::map<std::string, std::string> out;
    for (const auto& line : split_lines(text)) {
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = to_lower(trim(line.substr(0, eq)));
        out[key] = unescape_value(line.substr(eq + 1));
    }
    return out;
}

inline std::optional<std::string> read_text(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

inline bool write_text(const fs::path& p, const std::string& text) {
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(text.data(), (std::streamsize)text.size());
    return (bool)f;
}

struct ProcessResult {
    bool started = false;
    bool cancelled = false;
    DWORD exit_code = 1;
    std::string output;
    std::wstring error;
};

struct CaseInsensitiveLess {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    }
};

inline std::wstring build_env_block(const std::map<std::wstring, std::wstring, CaseInsensitiveLess>& overrides,
                                    const std::vector<std::wstring>& remove = {}) {
    std::map<std::wstring, std::wstring, CaseInsensitiveLess> env;
    LPWCH block = GetEnvironmentStringsW();
    if (block) {
        for (const wchar_t* p = block; *p;) {
            std::wstring entry(p);
            p += entry.size() + 1;
            size_t eq = entry.find(L'=');
            if (eq != std::wstring::npos && eq > 0) env[entry.substr(0, eq)] = entry.substr(eq + 1);
        }
        FreeEnvironmentStringsW(block);
    }
    for (const auto& kv : overrides) env[kv.first] = kv.second;
    for (const auto& k : remove) env.erase(k);

    std::wstring out;
    for (const auto& kv : env) {
        out += kv.first;
        out += L'=';
        out += kv.second;
        out += L'\0';
    }
    out += L'\0';
    return out;
}

inline ProcessResult run_process(const std::wstring& cmdline,
                                 const std::wstring& cwd = L"",
                                 const std::map<std::wstring, std::wstring, CaseInsensitiveLess>& env_overrides = {},
                                 const std::vector<std::wstring>& env_remove = {},
                                 const std::atomic<bool>* cancel = nullptr,
                                 const std::atomic<bool>* cancel2 = nullptr) {
    ProcessResult r;
    auto is_cancelled = [&]() { return (cancel && cancel->load()) || (cancel2 && cancel2->load()); };

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        r.error = L"CreatePipe failed";
        return r;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = (nul != INVALID_HANDLE_VALUE) ? nul : nullptr;

    PROCESS_INFORMATION pi{};
    std::wstring mutable_cmd = cmdline;
    std::wstring env_block = build_env_block(env_overrides, env_remove);

    HANDLE job = CreateJobObjectW(nullptr, nullptr);

    DWORD flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | (job ? CREATE_SUSPENDED : 0);
    BOOL ok = CreateProcessW(nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE, flags, env_block.data(),
                             cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        r.error = L"CreateProcess failed (" + std::to_wstring(GetLastError()) + L") for: " + cmdline;
        CloseHandle(rd);
        if (job) CloseHandle(job);
        return r;
    }
    bool in_job = false;
    if (job) {
        in_job = AssignProcessToJobObject(job, pi.hProcess) != 0;
        ResumeThread(pi.hThread);
    }
    r.started = true;

    std::string raw;
    char buffer[4096];
    bool done = false;
    while (!done) {
        DWORD avail = 0;
        if (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD got = 0;
            if (ReadFile(rd, buffer, sizeof(buffer), &got, nullptr) && got > 0) {
                raw.append(buffer, got);
                continue;
            }
        }
        if (WaitForSingleObject(pi.hProcess, 15) == WAIT_OBJECT_0) {
            done = true;
            continue;
        }
        if (is_cancelled()) {
            if (in_job) TerminateJobObject(job, 1);
            else TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 1000);
            r.cancelled = true;
            done = true;
        }
    }
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) break;
        DWORD got = 0;
        if (!ReadFile(rd, buffer, sizeof(buffer), &got, nullptr) || got == 0) break;
        raw.append(buffer, got);
    }

    GetExitCodeProcess(pi.hProcess, &r.exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);
    if (job) CloseHandle(job);

    r.output = to_utf8([](const std::string& raw) {
        if (raw.empty()) return std::wstring();
        int n = MultiByteToWideChar(CP_OEMCP, 0, raw.data(), (int)raw.size(), nullptr, 0);
        std::wstring w((size_t)n, L'\0');
        MultiByteToWideChar(CP_OEMCP, 0, raw.data(), (int)raw.size(), w.data(), n);
        return w;
    }(raw));
    return r;
}

inline std::optional<std::wstring> pick_open_file(HWND owner, const wchar_t* title,
                                                  const COMDLG_FILTERSPEC* specs = nullptr, UINT spec_count = 0) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg))))
        return std::nullopt;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    if (title) dlg->SetTitle(title);
    if (specs && spec_count) dlg->SetFileTypes(spec_count, specs);
    std::optional<std::wstring> out;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
                out = p;
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return out;
}

inline std::optional<std::wstring> pick_folder(HWND owner, const wchar_t* title) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg))))
        return std::nullopt;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    if (title) dlg->SetTitle(title);
    std::optional<std::wstring> out;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
                out = p;
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return out;
}

inline std::optional<std::wstring> pick_save_file(HWND owner, const wchar_t* title, const wchar_t* default_ext,
                                                  const COMDLG_FILTERSPEC* specs = nullptr, UINT spec_count = 0,
                                                  const wchar_t* default_name = nullptr) {
    IFileSaveDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg))))
        return std::nullopt;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
    if (title) dlg->SetTitle(title);
    if (default_ext) dlg->SetDefaultExtension(default_ext);
    if (specs && spec_count) dlg->SetFileTypes(spec_count, specs);
    if (default_name && *default_name) dlg->SetFileName(default_name);
    std::optional<std::wstring> out;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
                out = p;
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return out;
}

inline bool is_reserved_device_name(const std::string& lower_name) {
    std::string stem = lower_name.substr(0, lower_name.find('.'));
    static const char* reserved[] = {"con", "prn", "aux", "nul",
                                     "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
                                     "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};
    for (const char* r : reserved)
        if (stem == r) return true;
    return false;
}

inline bool is_valid_folder_name(const std::string& name, std::wstring* why = nullptr) {
    if (name.empty()) {
        if (why) *why = L"The name is empty.";
        return false;
    }
    if (name.size() > 120) {
        if (why) *why = L"The name is too long.";
        return false;
    }
    if (name == "." || name == "..") {
        if (why) *why = L"Reserved name.";
        return false;
    }
    if (name.back() == ' ' || name.back() == '.') {
        if (why) *why = L"It cannot end with a space or a period.";
        return false;
    }
    for (unsigned char c : name) {
        if (c < 32 || c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') {
            if (why) *why = L"Contains disallowed characters (<>:\"/\\|?* or control characters).";
            return false;
        }
    }
    if (is_reserved_device_name(to_lower(name))) {
        if (why) *why = L"Device name reserved by Windows.";
        return false;
    }
    return true;
}

inline std::string sanitize_folder_name(const std::string& raw) {
    std::string out;
    for (unsigned char c : raw) {
        bool bad = c < 32 || c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*';
        out += bad ? '_' : (char)c;
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.empty() || out == "." || out == "..") out = "package";
    if (is_reserved_device_name(to_lower(out))) out += "_pkg";
    return out;
}

}
