#pragma once
#include "util.h"

#include <optional>
#include <string>
#include <vector>

namespace archive {

namespace fs = std::filesystem;

inline std::wstring env_var(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return {};
    std::wstring out(n, L'\0');
    DWORD got = GetEnvironmentVariableW(name, out.data(), n);
    out.resize(got);
    return out;
}

inline std::optional<fs::path> find_in_path(const wchar_t* exe) {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = SearchPathW(nullptr, exe, nullptr, (DWORD)(sizeof(buf) / sizeof(buf[0])), buf, nullptr);
    if (n == 0 || n >= (DWORD)(sizeof(buf) / sizeof(buf[0]))) return std::nullopt;
    return fs::path(buf);
}

inline std::optional<fs::path> find_7zip() {
    std::vector<fs::path> roots;
    for (const wchar_t* env : {L"ProgramFiles", L"ProgramFiles(x86)"}) {
        std::wstring v = env_var(env);
        if (!v.empty()) roots.push_back(fs::path(v));
    }
    std::wstring local = env_var(L"LOCALAPPDATA");
    if (!local.empty()) roots.push_back(fs::path(local) / L"Programs");
    for (const auto& r : roots) {
        fs::path p = r / L"7-Zip" / L"7z.exe";
        if (util::file_exists(p)) return p;
    }
    return find_in_path(L"7z.exe");
}

inline std::optional<fs::path> find_unrar() {
    std::vector<fs::path> roots;
    for (const wchar_t* env : {L"ProgramFiles", L"ProgramFiles(x86)"}) {
        std::wstring v = env_var(env);
        if (!v.empty()) roots.push_back(fs::path(v));
    }
    for (const auto& r : roots) {
        fs::path p = r / L"WinRAR" / L"UnRAR.exe";
        if (util::file_exists(p)) return p;
    }
    return find_in_path(L"UnRAR.exe");
}

inline fs::path tar_exe() {
    wchar_t sys[MAX_PATH];
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        fs::path p = fs::path(sys) / L"tar.exe";
        if (util::file_exists(p)) return p;
    }
    auto found = find_in_path(L"tar.exe");
    return found ? *found : fs::path(L"tar.exe");
}

inline fs::path powershell_exe() {
    wchar_t sys[MAX_PATH];
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        fs::path p = fs::path(sys) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
        if (util::file_exists(p)) return p;
    }
    return fs::path(L"powershell.exe");
}

struct ExtractResult {
    bool ok = false;
    bool needs_password = false;
    std::wstring tool;
    std::wstring error;
    std::string log;
    DWORD exit_code = 0;
};

inline bool output_mentions_password(const std::string& log) {
    std::string s = util::to_lower(log);
    static const char* const words[] = {
        "password", "contrase", "passwort", "mot de passe", "wachtwoord", "senha",
        "\xD0\xBF\xD0\xB0\xD1\x80\xD0\xBE\xD0\xBB\xD1\x8C",
        "has\xC5\x82o",
        "\xE5\xAF\x86\xE7\xA0\x81",
        "\xE3\x83\x91\xE3\x82\xB9\xE3\x83\xAF\xE3\x83\xBC\xE3\x83\x89",
    };
    for (const char* w : words)
        if (s.find(w) != std::string::npos) return true;
    return false;
}

inline std::wstring password_switch_7zip(const std::wstring& password) {
    if (password.empty()) return L"";
    return L" -p\"" + password + L"\"";
}

inline std::wstring password_switch_unrar(const std::wstring& password) {
    if (password.empty()) return L"-p-";
    return L"-p\"" + password + L"\"";
}

inline std::wstring ps_escape_single(std::wstring s) {
    std::wstring out;
    for (wchar_t c : s) {
        if (c == L'\'') out += L"''";
        else out += c;
    }
    return out;
}

inline ExtractResult run_extractor(const std::wstring& tool_name, const std::wstring& cmdline, const fs::path& dest,
                                   const std::atomic<bool>* cancel = nullptr) {
    ExtractResult r;
    auto pr = util::run_process(cmdline, dest.wstring(), {}, {}, cancel);
    r.tool = tool_name;
    r.log = pr.output;
    r.exit_code = pr.exit_code;
    if (pr.cancelled) {
        r.error = L"Cancelled.";
        return r;
    }
    if (!pr.started) {
        r.error = pr.error;
        return r;
    }
    if (pr.exit_code != 0) {
        r.error = tool_name + L" exited with code " + std::to_wstring(pr.exit_code);
        return r;
    }
    r.ok = true;
    return r;
}

inline constexpr wchar_t kPortable7zrUrl[] = L"https://github.com/ip7z/7zip/releases/download/26.02/7zr.exe";
inline constexpr wchar_t kPortable7zExtraUrl[] =
    L"https://github.com/ip7z/7zip/releases/download/26.02/7z2602-extra.7z";

inline fs::path portable_tools_dir() {
    return util::app_data_dir() / L"tools";
}

inline bool portable_file_usable(const fs::path& p, uintmax_t min_size) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec) || ec) return false;
    uintmax_t sz = fs::file_size(p, ec);
    return !ec && sz >= min_size;
}

inline bool portable_download(const wchar_t* url, const fs::path& dest, uintmax_t min_size,
                              const std::atomic<bool>* cancel, std::wstring* err) {
    std::error_code ec;
    util::ensure_dir(dest.parent_path());
    fs::path part = dest;
    part += L".part";
    fs::remove(part, ec);
    util::ProcessResult pr;
    if (auto curl = find_in_path(L"curl.exe")) {
        std::wstring cmd = util::quote(curl->wstring()) +
                           L" -fsSL --retry 2 --retry-delay 1 --connect-timeout 20 -o " + util::quote(part.wstring()) +
                           L" " + util::quote(url);
        pr = util::run_process(cmd, dest.parent_path().wstring(), {}, {}, cancel);
    } else {
        std::wstring script = L"$ProgressPreference='SilentlyContinue';"
                              L"[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12;"
                              L"(New-Object Net.WebClient).DownloadFile('" +
                              ps_escape_single(url) + L"','" + ps_escape_single(part.wstring()) + L"')";
        std::wstring cmd = util::quote(powershell_exe().wstring()) +
                           L" -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"" + script + L"\"";
        pr = util::run_process(cmd, dest.parent_path().wstring(), {}, {}, cancel);
    }
    if ((cancel && cancel->load()) || pr.cancelled) {
        fs::remove(part, ec);
        *err = L"Cancelled.";
        return false;
    }
    if (!pr.started) {
        fs::remove(part, ec);
        *err = pr.error.empty() ? L"Could not start the 7-Zip download." : pr.error;
        return false;
    }
    if (pr.exit_code != 0 || !portable_file_usable(part, min_size)) {
        fs::remove(part, ec);
        *err = L"Could not download 7-Zip (exit code " + std::to_wstring(pr.exit_code) + L").";
        return false;
    }
    fs::remove(dest, ec);
    fs::rename(part, dest, ec);
    if (ec) {
        fs::remove(part, ec);
        *err = L"Could not save the downloaded 7-Zip file.";
        return false;
    }
    return true;
}

inline fs::path ensure_portable_7za(const std::atomic<bool>* cancel, std::wstring* err) {
    std::error_code ec;
    fs::path root = portable_tools_dir();
    fs::path exe = root / L"7za.exe";
    fs::path marker = root / L".7za_installed";
    if (fs::exists(marker, ec) && portable_file_usable(exe, 400 * 1024)) return exe;

    fs::path seven_r = root / L"7zr.exe";
    if (!portable_file_usable(seven_r, 100 * 1024)) {
        if (!portable_download(kPortable7zrUrl, seven_r, 100 * 1024, cancel, err)) return {};
    }
    fs::path arc = root / L"7z2602-extra.7z";
    if (!portable_file_usable(arc, 1024 * 1024)) {
        if (!portable_download(kPortable7zExtraUrl, arc, 1024 * 1024, cancel, err)) return {};
    }
    fs::path extracted = root / L"extra";
    if (fs::exists(extracted, ec)) fs::remove_all(extracted, ec);
    std::wstring cmd = util::quote(seven_r.wstring()) + L" x -y -o" + util::quote(extracted.wstring()) + L" " +
                       util::quote(arc.wstring());
    auto pr = util::run_process(cmd, root.wstring(), {}, {}, cancel);
    if ((cancel && cancel->load()) || pr.cancelled) {
        fs::remove_all(extracted, ec);
        *err = L"Cancelled.";
        return {};
    }
    fs::path candidate = extracted / L"x64" / L"7za.exe";
    if (!portable_file_usable(candidate, 400 * 1024)) candidate = extracted / L"7za.exe";
    if (!pr.started || pr.exit_code != 0 || !portable_file_usable(candidate, 400 * 1024)) {
        fs::remove_all(extracted, ec);
        *err = L"Could not unpack the portable 7-Zip extractor.";
        return {};
    }
    fs::copy_file(candidate, exe, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        fs::remove_all(extracted, ec);
        *err = L"Could not install the portable 7-Zip extractor.";
        return {};
    }
    fs::remove_all(extracted, ec);
    fs::remove(arc, ec);
    {
        std::ofstream mk(marker, std::ios::binary | std::ios::trunc);
        if (mk) mk << "ok\n";
    }
    return exe;
}

inline ExtractResult extract_archive(const fs::path& archive_path, const fs::path& dest,
                                     const std::atomic<bool>* cancel = nullptr,
                                     const std::wstring& password = L"") {
    ExtractResult last;
    last.error = L"No available extractor was found (.zip: tar / Expand-Archive; .rar: 7-Zip or WinRAR).";
    util::ensure_dir(dest);

    std::string ext = util::to_lower(util::to_utf8(archive_path.extension().wstring()));
    const std::wstring arch = archive_path.wstring();
    const std::wstring destw = dest.wstring();
    const bool have_pw = !password.empty();
    std::wstring errors;

    auto password_failure = [&](ExtractResult r) {
        r.ok = false;
        r.needs_password = true;
        r.error = have_pw ? L"Wrong password." : L"Password required.";
        return r;
    };

    if (auto seven = find_7zip()) {
        if (ext != ".zip") {
            std::wstring cmd = util::quote(seven->wstring()) + L" x -y -bd" + password_switch_7zip(password) +
                               L" -o" + util::quote(destw) + L" " + util::quote(arch);
            auto r = run_extractor(L"7-Zip", cmd, dest, cancel);
            if (r.ok || (cancel && cancel->load())) return r;
            if (output_mentions_password(r.log)) return password_failure(std::move(r));
            errors += L"7-Zip: " + r.error + L"\n" + util::to_wide(r.log) + L"\n";
        }
    }

    if (ext == ".rar") {
        if (auto unrar = find_unrar()) {
            std::wstring cmd = util::quote(unrar->wstring()) + L" x -y -o+ " + password_switch_unrar(password) + L" " +
                               util::quote(arch) + L" " + util::quote_dir(destw);
            auto r = run_extractor(L"UnRAR", cmd, dest, cancel);
            if (r.ok || (cancel && cancel->load())) return r;
            if (r.exit_code == 11) return password_failure(std::move(r));
            errors += L"UnRAR: " + r.error + L"\n" + util::to_wide(r.log) + L"\n";
        }
    }

    if (ext != ".rar") {
        fs::path tar = tar_exe();
        std::wstring cmd = util::quote(tar.wstring()) + L" -xf " + util::quote(arch) + L" -C " + util::quote(destw);
        auto r = run_extractor(L"tar", cmd, dest, cancel);
        if (r.ok || (cancel && cancel->load())) return r;
        errors += L"tar: " + r.error + L"\n" + util::to_wide(r.log) + L"\n";
        last = r;
    }

    if (ext == ".zip") {
        if (auto seven = find_7zip()) {
            std::wstring cmd = util::quote(seven->wstring()) + L" x -y -bd" + password_switch_7zip(password) +
                               L" -o" + util::quote(destw) + L" " + util::quote(arch);
            auto r = run_extractor(L"7-Zip", cmd, dest, cancel);
            if (r.ok || (cancel && cancel->load())) return r;
            if (output_mentions_password(r.log)) return password_failure(std::move(r));
            errors += L"7-Zip: " + r.error + L"\n" + util::to_wide(r.log) + L"\n";
        }
    }

    if (ext == ".zip" && !(cancel && cancel->load())) {
        fs::path ps = powershell_exe();
        std::wstring script = L"$ErrorActionPreference='Stop'; Expand-Archive -LiteralPath '" + ps_escape_single(arch) +
                              L"' -DestinationPath '" + ps_escape_single(destw) + L"' -Force";
        std::wstring cmd = L"\"" + ps.wstring() + L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"" + script + L"\"";
        auto r = run_extractor(L"PowerShell", cmd, dest, cancel);
        if (r.ok || (cancel && cancel->load())) return r;
        errors += L"PowerShell: " + r.error + L"\n" + util::to_wide(r.log) + L"\n";
        last = r;
    }

    if ((ext == ".zip" || ext == ".7z") && !find_7zip() && !(cancel && cancel->load())) {
        std::wstring tool_err;
        fs::path p7 = ensure_portable_7za(cancel, &tool_err);
        if (!p7.empty()) {
            std::wstring cmd = util::quote(p7.wstring()) + L" x -y -bd" + password_switch_7zip(password) + L" -o" +
                               util::quote(destw) + L" " + util::quote(arch);
            auto r = run_extractor(L"7-Zip (portable)", cmd, dest, cancel);
            if (r.ok || (cancel && cancel->load())) return r;
            if (output_mentions_password(r.log)) return password_failure(std::move(r));
            errors += L"7-Zip (portable): " + r.error + L"\n" + util::to_wide(r.log) + L"\n";
            last = r;
        } else if (cancel && cancel->load()) {
            last.ok = false;
            last.error = L"Cancelled.";
            return last;
        } else if (!tool_err.empty()) {
            errors += L"7-Zip (portable): " + tool_err + L"\n";
        }
    }

    last.ok = false;
    if (cancel && cancel->load()) {
        last.error = L"Cancelled.";
        return last;
    }
    last.error = errors.empty() ? last.error : util::trim_w(errors);
    if (last.error.size() > 2000) last.error.resize(2000);
    return last;
}

struct CreateResult {
    bool ok = false;
    std::wstring tool;
    std::wstring error;
    std::string log;
    DWORD exit_code = 0;
};

inline std::optional<fs::path> find_rar_creator() {
    std::vector<fs::path> roots;
    for (const wchar_t* env : {L"ProgramFiles", L"ProgramFiles(x86)"}) {
        std::wstring v = env_var(env);
        if (!v.empty()) roots.push_back(fs::path(v));
    }
    for (const auto& r : roots) {
        for (const wchar_t* exe : {L"Rar.exe", L"WinRAR.exe"}) {
            fs::path p = r / L"WinRAR" / exe;
            if (util::file_exists(p)) return p;
        }
    }
    for (const wchar_t* exe : {L"Rar.exe", L"WinRAR.exe"}) {
        if (auto p = find_in_path(exe)) return p;
    }
    return std::nullopt;
}

inline bool export_skip_dir(const std::wstring& name) {
    return _wcsicmp(name.c_str(), L".tester") == 0 || _wcsicmp(name.c_str(), L".git") == 0 ||
           _wcsicmp(name.c_str(), L".vs") == 0 || _wcsicmp(name.c_str(), L".vscode") == 0 ||
           _wcsicmp(name.c_str(), L".idea") == 0 || _wcsicmp(name.c_str(), L"node_modules") == 0;
}

inline bool copy_tree_for_export(const fs::path& src, const fs::path& dst, const std::atomic<bool>* cancel,
                                 std::wstring* err) {
    std::error_code ec;
    fs::create_directories(dst, ec);
    if (ec) {
        if (err) *err = L"Could not create the staging folder: " + util::to_wide(ec.message());
        return false;
    }
    fs::recursive_directory_iterator it(src, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (cancel && cancel->load()) {
            if (err) *err = L"Cancelled.";
            return false;
        }
        std::error_code e2;
        bool is_dir = it->is_directory(e2);
        if (is_dir && export_skip_dir(it->path().filename().wstring())) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_symlink(e2)) continue;
        fs::path rel = it->path().lexically_relative(src);
        if (rel.empty()) continue;
        fs::path target = dst / rel;
        std::error_code e3;
        if (is_dir) {
            fs::create_directories(target, e3);
        } else if (it->is_regular_file(e2)) {
            fs::create_directories(target.parent_path(), e3);
            if (!e3) fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, e3);
        }
        if (e3) {
            if (err) *err = L"Could not copy \"" + rel.wstring() + L"\" to the staging folder: " + util::to_wide(e3.message());
            return false;
        }
    }
    if (ec) {
        if (err) *err = L"Could not read the package folder: " + util::to_wide(ec.message());
        return false;
    }
    return true;
}

inline CreateResult create_archive(const fs::path& source_dir, const fs::path& archive_path,
                                   const std::atomic<bool>* cancel = nullptr) {
    CreateResult r;
    std::error_code ec;
    if (!fs::is_directory(source_dir, ec)) {
        r.error = L"The package folder does not exist.";
        return r;
    }
    std::string ext = util::to_lower(util::to_utf8(archive_path.extension().wstring()));
    if (ext != ".zip" && ext != ".rar") {
        r.error = L"Unsupported archive format. Choose .zip or .rar.";
        return r;
    }
    const bool is_rar = (ext == ".rar");

    fs::path tool;
    bool use_7z = false;
    bool use_rar_console = false;
    if (is_rar) {
        auto rar = find_rar_creator();
        if (!rar) {
            r.error = L"WinRAR was not found. Install WinRAR or export the package as .zip instead.";
            return r;
        }
        tool = *rar;
        use_rar_console = (_wcsicmp(tool.filename().c_str(), L"Rar.exe") == 0);
        r.tool = tool.filename().wstring();
    } else {
        if (auto seven = find_7zip()) {
            tool = *seven;
            use_7z = true;
        } else {
            fs::path cached = portable_tools_dir() / L"7za.exe";
            if (portable_file_usable(cached, 400 * 1024)) {
                tool = cached;
                use_7z = true;
            }
        }
        if (!tool.empty()) {
            r.tool = tool.filename().wstring();
        } else {
            tool = tar_exe();
            r.tool = L"tar";
        }
    }

    fs::path parent = archive_path.parent_path();
    if (parent.empty()) parent = fs::current_path(ec);
    util::ensure_dir(parent);
    if (!fs::is_directory(parent, ec)) {
        r.error = L"Could not create the destination folder.";
        return r;
    }

    fs::path staging_root = fs::temp_directory_path(ec) /
                            (L"ImGuiLens_export_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                             std::to_wstring(GetTickCount64()));
    if (ec) {
        r.error = L"Could not access the temporary folder.";
        return r;
    }
    fs::remove_all(staging_root, ec);
    ec.clear();
    std::wstring folder_name = source_dir.filename().wstring();
    if (folder_name.empty()) folder_name = L"package";
    fs::path staged = staging_root / folder_name;
    std::wstring copy_err;
    if (!copy_tree_for_export(source_dir, staged, cancel, &copy_err)) {
        fs::remove_all(staging_root, ec);
        r.error = copy_err.empty() ? L"Could not prepare the package files." : copy_err;
        return r;
    }

    std::wstring stem = archive_path.stem().wstring();
    if (stem.empty()) stem = L"package";
    fs::path tmp_archive = parent / (stem + L".part" + (is_rar ? L".rar" : L".zip"));
    fs::remove(tmp_archive, ec);

    std::wstring cmd;
    if (is_rar) {
        if (use_rar_console) {
            cmd = util::quote(tool.wstring()) + L" a -r -y -idq " + util::quote(tmp_archive.wstring()) + L" " +
                  util::quote(folder_name);
        } else {
            cmd = util::quote(tool.wstring()) + L" a -r -y " + util::quote(tmp_archive.wstring()) + L" " +
                  util::quote(folder_name);
        }
    } else if (use_7z) {
        cmd = util::quote(tool.wstring()) + L" a -tzip -mx=7 -y -bd " + util::quote(tmp_archive.wstring()) + L" " +
              util::quote(folder_name);
    } else {
        cmd = util::quote(tool.wstring()) + L" -a -cf " + util::quote(tmp_archive.wstring()) + L" " +
              util::quote(folder_name);
    }

    auto pr = util::run_process(cmd, staging_root.wstring(), {}, {}, cancel);
    std::error_code rm_ec;
    fs::remove_all(staging_root, rm_ec);
    r.log = pr.output;
    r.exit_code = pr.exit_code;
    if ((cancel && cancel->load()) || pr.cancelled) {
        fs::remove(tmp_archive, ec);
        r.error = L"Cancelled.";
        return r;
    }
    if (!pr.started) {
        fs::remove(tmp_archive, ec);
        r.error = pr.error.empty() ? (L"Could not start " + r.tool + L".") : pr.error;
        return r;
    }
    if (pr.exit_code != 0 || !util::file_exists(tmp_archive)) {
        fs::remove(tmp_archive, ec);
        r.error = r.tool + L" could not create the archive (exit code " + std::to_wstring(pr.exit_code) + L").";
        if (!r.log.empty()) {
            std::string tail = util::trim(r.log);
            if (tail.size() > 1200) tail = tail.substr(tail.size() - 1200);
            r.error += L"\n" + util::to_wide(tail);
        }
        return r;
    }

    fs::remove(archive_path, ec);
    ec.clear();
    fs::rename(tmp_archive, archive_path, ec);
    if (ec) {
        ec.clear();
        fs::copy_file(tmp_archive, archive_path, fs::copy_options::overwrite_existing, ec);
        fs::remove(tmp_archive, rm_ec);
        if (ec) {
            r.error = L"Could not save the archive: " + util::to_wide(ec.message());
            return r;
        }
    }
    r.ok = true;
    return r;
}

}
