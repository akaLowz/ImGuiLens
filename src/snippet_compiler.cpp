#include "snippet_compiler.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct CaseInsensitiveLess {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    }
};

std::wstring quote(const std::wstring& s) {
    return L"\"" + s + L"\"";
}

std::wstring join_path(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (a.back() == L'\\' || a.back() == L'/') return a + b;
    return a + L"\\" + b;
}

bool dir_exists(const std::wstring& p) {
    DWORD attr = GetFileAttributesW(p.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool file_exists(const std::wstring& p) {
    DWORD attr = GetFileAttributesW(p.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring get_env(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return {};
    std::wstring out(n, L'\0');
    DWORD got = GetEnvironmentVariableW(name, out.data(), n);
    out.resize(got);
    return out;
}

std::wstring trim(std::wstring s) {
    while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' ' || s.back() == L'\t'))
        s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == L' ' || s[i] == L'\t' || s[i] == L'\r' || s[i] == L'\n')) i++;
    return s.substr(i);
}

std::string to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring from_ansi(const std::string& s, UINT codepage) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(codepage, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(codepage, 0, s.data(), (int)s.size(), out.data(), n);
    return out;
}

std::wstring build_environment(const std::vector<std::pair<std::wstring, std::wstring>>& overrides) {
    std::map<std::wstring, std::wstring, CaseInsensitiveLess> env;
    LPWCH block = GetEnvironmentStringsW();
    if (block) {
        for (const wchar_t* p = block; *p;) {
            std::wstring entry(p);
            p += entry.size() + 1;
            size_t eq = entry.find(L'=');
            if (eq != std::wstring::npos && eq > 0)
                env[entry.substr(0, eq)] = entry.substr(eq + 1);
        }
        FreeEnvironmentStringsW(block);
    }
    for (const auto& [k, v] : overrides)
        env[k] = v;

    std::wstring out;
    for (const auto& [k, v] : env) {
        out += k;
        out += L'=';
        out += v;
        out += L'\0';
    }
    out += L'\0';
    return out;
}

}

ProcessResult run_process_capture(const std::wstring& cmdline,
                                  const std::wstring& cwd,
                                  const std::vector<std::pair<std::wstring, std::wstring>>& env_overrides,
                                  std::atomic<bool>* cancel,
                                  unsigned long extra_flags) {
    ProcessResult r;

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        r.error = L"CreatePipe failed";
        return r;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nullptr;

    PROCESS_INFORMATION pi{};
    std::wstring mutable_cmd = cmdline;
    std::wstring env_block = build_environment(env_overrides);

    BOOL ok = CreateProcessW(nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | extra_flags, env_block.data(),
                             cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    CloseHandle(wr);
    if (!ok) {
        r.error = L"CreateProcess failed for: " + cmdline;
        CloseHandle(rd);
        return r;
    }
    r.started = true;

    std::string raw;
    char buffer[4096];
    bool process_done = false;
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD got = 0;
            if (ReadFile(rd, buffer, sizeof(buffer), &got, nullptr) && got > 0) {
                raw.append(buffer, got);
                continue;
            }
        }
        if (process_done)
            break;
        if (WaitForSingleObject(pi.hProcess, 10) == WAIT_OBJECT_0) {
            process_done = true;
            continue;
        }
        if (cancel && cancel->load()) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 2000);
            r.cancelled = true;
            process_done = true;
        }
    }

    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) || avail == 0)
            break;
        DWORD got = 0;
        if (!ReadFile(rd, buffer, sizeof(buffer), &got, nullptr) || got == 0)
            break;
        raw.append(buffer, got);
    }

    GetExitCodeProcess(pi.hProcess, &r.exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);

    r.output = to_utf8(from_ansi(raw, CP_OEMCP));
    return r;
}

std::wstring query_vswhere() {
    const wchar_t* pf86 = _wgetenv(L"ProgramFiles(x86)");
    if (!pf86) return {};
    std::wstring vswhere = join_path(pf86, L"Microsoft Visual Studio\\Installer\\vswhere.exe");
    if (!file_exists(vswhere))
        return {};

    std::wstring cmd = quote(vswhere) +
        L" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath";
    ProcessResult r = run_process_capture(cmd, L"", {}, nullptr);
    if (!r.started || r.exit_code != 0)
        return {};
    return trim(from_ansi(r.output, CP_UTF8));
}

template <typename Pred>
std::wstring highest_version_dir(const std::wstring& root, Pred pred) {
    std::wstring best;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((root + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return best;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..")
            continue;
        if (!pred(join_path(root, name)))
            continue;
        if (best.empty() || _wcsicmp(name.c_str(), best.c_str()) > 0)
            best = name;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}

std::wstring find_windows_sdk_version() {
    std::wstring roots;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots", 0, KEY_READ | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS) {
        wchar_t buf[1024];
        DWORD size = sizeof(buf);
        if (RegQueryValueExW(key, L"KitsRoot10", nullptr, nullptr, (LPBYTE)buf, &size) == ERROR_SUCCESS)
            roots = trim(buf);
        RegCloseKey(key);
    }
    if (roots.empty()) {
        const wchar_t* pf86 = _wgetenv(L"ProgramFiles(x86)");
        if (!pf86) return {};
        roots = join_path(pf86, L"Windows Kits\\10");
    }
    std::wstring include_root = join_path(roots, L"Include");
    return highest_version_dir(include_root, [&](const std::wstring& dir) {
        return file_exists(join_path(dir, L"um\\Windows.h")) && dir_exists(join_path(dir, L"ucrt"));
    });
}

void append_dir(std::wstring& list, const std::wstring& dir, bool required) {
    if (required ? dir_exists(dir) : dir_exists(dir)) {
        if (!list.empty()) list += L';';
        list += dir;
    }
}

Toolchain find_toolchain() {
    Toolchain tc;

    std::vector<std::wstring> candidates;
    std::wstring from_vswhere = query_vswhere();
    if (!from_vswhere.empty())
        candidates.push_back(from_vswhere);

    for (const wchar_t* env_name : {L"ProgramFiles", L"ProgramFiles(x86)"}) {
        const wchar_t* root = _wgetenv(env_name);
        if (!root) continue;
        std::wstring vs_root = join_path(root, L"Microsoft Visual Studio");
        WIN32_FIND_DATAW yd{};
        HANDLE yh = FindFirstFileW((vs_root + L"\\*").c_str(), &yd);
        if (yh == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(yd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            std::wstring year = yd.cFileName;
            if (year == L"." || year == L"..") continue;
            WIN32_FIND_DATAW ed{};
            HANDLE eh = FindFirstFileW((vs_root + L"\\" + year + L"\\*").c_str(), &ed);
            if (eh == INVALID_HANDLE_VALUE) continue;
            do {
                if (!(ed.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                std::wstring edition = ed.cFileName;
                if (edition == L"." || edition == L"..") continue;
                std::wstring inst = vs_root + L"\\" + year + L"\\" + edition;
                if (dir_exists(inst + L"\\VC\\Tools\\MSVC"))
                    candidates.push_back(inst);
            } while (FindNextFileW(eh, &ed));
            FindClose(eh);
        } while (FindNextFileW(yh, &yd));
        FindClose(yh);
    }

    std::wstring install, msvc_version;
    for (const auto& c : candidates) {
        std::wstring msvc_root = c + L"\\VC\\Tools\\MSVC";
        if (!dir_exists(msvc_root)) continue;
        std::wstring v = highest_version_dir(msvc_root, [&](const std::wstring& dir) {
            return file_exists(dir + L"\\bin\\Hostx64\\x64\\cl.exe");
        });
        if (!v.empty()) {
            install = c;
            msvc_version = v;
            break;
        }
    }
    if (install.empty()) {
        tc.detail = L"Visual Studio with MSVC x64 (cl.exe) was not found.";
        return tc;
    }

    std::wstring msvc_dir = install + L"\\VC\\Tools\\MSVC\\" + msvc_version;
    std::wstring bin_dir = msvc_dir + L"\\bin\\Hostx64\\x64";
    std::wstring cl_exe = bin_dir + L"\\cl.exe";
    std::wstring sdk_ver = find_windows_sdk_version();
    if (sdk_ver.empty()) {
        tc.detail = L"Windows SDK 10 was not found.";
        return tc;
    }
    const wchar_t* pf86 = _wgetenv(L"ProgramFiles(x86)");
    std::wstring sdk_root = join_path(pf86 ? pf86 : L"C:\\Program Files (x86)", L"Windows Kits\\10");

    std::wstring include_dirs, lib_dirs;
    append_dir(include_dirs, msvc_dir + L"\\include", true);
    append_dir(include_dirs, sdk_root + L"\\Include\\" + sdk_ver + L"\\ucrt", true);
    append_dir(include_dirs, sdk_root + L"\\Include\\" + sdk_ver + L"\\um", true);
    append_dir(include_dirs, sdk_root + L"\\Include\\" + sdk_ver + L"\\shared", true);
    append_dir(include_dirs, sdk_root + L"\\Include\\" + sdk_ver + L"\\winrt", false);
    append_dir(include_dirs, sdk_root + L"\\Include\\" + sdk_ver + L"\\cppwinrt", false);

    append_dir(lib_dirs, msvc_dir + L"\\lib\\x64", true);
    append_dir(lib_dirs, sdk_root + L"\\Lib\\" + sdk_ver + L"\\ucrt\\x64", true);
    append_dir(lib_dirs, sdk_root + L"\\Lib\\" + sdk_ver + L"\\um\\x64", true);

    if (cl_exe.empty() || include_dirs.empty() || lib_dirs.empty()) {
        tc.detail = L"Incomplete MSVC toolchain.";
        return tc;
    }

    tc.valid = true;
    tc.cl_exe = cl_exe;
    tc.bin_dir = bin_dir;
    tc.include_dirs = include_dirs;
    tc.lib_dirs = lib_dirs;
    tc.vs_install = install;
    {
        std::wstring mb = install + L"\\MSBuild\\Current\\Bin\\MSBuild.exe";
        if (file_exists(mb)) tc.msbuild_exe = mb;
    }
    tc.detail = L"MSVC " + msvc_version + L" - Windows SDK " + sdk_ver;
    return tc;
}

static std::wstring quote_trailing_dir(const std::wstring& dir) {
    std::wstring s = dir;
    while (!s.empty() && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return L"\"" + s + L"\\\\\"";
}

CompileResult compile_sources(const Toolchain& tc,
                              const std::vector<fs::path>& sources,
                              const fs::path& dll_path,
                              const fs::path& obj_dir,
                              const fs::path& imgui_include_dir,
                              const fs::path& imgui_lib_dir,
                              std::atomic<bool>* cancel,
                              const std::vector<fs::path>& extra_include_dirs) {
    CompileResult res;
    auto t0 = std::chrono::steady_clock::now();

    if (!tc.valid) {
        res.error = tc.detail.empty() ? L"Invalid toolchain." : tc.detail;
        return res;
    }
    if (sources.empty()) {
        res.error = L"No source files to compile.";
        return res;
    }
    if (cancel && cancel->load()) {
        res.cancelled = true;
        return res;
    }

    std::error_code ec;
    fs::create_directories(obj_dir, ec);
    if (!fs::is_directory(obj_dir, ec)) {
        res.error = L"Could not create the build folder: " + obj_dir.wstring();
        return res;
    }

    std::wstring cmd;
    cmd += quote(tc.cl_exe);
    cmd += L" /nologo /std:c++20 /EHsc /MD /Od /LD /utf-8";
    cmd += L" /DIMGUI_API=__declspec(dllimport)";
    cmd += L" /DIMGUI_DEFINE_MATH_OPERATORS";
    cmd += L" /D_CRT_SECURE_NO_WARNINGS /D_SCL_SECURE_NO_WARNINGS /DNOMINMAX";
    cmd += L" /I" + quote(imgui_include_dir.wstring());
    cmd += L" /I" + quote((imgui_include_dir / L"backends").wstring());
    cmd += L" /I" + quote((imgui_include_dir / L"misc" / L"cpp").wstring());
    for (const auto& inc : extra_include_dirs)
        cmd += L" /I" + quote(inc.wstring());
    for (const auto& src : sources)
        cmd += L" " + quote(src.wstring());
    cmd += L" /Fe:" + quote(dll_path.wstring());
    cmd += L" /Fo:" + quote_trailing_dir(obj_dir.wstring());
    cmd += L" /Fd:" + quote((obj_dir / L"snippet.pdb").wstring());
    cmd += L" /link /LIBPATH:" + quote(imgui_lib_dir.wstring());
    cmd += L" imgui_core.lib";

    std::vector<std::pair<std::wstring, std::wstring>> env;
    env.push_back({L"INCLUDE", tc.include_dirs});
    env.push_back({L"LIB", tc.lib_dirs});
    env.push_back({L"PATH", tc.bin_dir + L";" + get_env(L"PATH")});
    env.push_back({L"VSLANG", L"1033"});

    ProcessResult run = run_process_capture(cmd, obj_dir.wstring(), env, cancel);
    auto t1 = std::chrono::steady_clock::now();
    res.seconds = std::chrono::duration<double>(t1 - t0).count();

    if (!run.started) {
        res.error = run.error;
        return res;
    }
    if (run.cancelled || (cancel && cancel->load())) {
        res.cancelled = true;
        res.log = run.output;
        return res;
    }
    res.log = run.output;
    res.ok = (run.exit_code == 0) && file_exists(dll_path.wstring());
    if (!res.ok && res.log.empty())
        res.error = L"cl.exe exited with code " + std::to_wstring(run.exit_code) + L" with no output.";
    return res;
}

CompileResult compile_snippet(const Toolchain& tc,
                              const fs::path& src_path,
                              const fs::path& dll_path,
                              const fs::path& obj_path,
                              const fs::path& imgui_include_dir,
                              const fs::path& imgui_lib_dir,
                              std::atomic<bool>* cancel) {
    fs::path obj_dir = obj_path.parent_path();
    if (obj_dir.empty()) obj_dir = dll_path.parent_path();
    if (obj_dir.empty()) obj_dir = L".";
    return compile_sources(tc, {src_path}, dll_path, obj_dir, imgui_include_dir, imgui_lib_dir, cancel);
}
