#pragma once
#include "archive.h"

#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace crack {

namespace fs = std::filesystem;

inline constexpr wchar_t k7zrUrl[] = L"https://github.com/ip7z/7zip/releases/download/26.02/7zr.exe";
inline constexpr wchar_t kJtrUrl[] =
    L"https://github.com/openwall/john-packages/releases/download/v1.9.1-ce/winX64_1_JtR.7z";
inline constexpr wchar_t kPerlUrl[] =
    L"https://strawberryperl.com/download/5.16.3.1/strawberry-perl-5.16.3.1-64bit-portable.zip";

enum class Stage : int {
    Preparing = 0,
    Downloading7zip,
    DownloadingJohn,
    ExtractingJohn,
    DownloadingPerl,
    ExtractingPerl,
    Hashing,
    Cracking,
    Done,
};

inline const char* stage_label(int stage) {
    switch ((Stage)stage) {
        case Stage::Downloading7zip:
            return "Downloading 7-Zip (7zr.exe)...";
        case Stage::DownloadingJohn:
            return "Downloading John the Ripper (28 MB)...";
        case Stage::ExtractingJohn:
            return "Extracting John the Ripper...";
        case Stage::DownloadingPerl:
            return "Downloading portable Perl (98 MB, needed for .7z)...";
        case Stage::ExtractingPerl:
            return "Extracting portable Perl...";
        case Stage::Hashing:
            return "Creating the password hash...";
        case Stage::Cracking:
            return "Cracking with John the Ripper...";
        case Stage::Done:
            return "Done.";
        default:
            return "Preparing...";
    }
}

struct Result {
    bool ok = false;
    bool cancelled = false;
    std::string password;
    std::wstring error;
};

namespace detail {

struct Context {
    const std::atomic<bool>* cancel = nullptr;
    const std::atomic<bool>* cancel2 = nullptr;
    std::atomic<int>* stage = nullptr;

    bool cancelled() const { return (cancel && cancel->load()) || (cancel2 && cancel2->load()); }
    void set(Stage s) const {
        if (stage) stage->store((int)s, std::memory_order_relaxed);
    }
};

inline fs::path cache_dir() {
    return util::app_data_dir() / L"crack";
}

inline util::ProcessResult run_tool(const std::wstring& cmdline, const fs::path& cwd, const Context& ctx,
                                   const std::map<std::wstring, std::wstring, util::CaseInsensitiveLess>& env = {},
                                   const std::vector<std::wstring>& env_remove = {}) {
    return util::run_process(cmdline, cwd.wstring(), env, env_remove, ctx.cancel, ctx.cancel2);
}

inline std::optional<fs::path> find_curl() {
    wchar_t sys[MAX_PATH];
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::error_code ec;
        fs::path p = fs::path(sys) / L"curl.exe";
        if (fs::is_regular_file(p, ec)) return p;
    }
    wchar_t buf[MAX_PATH * 4];
    DWORD m = SearchPathW(nullptr, L"curl.exe", nullptr, (DWORD)(sizeof(buf) / sizeof(buf[0])), buf, nullptr);
    if (m > 0 && m < (DWORD)(sizeof(buf) / sizeof(buf[0]))) return fs::path(buf);
    return std::nullopt;
}

inline bool file_big_enough(const fs::path& p, uintmax_t min_size) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec) || ec) return false;
    uintmax_t sz = fs::file_size(p, ec);
    return !ec && sz >= min_size;
}

inline std::string last_line(const std::string& text, size_t max_len = 240) {
    std::string line;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        std::string cur = util::trim(text.substr(pos, nl - pos));
        for (char& c : cur)
            if ((unsigned char)c < 0x20) c = ' ';
        cur = util::trim(cur);
        if (!cur.empty()) line = cur;
        if (nl == text.size()) break;
        pos = nl + 1;
    }
    if (line.size() > max_len) line.resize(max_len);
    return line;
}

inline bool download_file(const std::wstring& url, const fs::path& dest, uintmax_t min_size, const Context& ctx,
                          std::wstring* err) {
    std::error_code ec;
    util::ensure_dir(dest.parent_path());
    fs::path part = dest;
    part += L".part";
    fs::remove(part, ec);

    util::ProcessResult pr;
    if (auto curl = find_curl()) {
        std::wstring cmd = util::quote(curl->wstring()) +
                           L" -fsSL --retry 2 --retry-delay 1 --connect-timeout 20 -o " + util::quote(part.wstring()) +
                           L" " + util::quote(url);
        pr = run_tool(cmd, dest.parent_path(), ctx);
    } else {
        std::wstring script = L"$ProgressPreference='SilentlyContinue';"
                              L"[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12;"
                              L"(New-Object Net.WebClient).DownloadFile('" +
                              archive::ps_escape_single(url) + L"','" + archive::ps_escape_single(part.wstring()) +
                              L"')";
        std::wstring cmd = util::quote(archive::powershell_exe().wstring()) +
                           L" -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"" + script + L"\"";
        pr = run_tool(cmd, dest.parent_path(), ctx);
    }

    if (ctx.cancelled() || pr.cancelled) {
        fs::remove(part, ec);
        *err = L"Cancelled.";
        return false;
    }
    if (!pr.started) {
        fs::remove(part, ec);
        *err = pr.error.empty() ? L"Could not start the download." : pr.error;
        return false;
    }
    if (pr.exit_code != 0 || !file_big_enough(part, min_size)) {
        fs::remove(part, ec);
        std::string hint = last_line(pr.output);
        *err = L"Download failed (exit code " + std::to_wstring(pr.exit_code) + L").";
        if (!hint.empty()) *err += L" " + util::to_wide(hint);
        return false;
    }
    fs::remove(dest, ec);
    fs::rename(part, dest, ec);
    if (ec) {
        fs::remove(part, ec);
        *err = L"Could not save the downloaded file: " + dest.wstring();
        return false;
    }
    return true;
}

inline bool ensure_7zr(const fs::path& cache, const Context& ctx, fs::path* exe_out, std::wstring* err) {
    fs::path exe = cache / L"7zr.exe";
    if (file_big_enough(exe, 100 * 1024)) {
        *exe_out = exe;
        return true;
    }
    ctx.set(Stage::Downloading7zip);
    if (!download_file(k7zrUrl, exe, 100 * 1024, ctx, err)) return false;
    *exe_out = exe;
    return true;
}

inline void tweak_john_conf(const fs::path& conf) {
    std::ifstream in(conf, std::ios::binary);
    if (!in) return;
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    std::string t = s;
    auto repl = [&](const char* from, const char* to) {
        std::string f(from), v(to);
        size_t pos = 0;
        while ((pos = t.find(f, pos)) != std::string::npos) {
            t.replace(pos, f.size(), v);
            pos += v.size();
        }
    };
    repl("SingleMaxBufferAvailMem = N", "SingleMaxBufferAvailMem = Y");
    repl("MaxKPCWarnings = 10", "MaxKPCWarnings = 0");
    if (t == s) return;
    std::ofstream out(conf, std::ios::binary | std::ios::trunc);
    if (out) out.write(t.data(), (std::streamsize)t.size());
}

inline bool ensure_jtr(const fs::path& cache, const Context& ctx, fs::path* run_out, std::wstring* err) {
    std::error_code ec;
    fs::path root = cache / L"JtR";
    fs::path run = root / L"run";
    fs::path marker = root / L".imguitester_installed";
    if (fs::exists(marker, ec) && file_big_enough(run / L"john.exe", 1000) &&
        file_big_enough(run / L"password.lst", 1000) && file_big_enough(run / L"rar2john.exe", 1000) &&
        file_big_enough(run / L"zip2john.exe", 1000) && file_big_enough(run / L"7z2john.pl", 1000)) {
        *run_out = run;
        return true;
    }

    fs::path seven;
    if (!ensure_7zr(cache, ctx, &seven, err)) return false;

    fs::path arc = cache / L"winX64_1_JtR.7z";
    if (!file_big_enough(arc, 1024 * 1024)) {
        ctx.set(Stage::DownloadingJohn);
        if (!download_file(kJtrUrl, arc, 1024 * 1024, ctx, err)) return false;
    }

    if (fs::exists(root, ec)) fs::remove_all(root, ec);
    ctx.set(Stage::ExtractingJohn);
    std::wstring cmd = util::quote(seven.wstring()) + L" x -y -o" + util::quote(cache.wstring()) + L" " +
                       util::quote(arc.wstring());
    auto pr = run_tool(cmd, cache, ctx);
    if (ctx.cancelled() || pr.cancelled) {
        *err = L"Cancelled.";
        return false;
    }
    if (!pr.started || pr.exit_code != 0 || !file_big_enough(run / L"john.exe", 1000)) {
        fs::remove_all(root, ec);
        *err = L"Could not extract John the Ripper.";
        if (!pr.started && !pr.error.empty()) *err = pr.error;
        else if (pr.started && pr.exit_code != 0)
            *err += L" (7zr exited with code " + std::to_wstring(pr.exit_code) + L")";
        return false;
    }
    tweak_john_conf(run / L"john.conf");
    {
        std::ofstream mk(marker, std::ios::binary | std::ios::trunc);
        if (mk) mk << "ok\n";
    }
    fs::remove(arc, ec);
    *run_out = run;
    return true;
}

inline bool ensure_perl(const fs::path& cache, const Context& ctx, fs::path* root_out, std::wstring* err) {
    std::error_code ec;
    fs::path root = cache / L"perl";
    fs::path exe = root / L"perl" / L"bin" / L"perl.exe";
    fs::path marker = root / L".imguitester_installed";
    if (fs::exists(marker, ec) && file_big_enough(exe, 1000) &&
        fs::exists(root / L"perl" / L"vendor" / L"lib" / L"Compress", ec)) {
        *root_out = root;
        return true;
    }
    fs::path zip = cache / L"perlportable.zip";
    if (!file_big_enough(zip, 10 * 1024 * 1024)) {
        ctx.set(Stage::DownloadingPerl);
        if (!download_file(kPerlUrl, zip, 10 * 1024 * 1024, ctx, err)) return false;
    }
    if (fs::exists(root, ec)) fs::remove_all(root, ec);
    util::ensure_dir(root);
    ctx.set(Stage::ExtractingPerl);
    fs::path tar = archive::tar_exe();
    std::wstring cmd = util::quote(tar.wstring()) + L" -xf " + util::quote(zip.wstring()) + L" -C " +
                       util::quote(root.wstring());
    auto pr = run_tool(cmd, root, ctx);
    if (ctx.cancelled() || pr.cancelled) {
        *err = L"Cancelled.";
        return false;
    }
    if (!pr.started || pr.exit_code != 0 || !file_big_enough(exe, 1000)) {
        fs::remove_all(root, ec);
        *err = L"Could not extract the portable Perl runtime.";
        return false;
    }
    {
        std::ofstream mk(marker, std::ios::binary | std::ios::trunc);
        if (mk) mk << "ok\n";
    }
    fs::remove(zip, ec);
    *root_out = root;
    return true;
}

inline bool make_hashes(const fs::path& archive, const std::string& ext, const fs::path& run, const fs::path& cache,
                        const Context& ctx, std::vector<std::string>* hashes, std::wstring* err) {
    const std::wstring arch = archive.wstring();
    util::ProcessResult pr;
    if (ext == ".rar") {
        std::wstring cmd = util::quote((run / L"rar2john.exe").wstring()) + L" " + util::quote(arch);
        pr = run_tool(cmd, run, ctx);
    } else if (ext == ".zip") {
        std::wstring cmd = util::quote((run / L"zip2john.exe").wstring()) + L" " + util::quote(arch);
        pr = run_tool(cmd, run, ctx);
    } else if (ext == ".7z") {
        fs::path perl;
        if (!ensure_perl(cache, ctx, &perl, err)) return false;
        std::wstring path_old = archive::env_var(L"PATH");
        std::wstring path_new = (perl / L"perl" / L"site" / L"bin").wstring() + L";" +
                                (perl / L"perl" / L"bin").wstring() + L";" + (perl / L"c" / L"bin").wstring() +
                                (path_old.empty() ? L"" : L";" + path_old);
        std::map<std::wstring, std::wstring, util::CaseInsensitiveLess> env;
        env[L"PATH"] = path_new;
        std::vector<std::wstring> remove = {L"PERL5LIB", L"PERL5OPT", L"PERL_MM_OPT", L"PERL_MB_OPT"};
        std::wstring cmd = util::quote((perl / L"perl" / L"bin" / L"perl.exe").wstring()) + L" " +
                           util::quote((run / L"7z2john.pl").wstring()) + L" " + util::quote(arch);
        pr = run_tool(cmd, run, ctx, env, remove);
    } else {
        *err = L"Cracking is only available for .rar, .zip and .7z archives.";
        return false;
    }
    if (ctx.cancelled() || pr.cancelled) {
        *err = L"Cancelled.";
        return false;
    }
    if (!pr.started) {
        *err = pr.error.empty() ? L"Could not start the hash tool." : pr.error;
        return false;
    }

    const std::string& out = pr.output;
    size_t pos = 0;
    while (pos <= out.size()) {
        size_t nl = out.find('\n', pos);
        if (nl == std::string::npos) nl = out.size();
        std::string line = out.substr(pos, nl - pos);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        if (line.size() > 20) {
            std::string low = util::to_lower(line);
            bool has_hash_sep = low.find(":$") != std::string::npos;
            bool has_marker = false;
            if (ext == ".rar") has_marker = low.find("$rar") != std::string::npos;
            else if (ext == ".zip") has_marker = low.find("$zip") != std::string::npos || low.find("$pkzip") != std::string::npos;
            else if (ext == ".7z") has_marker = low.find("$7z$") != std::string::npos;
            if (has_hash_sep && has_marker) hashes->push_back(line);
        }
        if (nl == out.size()) break;
        pos = nl + 1;
    }
    if (hashes->empty()) {
        std::string msg = "Could not create a password hash from this archive.";
        std::string hint = last_line(out);
        if (!hint.empty()) msg += " " + hint;
        *err = util::to_wide(msg);
        return false;
    }
    return true;
}

struct HashParts {
    std::string label;
    std::string pot_key;
    bool has_end_marker = false;
};

inline HashParts split_hash_line(const std::string& line, const std::string& ext) {
    HashParts hp;
    size_t sep = line.find(":$");
    if (sep == std::string::npos) return hp;
    hp.label = line.substr(0, sep);
    std::string cipher = line.substr(sep + 1);
    hp.pot_key = cipher;
    if (ext == ".zip") {
        std::string low = util::to_lower(cipher);
        for (const char* marker : {"$/zip2$", "$/pkzip2$", "$/pkzip$"}) {
            size_t pos = low.find(marker);
            if (pos != std::string::npos) {
                hp.pot_key = cipher.substr(0, pos + std::char_traits<char>::length(marker));
                hp.has_end_marker = true;
                break;
            }
        }
    }
    return hp;
}

inline std::string find_in_pot(const fs::path& pot, const std::vector<std::string>& keys) {
    std::ifstream in(pot, std::ios::binary);
    if (!in) return {};
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        for (const auto& cipher : keys) {
            if (cipher.empty()) continue;
            if (line.size() > cipher.size() && line.compare(0, cipher.size(), cipher) == 0 &&
                line[cipher.size()] == ':') {
                std::string pw = line.substr(cipher.size() + 1);
                if (!pw.empty()) return pw;
            }
            std::string mid = ":" + cipher + ":";
            size_t p = line.find(mid);
            if (p != std::string::npos) {
                std::string pw = line.substr(p + mid.size());
                if (!pw.empty()) return pw;
            }
        }
    }
    return {};
}

inline std::string find_with_show(const fs::path& run, const fs::path& hashfile, const std::vector<HashParts>& parts,
                                  const std::string& ext, const Context& ctx, bool* cancelled) {
    *cancelled = false;
    std::wstring cmd = util::quote((run / L"john.exe").wstring()) + L" --show " + util::quote(hashfile.wstring());
    auto pr = run_tool(cmd, run, ctx);
    if (ctx.cancelled() || pr.cancelled) {
        *cancelled = true;
        return {};
    }
    if (!pr.started) return {};
    const std::string& out = pr.output;
    size_t pos = 0;
    while (pos <= out.size()) {
        size_t nl = out.find('\n', pos);
        if (nl == std::string::npos) nl = out.size();
        std::string line = out.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        for (const auto& hp : parts) {
            if (hp.label.empty() || line.size() <= hp.label.size() + 1) continue;
            if (line.compare(0, hp.label.size(), hp.label) != 0) continue;
            if (line[hp.label.size()] != ':') continue;
            std::string rest = line.substr(hp.label.size() + 1);
            if (ext == ".zip" && !hp.has_end_marker) {
                size_t c = rest.find(':');
                if (c != std::string::npos) rest = rest.substr(0, c);
            }
            if (!rest.empty()) return rest;
        }
        if (nl == out.size()) break;
        pos = nl + 1;
    }
    return {};
}

}

inline Result crack_archive(const fs::path& archive, const std::atomic<bool>* cancel = nullptr,
                            const std::atomic<bool>* cancel2 = nullptr, std::atomic<int>* stage = nullptr) {
    using namespace detail;
    Result res;
    Context ctx{cancel, cancel2, stage};
    ctx.set(Stage::Preparing);

    std::string ext = util::to_lower(util::to_utf8(archive.extension().wstring()));
    if (ext != ".rar" && ext != ".zip" && ext != ".7z") {
        res.error = L"Cracking is only available for .rar, .zip and .7z archives.";
        return res;
    }
    std::error_code ec;
    if (!fs::is_regular_file(archive, ec)) {
        res.error = L"The archive file was not found.";
        return res;
    }

    fs::path cache = cache_dir();
    util::ensure_dir(cache);
    std::wstring err;
    fs::path run;
    if (!ensure_jtr(cache, ctx, &run, &err)) {
        res.cancelled = ctx.cancelled();
        res.error = err.empty() ? (res.cancelled ? L"Cancelled." : L"Could not prepare the cracking tools.") : err;
        return res;
    }
    if (ctx.cancelled()) {
        res.cancelled = true;
        res.error = L"Cancelled.";
        return res;
    }

    ctx.set(Stage::Hashing);
    std::vector<std::string> hashes;
    if (!make_hashes(archive, ext, run, cache, ctx, &hashes, &err)) {
        res.cancelled = ctx.cancelled();
        res.error = err.empty() ? (res.cancelled ? L"Cancelled." : L"Could not create a password hash.") : err;
        return res;
    }
    if (ctx.cancelled()) {
        res.cancelled = true;
        res.error = L"Cancelled.";
        return res;
    }

    fs::path work = cache / L"work";
    util::ensure_dir(work);
    fs::path hashfile = work / L"hash.txt";
    {
        std::ofstream f(hashfile, std::ios::binary | std::ios::trunc);
        if (!f) {
            res.error = L"Could not write the password hash file.";
            return res;
        }
        for (const auto& h : hashes) {
            f.write(h.data(), (std::streamsize)h.size());
            f.put('\n');
        }
    }

    for (const auto& entry : {L"john.rec", L"john.log", L"john.lst"}) fs::remove(run / entry, ec);
    {
        std::error_code lec;
        for (auto it = fs::directory_iterator(run, lec); !lec && it != fs::directory_iterator(); it.increment(lec)) {
            std::error_code fec;
            if (!it->is_regular_file(fec) || fec) continue;
            std::wstring name = it->path().filename().wstring();
            if (name.size() > 10 && name.rfind(L"john.", 0) == 0 && name.size() >= 4 &&
                name.compare(name.size() - 4, 4, L".rec") == 0) {
                std::error_code rec;
                fs::remove(it->path(), rec);
            }
        }
    }

    ctx.set(Stage::Cracking);
    std::wstring cmd = util::quote((run / L"john.exe").wstring()) + L" --wordlist=" +
                       util::quote((run / L"password.lst").wstring()) + L" --rules=single,all " +
                       util::quote(hashfile.wstring());
    auto pr = run_tool(cmd, run, ctx);
    if (ctx.cancelled() || pr.cancelled) {
        fs::remove(hashfile, ec);
        res.cancelled = true;
        res.error = L"Cancelled.";
        return res;
    }
    if (!pr.started) {
        fs::remove(hashfile, ec);
        res.error = pr.error.empty() ? L"Could not start John the Ripper." : pr.error;
        return res;
    }

    std::vector<HashParts> parts;
    std::vector<std::string> keys;
    for (const auto& h : hashes) {
        HashParts hp = split_hash_line(h, ext);
        if (!hp.pot_key.empty()) keys.push_back(hp.pot_key);
        parts.push_back(std::move(hp));
    }
    std::string found = find_in_pot(run / L"john.pot", keys);
    if (found.empty()) {
        bool cancelled = false;
        found = find_with_show(run, hashfile, parts, ext, ctx, &cancelled);
        if (cancelled) {
            fs::remove(hashfile, ec);
            res.cancelled = true;
            res.error = L"Cancelled.";
            return res;
        }
    }
    fs::remove(hashfile, ec);
    if (!found.empty()) {
        res.ok = true;
        res.password = found;
        ctx.set(Stage::Done);
        return res;
    }

    std::string low = util::to_lower(pr.output);
    if (low.find("no password hashes loaded") != std::string::npos ||
        low.find("unknown ciphertext") != std::string::npos ||
        low.find("no password hash loaded") != std::string::npos) {
        std::string hint = last_line(pr.output);
        res.error = L"John the Ripper could not load the password hash.";
        if (!hint.empty()) res.error += L" " + util::to_wide(hint);
        return res;
    }
    res.error = L"Password not found in the built-in wordlist. You can type it in manually.";
    return res;
}

}
