#include "package.h"
#include "crypto.h"
#include "project_builder.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <optional>
#include <regex>
#include <system_error>

namespace fs = std::filesystem;

namespace {

bool is_skipped_scan_dir(const std::wstring& name) {
    return _wcsicmp(name.c_str(), L".tester") == 0 || _wcsicmp(name.c_str(), L".git") == 0 ||
           _wcsicmp(name.c_str(), L".vs") == 0 || _wcsicmp(name.c_str(), L".vscode") == 0 ||
           _wcsicmp(name.c_str(), L".idea") == 0 || _wcsicmp(name.c_str(), L"node_modules") == 0 ||
           _wcsicmp(name.c_str(), L"bower_components") == 0;
}

std::string u8_to_string(const std::u8string& u8) {
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string rel_generic(const fs::path& p, const fs::path& root) {
    fs::path r = p.lexically_relative(root);
    if (r.empty()) return {};
    return u8_to_string(r.generic_u8string());
}

std::string sanitize_display_name(const std::string& raw) {
    std::string s = raw;
    for (char& c : s)
        if (c == '_') c = ' ';
    s = util::trim(s);
    if (s.empty()) s = "Package";
    return s;
}

bool path_is_within(const fs::path& child, const fs::path& parent) {
    std::error_code ec;
    fs::path c = fs::weakly_canonical(child, ec);
    if (ec) return false;
    fs::path p = fs::weakly_canonical(parent, ec);
    if (ec) return false;
    auto ci = c.begin();
    for (auto pi = p.begin(); pi != p.end(); ++pi, ++ci) {
        if (ci == c.end()) return false;
        if (_wcsicmp(ci->wstring().c_str(), pi->wstring().c_str()) != 0) return false;
    }
    return true;
}

bool copy_dir_filtered(const fs::path& src, const fs::path& dst, std::wstring* err,
                       const std::atomic<bool>* cancel = nullptr) {
    std::error_code ec;
    fs::create_directories(dst, ec);
    if (ec) {
        if (err) *err = L"Could not create destination folder: " + util::to_wide(ec.message());
        return false;
    }
    fs::recursive_directory_iterator it(src, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (cancel && cancel->load()) {
            if (err) *err = L"Cancelled.";
            return false;
        }
        std::error_code ec2;
        fs::path rel = it->path().lexically_relative(src);
        if (rel.empty()) continue;
        bool skip = false;
        for (const auto& part : rel) {
            std::wstring w = part.wstring();
            if (_wcsicmp(w.c_str(), L".tester") == 0) { skip = true; break; }
        }
        if (skip) {
            if (it->is_directory(ec2)) it.disable_recursion_pending();
            continue;
        }
        fs::path target = dst / rel;
        std::error_code e3;
        if (it->is_directory(ec2)) {
            fs::create_directories(target, e3);
        } else if (it->is_regular_file(ec2)) {
            fs::create_directories(target.parent_path(), e3);
            if (!e3) fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, e3);
        }
        if (e3) {
            if (err) *err = L"Could not copy \"" + rel.wstring() + L"\": " + util::to_wide(e3.message());
            return false;
        }
    }
    if (ec) {
        if (err) *err = L"Error scanning source folder: " + util::to_wide(ec.message());
        return false;
    }
    return true;
}

std::string read_head_bytes(const fs::path& file, size_t max_bytes) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return {};
    std::string s(max_bytes, '\0');
    f.read(s.data(), (std::streamsize)max_bytes);
    s.resize((size_t)f.gcount());
    return s;
}

std::string strip_comments_and_literals(const std::string& src) {
    std::string out;
    out.reserve(src.size());
    size_t i = 0, n = src.size();
    while (i < n) {
        char c = src[i];
        if (c == '/' && i + 1 < n && src[i + 1] == '/') {
            while (i < n && src[i] != '\n') { out += ' '; ++i; }
        } else if (c == '/' && i + 1 < n && src[i + 1] == '*') {
            out += "  ";
            i += 2;
            while (i < n) {
                if (src[i] == '*' && i + 1 < n && src[i + 1] == '/') { out += "  "; i += 2; break; }
                out += (src[i] == '\n') ? '\n' : ' ';
                ++i;
            }
        } else if (c == '"' || c == '\'') {
            char q = c;
            out += ' ';
            ++i;
            while (i < n) {
                if (src[i] == '\\' && i + 1 < n) { out += "  "; i += 2; continue; }
                if (src[i] == q) { out += ' '; ++i; break; }
                if (src[i] == '\n') { out += '\n'; ++i; break; }
                out += ' ';
                ++i;
            }
        } else {
            out += c;
            ++i;
        }
    }
    return out;
}

bool is_hard_vendored_dir_name(const std::string& s) {
    return s == "thirdparty" || s == "third_party" || s == "3rdparty" || s == "external" ||
           s == "externals" || s == "deps" || s == "vendor" || s == "node_modules" ||
           s == "bower_components" || s == "freetype-source" || s == "imgui" || s == "build" ||
           s == "out" || s == ".git" || s == ".vs" || s == ".tester";
}

bool text_has_main_symbol(const std::string& text) {
    static const std::regex re(
        R"(\b(?:int|auto|void)\s+(?:WINAPI\s+|APIENTRY\s+|CALLBACK\s+)?(?:w?WinMain|main)\s*\()");
    return std::regex_search(strip_comments_and_literals(text), re);
}

bool is_imgui_core_dir(const fs::path& dir) {
    return util::file_exists(dir / L"imgui.cpp") && util::file_exists(dir / L"imgui.h") &&
           util::file_exists(dir / L"imgui_draw.cpp") && util::file_exists(dir / L"imgui_widgets.cpp") &&
           util::file_exists(dir / L"imgui_internal.h");
}

std::string read_imgui_version(const fs::path& dir) {
    std::string head = read_head_bytes(dir / L"imgui.h", 128 * 1024);
    static const std::regex re(R"re(#define\s+IMGUI_VERSION\s+"([^"]+)")re");
    std::smatch m;
    if (std::regex_search(head, m, re)) return m[1].str();
    return {};
}

int parse_version_num(const std::string& v) {
    int a = 0, b = 0, c = 0;
    int n = sscanf_s(v.c_str(), "%d.%d.%d", &a, &b, &c);
    if (n < 2) return 0;
    return a * 10000 + b * 100 + c;
}

std::vector<std::string> split_rel_parts(const std::string& rel_low) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= rel_low.size()) {
        size_t slash = rel_low.find('/', start);
        parts.push_back(rel_low.substr(start, slash == std::string::npos ? std::string::npos : slash - start));
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return parts;
}

struct ImguiTreeInfo {
    fs::path dir;
    std::string rel;
    std::string version;
    int score = -1000000;
    int ver_num = 0;
    unsigned long long cpp_bytes = 0;
};

bool imgui_scan_skip_dir(const std::wstring& name) {
    if (is_skipped_scan_dir(name)) return true;
    std::string s = util::to_lower(util::to_utf8(name));
    return s == "build" || s == "out" || s == "bin" || s == "obj" || s == "intermediate" || s == "ipch" ||
           s == "x64" || s == "x86" || s == "debug" || s == "release" || s == "packages";
}

bool find_embedded_imgui(const fs::path& root, ImguiTreeInfo& best) {
    bool found = false;
    std::error_code ec;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_directory(e2)) continue;
        if (imgui_scan_skip_dir(it->path().filename().wstring())) {
            it.disable_recursion_pending();
            continue;
        }
        if (!is_imgui_core_dir(it->path())) continue;
        std::string rel = rel_generic(it->path(), root);
        it.disable_recursion_pending();
        if (rel.empty()) continue;
        auto parts = split_rel_parts(util::to_lower(rel));
        int score = 100 - (int)(parts.size() - 1) * 10;
        for (const auto& part : parts) {
            if (part.find("old") != std::string::npos || part.find("backup") != std::string::npos ||
                part == "bak" || part.find("copy") != std::string::npos ||
                part.find("deprecated") != std::string::npos) {
                score -= 300;
                break;
            }
        }
        for (const auto& part : parts) {
            if (part == "thirdparty" || part == "third_party" || part == "3rdparty" || part == "vendor" ||
                part == "external" || part == "externals" || part == "deps" || part == "libs") {
                score += 5;
                break;
            }
        }
        ImguiTreeInfo cand;
        cand.dir = it->path();
        cand.rel = rel;
        cand.version = read_imgui_version(cand.dir);
        cand.ver_num = parse_version_num(cand.version);
        std::error_code se;
        cand.cpp_bytes = fs::file_size(cand.dir / L"imgui.cpp", se);
        if (se) cand.cpp_bytes = 0;
        cand.score = score;
        bool better = !found || cand.score > best.score ||
                      (cand.score == best.score && cand.ver_num > best.ver_num) ||
                      (cand.score == best.score && cand.ver_num == best.ver_num && cand.cpp_bytes > best.cpp_bytes);
        if (better) {
            best = cand;
            found = true;
        }
    }
    return found;
}

bool is_imgui_top_file(const std::string& fname_low) {
    if (fname_low == "imgui.ini") return false;
    if (fname_low == "license.txt" || fname_low == "license") return true;
    return fname_low.rfind("imgui", 0) == 0 || fname_low.rfind("imstb_", 0) == 0 || fname_low.rfind("imconfig", 0) == 0;
}

bool is_imgui_dist_dir(const std::string& dname_low) {
    return dname_low == "backends" || dname_low == "misc" || dname_low == "examples" || dname_low == "docs";
}

bool copy_imgui_only(const fs::path& imgui_dir, const fs::path& dest, const std::atomic<bool>* cancel,
                     int* copied, std::wstring* err) {
    std::error_code ec;
    fs::create_directories(dest, ec);
    if (ec) {
        if (err) *err = L"Could not create the package folder: " + util::to_wide(ec.message());
        return false;
    }
    int count = 0;
    fs::recursive_directory_iterator it(imgui_dir, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (cancel && cancel->load()) {
            if (err) *err = L"Cancelled.";
            return false;
        }
        std::error_code e2;
        fs::path rel = it->path().lexically_relative(imgui_dir);
        if (rel.empty()) continue;
        std::vector<std::string> parts;
        for (const auto& part : rel) parts.push_back(util::to_lower(util::to_utf8(part.wstring())));
        bool skip = false;
        for (const auto& part : parts) {
            if (part == ".tester" || part == ".git" || part == ".vs" || part == "node_modules") {
                skip = true;
                break;
            }
        }
        if (skip) {
            if (it->is_directory(e2)) it.disable_recursion_pending();
            continue;
        }
        bool allowed = false;
        if (parts.size() > 1) {
            allowed = true;
        } else if (it->is_directory(e2)) {
            allowed = is_imgui_dist_dir(parts[0]);
        } else if (it->is_regular_file(e2)) {
            allowed = is_imgui_top_file(parts[0]);
        }
        if (!allowed) {
            if (it->is_directory(e2)) it.disable_recursion_pending();
            continue;
        }
        fs::path target = dest / rel;
        std::error_code e3;
        if (it->is_directory(e2)) {
            fs::create_directories(target, e3);
        } else if (it->is_regular_file(e2)) {
            fs::create_directories(target.parent_path(), e3);
            if (!e3) {
                fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, e3);
                if (!e3) ++count;
            }
        }
        if (e3) {
            if (err) *err = L"Could not copy \"" + rel.wstring() + L"\": " + util::to_wide(e3.message());
            return false;
        }
    }
    if (ec) {
        if (err) *err = L"Error while extracting Dear ImGui: " + util::to_wide(ec.message());
        return false;
    }
    if (copied) *copied = count;
    return count > 0;
}

bool main_path_has_utility_component(const std::string& rel_low) {
    for (const auto& part : split_rel_parts(rel_low)) {
        if (part == "misc" || part == "docs" || part == "doc" || part == "tools" || part == "tool" ||
            part == "scripts" || part == "script" || part == "tests" || part == "test" || part == "testing" ||
            part == "thirdparty" || part == "third_party" || part == "3rdparty" || part == "external" ||
            part == "externals" || part == "deps" || part == "vendor" || part == "node_modules" ||
            part == "bower_components" || part == "build" || part == "out" || part == "bin" || part == "obj" ||
            part == "intermediate")
            return true;
    }
    return false;
}

bool main_path_in_example_dir(const std::string& rel_low) {
    for (const auto& part : split_rel_parts(rel_low)) {
        if (part == "examples" || part == "example" || part.rfind("example_", 0) == 0) return true;
    }
    return false;
}

bool source_has_dllexport(const fs::path& file) {
    auto text = util::read_text(file);
    if (!text) return false;
    return text->find("__declspec(dllexport)") != std::string::npos ||
           text->find("__declspec( dllexport )") != std::string::npos;
}

bool write_wrapper(const fs::path& entry_abs, const fs::path& wrapper_path, std::wstring* err) {
    auto text = util::read_text(entry_abs);
    if (!text) {
        if (err) *err = L"Could not read source file: " + entry_abs.wstring();
        return false;
    }
    std::string src = *text;
    if (src.size() >= 3 && (unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF)
        src.erase(0, 3);

    std::vector<std::string> hoisted;
    std::vector<std::string> body;
    for (const auto& line : util::split_lines(src)) {
        size_t i = 0;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) i++;
        std::string rest = line.substr(i);
        if (rest.rfind("#include", 0) == 0) {
            hoisted.push_back(rest);
            body.push_back("");
        } else if (rest.rfind("#pragma", 0) == 0) {
            body.push_back("");
        } else {
            body.push_back(line);
        }
    }

    std::string out;
    out += "// Generated by ImGuiLens: snippet body wrapped as an exported function.\n";
    out += "#include \"imgui.h\"\n";
    out += "#include \"misc/cpp/imgui_stdlib.h\"\n";
    out += "#include <string>\n#include <vector>\n#include <cmath>\n#include <cstdint>\n#include <cstdio>\n#include <algorithm>\n#include <functional>\n";
    for (const auto& h : hoisted) {
        if (h.find("imgui.h") != std::string::npos) continue;
        if (h.find("imgui_stdlib.h") != std::string::npos) continue;
        out += h + "\n";
    }
    out += "extern \"C\" __declspec(dllexport) void imgui_lens_render()\n{\n";
    out += "#line 1 \"" + util::to_utf8(entry_abs.filename().wstring()) + "\"\n";
    for (const auto& l : body) {
        out += l;
        out += "\n";
    }
    out += "}\n";
    if (!util::write_text(wrapper_path, out)) {
        if (err) *err = L"Could not write wrapper: " + wrapper_path.wstring();
        return false;
    }
    return true;
}

int score_source(const Package& p, const std::string& rel) {
    std::string low = util::to_lower(rel);
    size_t slash = low.find_last_of('/');
    std::string base = (slash == std::string::npos) ? low : low.substr(slash + 1);
    int score = 0;
    if (low.find("snippet") != std::string::npos) score += 60;
    if (low.find("demo") != std::string::npos) score += 30;
    if (low.find("widget") != std::string::npos) score += 25;
    if (low.find("hello") != std::string::npos) score += 25;
    if (low.find("example") != std::string::npos) score += 20;
    if (base.find("main") != std::string::npos) score += 20;
    if (low.find("ui") != std::string::npos) score += 12;
    if (low.find("render") != std::string::npos) score += 10;
    score -= (int)(std::count(low.begin(), low.end(), '/') * 2);
    if (auto text = util::read_text(p.dir / util::path_from_utf8(rel))) {
        if (text->find("__declspec(dllexport)") != std::string::npos) score += 25;
        if (text->find("imgui.h") != std::string::npos) score += 15;
        if (text->find("imgui_impl_") != std::string::npos) score -= 80;
        if (text->find("WinMain") != std::string::npos) score -= 80;
        if (text->find("int main") != std::string::npos) score -= 40;
    }
    return score;
}

bool invoke_render_seh(void* fn) {
    using Fn = void (*)();
    __try {
        reinterpret_cast<Fn>(fn)();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}

bool is_skipped_package_dir(const std::wstring& name) { return is_skipped_scan_dir(name); }

AppModel::AppModel() = default;

AppModel::~AppModel() { stop_background(); }

fs::path AppModel::exe_dir() {
    std::wstring buf(MAX_PATH * 4, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), (DWORD)buf.size());
        if (n == 0) return fs::current_path();
        if (n < buf.size()) { buf.resize(n); break; }
        buf.resize(buf.size() * 2);
    }
    return fs::path(buf).parent_path();
}

fs::path AppModel::workspace_dir() { return exe_dir() / L"workspace"; }
fs::path AppModel::packages_dir() { return workspace_dir() / L"packages"; }
fs::path AppModel::meta_path(const Package& p) { return p.dir / L".tester" / L"package.meta"; }
fs::path AppModel::build_dir(const Package& p) { return p.dir / L".tester" / L"build"; }
fs::path AppModel::built_dll_path(const Package& p) const { return build_dir(p) / L"snippet.dll"; }
fs::path AppModel::project_exe_path(const Package& p) { return project_output_dir(p.dir) / L"app.exe"; }

fs::path AppModel::active_dll_path(const Package& p) const {
    if (p.project_mode) return project_exe_path(p);
    if (!p.sources.empty()) return built_dll_path(p);
    if (!p.dlls.empty()) return p.dir / util::path_from_utf8(p.dlls[0]);
    return {};
}

void AppModel::init() {
    tc_ = find_toolchain();
    tc_detail_ = tc_.detail;
    util::ensure_dir(packages_dir());

    std::error_code ec;
    std::vector<fs::path> dirs;
    for (auto it = fs::directory_iterator(packages_dir(), ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        if (!it->is_directory(e2)) continue;
        std::wstring name = it->path().filename().wstring();
        if (name.rfind(L".staging-", 0) == 0) continue;
        dirs.push_back(it->path());
    }
    std::sort(dirs.begin(), dirs.end());

    for (const auto& d : dirs) {
        Package tmp;
        tmp.dir = d;
        bool had_meta = util::file_exists(meta_path(tmp));
        bool has_content = had_meta;
        if (!has_content) {
            for (auto it = fs::recursive_directory_iterator(d, fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                std::error_code e2;
                if (it->is_directory(e2)) {
                    if (is_skipped_scan_dir(it->path().filename().wstring())) it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(e2)) continue;
                std::string ext = util::to_lower(util::to_utf8(it->path().extension().wstring()));
                if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".dll") { has_content = true; break; }
            }
            ec.clear();
        }
        if (!has_content) continue;
        add_package_from_dir(d, util::to_utf8(d.filename().wstring()));
    }
}

Package* AppModel::find(int id) {
    for (auto& p : packages_)
        if (p->id == id) return p.get();
    return nullptr;
}

Package* AppModel::add_package_from_dir(const fs::path& dir, const std::string& default_name, bool imgui_only,
                                        const std::string& imgui_from) {
    auto p = std::make_unique<Package>();
    p->id = next_id_++;
    p->dir = dir;
    p->folder = util::to_utf8(dir.filename().wstring());
    util::ensure_dir(dir / L".tester" / L"build");
    if (util::file_exists(meta_path(*p))) {
        load_meta(*p);
    } else {
        p->name = sanitize_display_name(default_name.empty() ? p->folder : default_name);
        p->version = "1.0.0";
    }
    if (imgui_only) {
        p->imgui_source = true;
        if (p->description.empty()) {
            p->description = "Dear ImGui source tree extracted automatically";
            p->description += imgui_from.empty() ? " (only Dear ImGui was kept)."
                                                 : " from " + imgui_from + " (only Dear ImGui was kept).";
        }
        if (p->tags.empty()) p->tags = "imgui, source";
    }
    rescan(*p);
    save_meta(*p);
    if (p->imgui_source) {
        p->state = PkgState::Ready;
        p->log = "Dear ImGui source library";
        if (!p->imgui_version.empty()) p->log += " " + p->imgui_version;
        p->log += ". Nothing to compile: this package only holds the Dear ImGui source tree.";
    } else if (p->project_mode && dll_is_fresh(*p)) {
        p->state = PkgState::Ready;
    }
    packages_.push_back(std::move(p));
    Package* added = packages_.back().get();
    return added;
}

AppModel::PreparedImport AppModel::prepare_import(const fs::path& input, const std::atomic<bool>* cancel,
                                                  const std::wstring& password) const {
    PreparedImport r;
    std::error_code ec;
    if (input.empty()) {
        r.error = L"Empty path.";
        return r;
    }
    fs::path abs = fs::absolute(input, ec).lexically_normal();
    if (ec || !fs::exists(abs, ec)) {
        r.error = L"Path does not exist: " + input.wstring();
        return r;
    }
    util::ensure_dir(packages_dir());

    bool is_dir = fs::is_directory(abs, ec);

    if (is_dir) {
        fs::path parent = abs.parent_path();
        std::wstring a = parent.wstring();
        std::wstring b = packages_dir().wstring();
        while (!a.empty() && (a.back() == L'\\' || a.back() == L'/')) a.pop_back();
        while (!b.empty() && (b.back() == L'\\' || b.back() == L'/')) b.pop_back();
        if (_wcsicmp(a.c_str(), b.c_str()) == 0) {
            r.ok = true;
            r.internal_folder = true;
            r.dest = abs;
            r.display_name = util::to_utf8(abs.filename().wstring());
            return r;
        }
        if (path_is_within(packages_dir(), abs)) {
            r.error = L"That folder contains the app workspace. Choose a subfolder or a specific file.";
            return r;
        }
    }

    std::string raw_label;
    if (is_dir) raw_label = util::to_utf8(abs.filename().wstring());
    else raw_label = util::to_utf8(abs.stem().wstring());
    if (raw_label.empty()) raw_label = "package";
    std::string base = util::sanitize_folder_name(raw_label);

    auto make_dest = [&](const std::string& stem) {
        std::string safe = util::sanitize_folder_name(stem);
        std::error_code e;
        fs::path d = packages_dir() / util::to_wide(safe);
        int n = 2;
        while (fs::exists(d, e)) {
            e.clear();
            d = packages_dir() / util::to_wide(safe + "-" + std::to_string(n++));
        }
        return d;
    };
    bool name_has_imgui = util::to_lower(base).find("imgui") != std::string::npos;

    if (is_dir) {
        ImguiTreeInfo tree;
        if (find_embedded_imgui(abs, tree)) {
            fs::path dest = make_dest(name_has_imgui ? base : base + "_imgui");
            std::wstring cerr;
            int copied = 0;
            if (!copy_imgui_only(tree.dir, dest, cancel, &copied, &cerr)) {
                std::error_code e2;
                fs::remove_all(dest, e2);
                r.error = cerr.empty() ? L"Could not extract the Dear ImGui source tree." : cerr;
                return r;
            }
            r.ok = true;
            r.dest = dest;
            r.display_name = name_has_imgui ? raw_label : raw_label + " (ImGui)";
            r.imgui_only = true;
            r.imgui_from = raw_label;
            return r;
        }
        fs::path dest = make_dest(base);
        std::wstring cerr;
        if (!copy_dir_filtered(abs, dest, &cerr, cancel)) {
            std::error_code e2;
            fs::remove_all(dest, e2);
            r.error = cerr;
            return r;
        }
        r.ok = true;
        r.dest = dest;
        r.display_name = raw_label;
        return r;
    }

    std::string ext = util::to_lower(util::to_utf8(abs.extension().wstring()));
    if (ext != ".zip" && ext != ".rar" && ext != ".7z" && ext != ".tar" && ext != ".gz" &&
        ext != ".tgz" && ext != ".bz2" && ext != ".xz") {
        r.error = L"Unsupported format: " + util::to_wide(ext) + L". Use a folder, .zip, .rar, or .7z.";
        return r;
    }

    fs::path staging = packages_dir() / util::to_wide(".staging-" + crypto::random_token());
    fs::remove_all(staging, ec);
    auto ex = archive::extract_archive(abs, staging, cancel, password);
    if (cancel && cancel->load()) {
        std::error_code e2;
        fs::remove_all(staging, e2);
        r.error = L"Cancelled.";
        return r;
    }
    if (!ex.ok) {
        std::error_code e2;
        fs::remove_all(staging, e2);
        if (ex.needs_password) {
            r.needs_password = true;
            r.wrong_password = !password.empty();
            r.error = ex.error;
            return r;
        }
        r.error = L"Could not extract the archive.";
        if (!ex.error.empty()) r.error += L"\n" + ex.error;
        return r;
    }

    fs::path root = staging;
    std::vector<fs::path> entries;
    for (auto it = fs::directory_iterator(staging, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
        entries.push_back(it->path());
    ec.clear();
    if (entries.size() == 1 && fs::is_directory(entries[0], ec)) root = entries[0];

    ImguiTreeInfo tree;
    if (find_embedded_imgui(root, tree)) {
        fs::path dest = make_dest(name_has_imgui ? base : base + "_imgui");
        std::wstring cerr;
        int copied = 0;
        if (!copy_imgui_only(tree.dir, dest, cancel, &copied, &cerr)) {
            std::error_code e2;
            fs::remove_all(staging, e2);
            std::error_code e3;
            fs::remove_all(dest, e3);
            r.error = cerr.empty() ? L"Could not extract the Dear ImGui source tree." : cerr;
            return r;
        }
        std::error_code e2;
        fs::remove_all(staging, e2);
        r.ok = true;
        r.dest = dest;
        r.display_name = name_has_imgui ? raw_label : raw_label + " (ImGui)";
        r.imgui_only = true;
        r.imgui_from = raw_label;
        return r;
    }

    fs::path dest = make_dest(base);
    fs::rename(root, dest, ec);
    if (ec) {
        ec.clear();
        std::wstring cerr;
        if (!copy_dir_filtered(root, dest, &cerr, cancel)) {
            std::error_code e2;
            fs::remove_all(staging, e2);
            fs::remove_all(dest, e2);
            r.error = L"Could not place the extracted content: " + cerr;
            return r;
        }
    }
    std::error_code e2;
    fs::remove_all(staging, e2);

    r.ok = true;
    r.dest = dest;
    r.display_name = base;
    return r;
}

ImportResult AppModel::register_import(const PreparedImport& prep) {
    ImportResult r;
    if (!prep.ok) {
        r.error = prep.error;
        return r;
    }
    if (prep.internal_folder) {
        for (auto& existing : packages_) {
            if (_wcsicmp(existing->dir.wstring().c_str(), prep.dest.wstring().c_str()) == 0) {
                r.ok = true;
                r.pkg_id = existing->id;
                return r;
            }
        }
    }
    Package* p = add_package_from_dir(prep.dest, prep.display_name, prep.imgui_only, prep.imgui_from);
    if (!p) {
        r.error = L"Could not register the package folder.";
        return r;
    }
    r.ok = true;
    r.pkg_id = p->id;
    return r;
}

ImportResult AppModel::import_source_file(const fs::path& file) {
    ImportResult r;
    std::error_code ec;
    fs::path abs = fs::absolute(file, ec).lexically_normal();
    if (ec || !util::file_exists(abs)) {
        r.error = L"File does not exist: " + file.wstring();
        return r;
    }
    util::ensure_dir(packages_dir());
    std::string base = util::sanitize_folder_name(util::to_utf8(abs.stem().wstring()));
    fs::path dest = packages_dir() / util::to_wide(base);
    int n = 2;
    while (fs::exists(dest, ec)) {
        ec.clear();
        dest = packages_dir() / util::to_wide(base + "-" + std::to_string(n++));
    }
    util::ensure_dir(dest);
    std::wstring fname = abs.filename().wstring();
    if (!fs::copy_file(abs, dest / fname, fs::copy_options::overwrite_existing, ec)) {
        r.error = L"Could not copy the example: " + util::to_wide(ec.message());
        return r;
    }
    Package* p = add_package_from_dir(dest, base);
    p->project_mode = false;
    p->imgui_source = false;
    p->entry = util::to_utf8(fname);
    p->entry_manual = true;
    p->raw_mode = detect_raw_mode(dest / fname);
    std::wstring merr;
    if (!save_meta(*p, &merr)) r.error = merr;
    r.ok = true;
    r.pkg_id = p->id;
    return r;
}

bool AppModel::remove_tree(const fs::path& dir, const std::atomic<bool>* cancel, std::wstring* err) {
    std::error_code ec;
    if (!fs::exists(dir, ec)) return true;
    std::vector<fs::path> entries;
    {
        std::error_code wec;
        fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, wec), end;
        for (; !wec && it != end; it.increment(wec)) {
            if (cancel && (entries.size() & 63) == 0 && cancel->load()) {
                if (err) *err = L"Cancelled.";
                return false;
            }
            entries.push_back(it->path());
        }
    }
    for (auto rit = entries.rbegin(); rit != entries.rend(); ++rit) {
        if (cancel && cancel->load()) {
            if (err) *err = L"Cancelled.";
            return false;
        }
        std::error_code re;
        fs::remove(*rit, re);
        if (re) {
            SetFileAttributesW(rit->c_str(), FILE_ATTRIBUTE_NORMAL);
            re.clear();
            fs::remove(*rit, re);
        }
        if (re) {
            if (err) *err = L"Could not delete " + rit->filename().wstring() + L": " + util::to_wide(re.message());
            return false;
        }
    }
    std::error_code re;
    fs::remove(dir, re);
    if (re) {
        SetFileAttributesW(dir.c_str(), FILE_ATTRIBUTE_NORMAL);
        re.clear();
        fs::remove(dir, re);
    }
    if (re) {
        if (err) *err = L"Could not delete the package folder: " + util::to_wide(re.message());
        return false;
    }
    return true;
}

bool AppModel::detach_package(int id) {
    for (auto it = packages_.begin(); it != packages_.end(); ++it) {
        if ((*it)->id == id) {
            packages_.erase(it);
            return true;
        }
    }
    return false;
}

void AppModel::load_meta(Package& p) {
    p.name = p.folder;
    p.author.clear();
    p.version = "1.0.0";
    p.description.clear();
    p.tags.clear();
    p.entry.clear();
    p.entry_manual = false;
    p.raw_mode = false;
    p.project_mode = false;
    p.imgui_source = false;
    p.imgui_version.clear();

    auto text = util::read_text(meta_path(p));
    if (!text) return;
    auto kv = util::parse_kv(*text);
    auto get = [&](const char* key, std::string& dst) {
        auto it = kv.find(key);
        if (it != kv.end()) dst = it->second;
    };
    get("name", p.name);
    get("author", p.author);
    get("version", p.version);
    get("description", p.description);
    get("tags", p.tags);
    get("entry", p.entry);
    p.entry_manual = kv["entry_manual"] == "1";
    p.raw_mode = kv["raw_mode"] == "1";
    p.project_mode = kv["project_mode"] == "1";
    p.imgui_source = kv["imgui_source"] == "1";
    if (p.name.empty()) p.name = p.folder;
    if (p.version.empty()) p.version = "1.0.0";
}

bool AppModel::save_meta(Package& p, std::wstring* err) {
    std::string text;
    text += "name=" + util::escape_value(p.name) + "\n";
    text += "author=" + util::escape_value(p.author) + "\n";
    text += "version=" + util::escape_value(p.version) + "\n";
    text += "description=" + util::escape_value(p.description) + "\n";
    text += "tags=" + util::escape_value(p.tags) + "\n";
    text += "entry=" + util::escape_value(p.entry) + "\n";
    text += "entry_manual=" + std::string(p.entry_manual ? "1" : "0") + "\n";
    text += "raw_mode=" + std::string(p.raw_mode ? "1" : "0") + "\n";
    text += "project_mode=" + std::string(p.project_mode ? "1" : "0") + "\n";
    text += "imgui_source=" + std::string(p.imgui_source ? "1" : "0") + "\n";
    if (!util::write_text(meta_path(p), text)) {
        if (err) *err = L"Could not write package.meta.";
        return false;
    }
    return true;
}

bool AppModel::detect_raw_mode(const fs::path& file) const {
    auto text = util::read_text(file);
    if (!text) return false;
    return text->find("ImGui::Begin(") != std::string::npos ||
           text->find("ImGui::ShowDemoWindow") != std::string::npos ||
           text->find("ImGui::BeginMainMenuBar") != std::string::npos ||
           text->find("ImGui::Begin(") != std::string::npos;
}

std::string AppModel::choose_entry(const Package& p) const {
    std::string best;
    int best_score = -1000000;
    for (const auto& rel : p.sources) {
        int s = score_source(p, rel);
        if (best.empty() || s > best_score) {
            best = rel;
            best_score = s;
        }
    }
    return best;
}

void AppModel::rescan(Package& p) {
    p.sources.clear();
    p.dlls.clear();
    p.imgui_version.clear();
    std::vector<std::string> project_dirs;
    std::vector<std::pair<std::string, int>> main_candidates;
    std::error_code ec;
    if (fs::is_directory(p.dir, ec)) {
        fs::recursive_directory_iterator it(p.dir, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (it->is_directory(e2)) {
                if (is_skipped_scan_dir(it->path().filename().wstring())) it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file(e2)) continue;
            std::string rel = rel_generic(it->path(), p.dir);
            if (rel.empty()) continue;
            std::string fname = util::to_lower(util::to_utf8(it->path().filename().wstring()));
            std::string ext = util::to_lower(util::to_utf8(it->path().extension().wstring()));
            if (ext == ".vcxproj" || fname == "cmakelists.txt") {
                size_t slash = rel.rfind('/');
                std::string dir = slash == std::string::npos ? std::string() : rel.substr(0, slash);
                if (std::find(project_dirs.begin(), project_dirs.end(), dir) == project_dirs.end())
                    project_dirs.push_back(dir);
            }
            if (ext == ".cpp" || ext == ".cc" || ext == ".cxx") {
                std::string head = read_head_bytes(it->path(), 128 * 1024);
                if (text_has_main_symbol(head)) {
                    int depth = (int)std::count(rel.begin(), rel.end(), '/') + 1;
                    int sc = 100 - depth * 10;
                    std::string low = util::to_lower(rel);
                    if (low.find("example") != std::string::npos) sc -= 60;
                    if (low.find("thirdparty") != std::string::npos || low.find("libs/") != std::string::npos) sc -= 15;
                    if (low.rfind("misc/", 0) == 0 || low.find("/misc/") != std::string::npos) sc -= 40;
                    if (low.rfind("docs/", 0) == 0 || low.find("/docs/") != std::string::npos) sc -= 40;
                    if (fname == "main.cpp") sc += 30;
                    if (head.find("imgui") != std::string::npos) sc += 20;
                    main_candidates.emplace_back(rel, sc);
                }
                if (fname.rfind("imgui", 0) == 0 || fname.rfind("imstb_", 0) == 0) continue;
                p.sources.push_back(rel);
            } else if (ext == ".dll") {
                p.dlls.push_back(rel);
            }
        }
    }
    std::sort(p.sources.begin(), p.sources.end());
    std::sort(p.dlls.begin(), p.dlls.end());

    bool root_imgui = util::file_exists(p.dir / L"imgui.cpp");
    auto dir_has_project = [&](const std::string& dir) {
        if (std::find(project_dirs.begin(), project_dirs.end(), dir) == project_dirs.end()) return false;
        if (dir.empty()) return true;
        bool has_example = false;
        size_t start = 0;
        while (start <= dir.size()) {
            size_t slash = dir.find('/', start);
            std::string part = dir.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
            if (is_hard_vendored_dir_name(part)) return false;
            if (part == "examples" || part == "example" || part.rfind("example_", 0) == 0) has_example = true;
            if (slash == std::string::npos) break;
            start = slash + 1;
        }
        return !has_example || root_imgui;
    };
    auto rel_dir_of = [](const std::string& rel) {
        size_t slash = rel.rfind('/');
        return slash == std::string::npos ? std::string() : rel.substr(0, slash);
    };
    std::string main_rel;
    int main_score = -1000000;
    for (const auto& c : main_candidates) {
        std::string dir = rel_dir_of(c.first);
        std::string low = util::to_lower(c.first);
        if (main_path_has_utility_component(low)) continue;
        bool has_proj = dir_has_project(dir);
        if (main_path_in_example_dir(low) && !has_proj) continue;
        int sc = c.second + (has_proj ? 200 : 0);
        if (main_rel.empty() || sc > main_score) {
            main_rel = c.first;
            main_score = sc;
        }
    }

    bool root_core = is_imgui_core_dir(p.dir);
    if (root_core) p.imgui_version = read_imgui_version(p.dir);

    if (p.imgui_source || (root_core && main_rel.empty())) {
        p.imgui_source = true;
        p.project_mode = false;
        p.entry.clear();
        p.entry_manual = false;
        p.raw_mode = false;
        p.sources.clear();
        p.dlls.clear();
        p.has_built_dll = false;
        return;
    }

    p.project_mode = !main_rel.empty();
    if (p.project_mode) {
        if (p.entry != main_rel) {
            p.entry = main_rel;
            p.entry_manual = false;
        }
        p.raw_mode = false;
    } else {
        bool entry_valid = !p.entry.empty() &&
                           std::find(p.sources.begin(), p.sources.end(), p.entry) != p.sources.end();
        if (!entry_valid || !p.entry_manual) {
            std::string pick = choose_entry(p);
            if (!pick.empty() && pick != p.entry) {
                p.entry = pick;
                p.raw_mode = detect_raw_mode(p.dir / util::path_from_utf8(p.entry));
            } else if (pick.empty()) {
                p.entry.clear();
            }
            p.entry_manual = false;
        }
    }
    p.has_built_dll = util::file_exists(built_dll_path(p));
}

bool AppModel::rename_folder(Package& p, const std::string& new_name, std::wstring* err) {
    std::wstring why;
    if (!util::is_valid_folder_name(new_name, &why)) {
        if (err) *err = why;
        return false;
    }
    if (new_name == p.folder) return true;
    fs::path dest = packages_dir() / util::to_wide(new_name);
    std::error_code ec;
    if (fs::exists(dest, ec)) {
        if (err) *err = L"A folder with that name already exists in workspace/packages.";
        return false;
    }
    bool was_loaded = p.module != nullptr;
    unload_dll(p);
    fs::rename(p.dir, dest, ec);
    if (ec) {
        if (err) *err = L"Could not rename the folder: " + util::to_wide(ec.message());
        if (was_loaded) load_dll(p);
        return false;
    }
    p.folder = new_name;
    p.dir = dest;
    p.fresh_known = false;
    p.has_built_dll = util::file_exists(built_dll_path(p));
    if (was_loaded) {
        std::wstring e2;
        if (!load_dll(p, &e2)) {
            p.state = PkgState::Error;
            p.log = util::to_utf8(e2);
        }
    }
    return true;
}

void AppModel::start_bg_worker() {
    if (bg_thread_.joinable()) return;
    bg_thread_ = std::thread([this]() { bg_worker(); });
}

void AppModel::post_background(std::function<void()> work, std::function<void()> ui_done) {
    start_bg_worker();
    {
        std::lock_guard<std::mutex> lk(bg_mu_);
        bg_queue_.emplace_back(std::move(work), std::move(ui_done));
    }
    bg_cv_.notify_one();
}

void AppModel::bg_worker() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        std::pair<std::function<void()>, std::function<void()>> task;
        {
            std::unique_lock<std::mutex> lk(bg_mu_);
            bg_cv_.wait(lk, [&]() { return bg_stop_ || !bg_queue_.empty(); });
            if (bg_stop_) return;
            task = std::move(bg_queue_.front());
            bg_queue_.pop_front();
            bg_cancel_.store(false);
        }
        if (task.first) task.first();
        {
            std::lock_guard<std::mutex> lk(bg_mu_);
            if (bg_stop_) return;
            if (task.second) bg_done_.push_back(std::move(task.second));
        }
    }
}

void AppModel::stop_background() {
    {
        std::lock_guard<std::mutex> lk(bg_mu_);
        bg_stop_ = true;
        bg_cancel_.store(true);
        bg_queue_.clear();
        bg_done_.clear();
    }
    bg_cv_.notify_all();
    if (bg_thread_.joinable()) bg_thread_.join();
}

void AppModel::poll_background() {
    std::vector<std::function<void()>> callbacks;
    {
        std::lock_guard<std::mutex> lk(bg_mu_);
        if (!bg_done_.empty()) callbacks.swap(bg_done_);
    }
    for (auto& cb : callbacks)
        if (cb) cb();
}

bool AppModel::dll_is_fresh(const Package& p) const {
    const double now = (double)GetTickCount64() / 1000.0;
    if (p.fresh_known && now >= p.fresh_at && (now - p.fresh_at) < 3.0) return p.fresh_value;

    bool fresh = false;
    if (p.project_mode) {
        fs::path exe = project_exe_path(p);
        std::error_code ec;
        if (fs::exists(exe, ec)) {
            auto exe_t = fs::last_write_time(exe, ec);
            if (!ec) {
                fresh = true;
                std::error_code wec;
                fs::recursive_directory_iterator it(p.dir, fs::directory_options::skip_permission_denied, wec), end;
                for (; !wec && it != end; it.increment(wec)) {
                    std::error_code e2;
                    if (it->is_directory(e2)) {
                        if (is_skipped_scan_dir(it->path().filename().wstring())) it.disable_recursion_pending();
                        continue;
                    }
                    if (!it->is_regular_file(e2)) continue;
                    auto t = fs::last_write_time(it->path(), e2);
                    if (!e2 && t > exe_t) { fresh = false; break; }
                }
            }
        }
    } else if (p.sources.empty()) {
        fresh = !p.dlls.empty();
    } else {
        fs::path dll = built_dll_path(p);
        std::error_code ec;
        if (fs::exists(dll, ec)) {
            auto dll_t = fs::last_write_time(dll, ec);
            if (!ec) {
                fresh = true;
                auto newer = [&](const fs::path& f) {
                    std::error_code e2;
                    auto t = fs::last_write_time(f, e2);
                    return !e2 && t > dll_t;
                };
                for (const auto& s : p.sources)
                    if (newer(p.dir / util::path_from_utf8(s))) { fresh = false; break; }
            }
        }
    }
    p.fresh_value = fresh;
    p.fresh_known = true;
    p.fresh_at = now;
    return fresh;
}

void AppModel::invalidate_fresh(const Package& p) const { p.fresh_known = false; }

bool AppModel::load_dll(Package& p, std::wstring* err) {
    unload_dll(p);
    if (p.project_mode) {
        if (err) *err = L"Full projects run as a standalone .exe, not as a DLL.";
        return false;
    }
    fs::path dll = active_dll_path(p);
    if (dll.empty()) {
        if (err) *err = L"The package has no .cpp source code and no DLL.";
        return false;
    }
    if (!util::file_exists(dll)) {
        if (err) *err = L"No built DLL yet (" + dll.filename().wstring() + L").";
        return false;
    }
    HMODULE mod = LoadLibraryW(dll.wstring().c_str());
    if (!mod) {
        if (err) *err = L"LoadLibrary failed for " + dll.filename().wstring() + L" (code " + std::to_wstring(GetLastError()) + L").";
        return false;
    }
    static const char* candidates[] = {
        "imgui_lens_render", "imgui_tester_render", "render", "render_ui", "draw_ui", "RenderUI", "imgui_render", "Render", "Draw", "ui"
    };
    FARPROC fn = nullptr;
    for (const char* name : candidates) {
        fn = GetProcAddress(mod, name);
        if (fn) break;
    }
    if (!fn) {
        FreeLibrary(mod);
        if (err) *err = L"The DLL does not export any recognized function (use: extern \"C\" __declspec(dllexport) void render() or imgui_lens_render()).";
        return false;
    }
    p.module = mod;
    p.render_fn = (void*)fn;
    p.state = PkgState::Ready;
    p.crashed = false;
    return true;
}

void AppModel::unload_dll(Package& p) {
    if (p.module) {
        FreeLibrary((HMODULE)p.module);
        p.module = nullptr;
        p.render_fn = nullptr;
    }
    if (p.state == PkgState::Ready) p.state = PkgState::Idle;
}

bool AppModel::call_render(Package& p) {
    if (!p.module || !p.render_fn) return true;
    if (!invoke_render_seh(p.render_fn)) {
        p.crashed = true;
        p.state = PkgState::Error;
        p.visible = true;
        p.log = "The snippet threw an exception during rendering (access violation or other). The DLL was unloaded.\n";
        unload_dll(p);
        return false;
    }
    return true;
}

BuildInput AppModel::make_build_input(const Package& p) const {
    BuildInput in;
    in.pkg_id = p.id;
    in.pkg_dir = p.dir;
    in.entry_path = p.dir / util::path_from_utf8(p.entry);
    in.snippet_mode = !source_has_dllexport(in.entry_path);
    for (const auto& s : p.sources) {
        if (s == p.entry) continue;
        in.extra_sources.push_back(p.dir / util::path_from_utf8(s));
    }
    return in;
}

bool package_uses_wrapper(const Package& p) {
    if (p.entry.empty()) return true;
    return !source_has_dllexport(p.dir / util::path_from_utf8(p.entry));
}

CompileResult run_package_build(const Toolchain& tc,
                                const BuildInput& in,
                                const fs::path& imgui_include_dir,
                                const fs::path& imgui_lib_dir,
                                std::atomic<bool>* cancel) {
    CompileResult fail;
    fs::path bdir = in.pkg_dir / L".tester" / L"build";
    std::error_code ec;
    fs::create_directories(bdir, ec);
    if (!fs::is_directory(bdir, ec)) {
        fail.error = L"Could not create the build folder: " + bdir.wstring();
        return fail;
    }
    if (!fs::is_regular_file(in.entry_path, ec)) {
        fail.error = L"Entry source file does not exist: " + in.entry_path.wstring();
        return fail;
    }

    fs::path dll = bdir / L"snippet.dll";
    fs::remove(dll, ec);
    fs::remove(bdir / L"snippet.lib", ec);
    fs::remove(bdir / L"snippet.exp", ec);
    ec.clear();
    for (auto it = fs::directory_iterator(bdir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        if (it->path().extension() == L".obj") fs::remove(it->path(), e2);
    }
    ec.clear();

    std::vector<fs::path> sources;
    std::vector<fs::path> extra_includes;
    extra_includes.push_back(in.pkg_dir);
    extra_includes.push_back(in.entry_path.parent_path());

    fs::path primary = in.entry_path;
    if (in.snippet_mode) {
        fs::path wrapper = bdir / L"wrapper.cpp";
        std::wstring werr;
        if (!write_wrapper(in.entry_path, wrapper, &werr)) {
            fail.error = werr;
            return fail;
        }
        primary = wrapper;
    }
    sources.push_back(primary);
    for (const auto& s : in.extra_sources) sources.push_back(s);

    CompileResult res = compile_sources(tc, sources, dll, bdir, imgui_include_dir, imgui_lib_dir, cancel, extra_includes);
    if (!res.ok && !res.cancelled && !in.extra_sources.empty()) {
        CompileResult single = compile_sources(tc, {primary}, dll, bdir, imgui_include_dir, imgui_lib_dir, cancel, extra_includes);
        if (single.ok) {
            single.seconds = res.seconds + single.seconds;
            single.log = "Warning: skipped " + std::to_string(in.extra_sources.size()) +
                         " additional .cpp file(s) because the joint build failed.\n" + single.log;
            return single;
        }
    }
    return res;
}
