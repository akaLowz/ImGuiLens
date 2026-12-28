#include "project_builder.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string lower_ascii(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string trim_ascii(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring widen_ascii(const std::string& s) {
    return std::wstring(s.begin(), s.end());
}

std::string narrow_ascii(const std::wstring& w) {
    std::string s;
    s.reserve(w.size());
    for (wchar_t c : w) s.push_back(c < 128 ? (char)c : '?');
    return s;
}

std::wstring wquote(const std::wstring& s) { return L"\"" + s + L"\""; }

std::string read_head(const fs::path& p, size_t max_bytes) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::string s(max_bytes, '\0');
    f.read(s.data(), (std::streamsize)max_bytes);
    s.resize((size_t)f.gcount());
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        s.erase(0, 3);
    return s;
}

bool is_dir(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

bool is_file(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

bool same_path(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    fs::path ca = fs::weakly_canonical(a, ec);
    if (ec) ca = a.lexically_normal();
    fs::path cb = fs::weakly_canonical(b, ec);
    if (ec) cb = b.lexically_normal();
    return _wcsicmp(ca.c_str(), cb.c_str()) == 0;
}

std::string ext_lower(const fs::path& p) {
    return lower_ascii(narrow_ascii(p.extension().wstring()));
}

bool is_source_ext(const std::string& ext) {
    return ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".c++";
}

fs::path resolve_rel(const fs::path& base, const std::string& rel) {
    fs::path p = fs::path(widen_ascii(rel));
    if (p.is_relative()) p = base / p;
    std::error_code ec;
    fs::path n = fs::weakly_canonical(p, ec);
    return ec ? p.lexically_normal() : n;
}

bool contains_unknown_var(const std::string& s) {
    return s.find("$(") != std::string::npos || s.find("${") != std::string::npos ||
           s.find("$<") != std::string::npos || s.find("%(") != std::string::npos;
}

void add_unique_path(std::vector<fs::path>& v, const fs::path& p) {
    for (const auto& e : v)
        if (same_path(e, p)) return;
    v.push_back(p);
}

void add_unique_str(std::vector<std::string>& v, const std::string& s, bool case_insensitive) {
    for (const auto& e : v) {
        if (case_insensitive ? (_stricmp(e.c_str(), s.c_str()) == 0) : (e == s)) return;
    }
    v.push_back(s);
}

struct ProjectSpec {
    fs::path vcxproj;
    bool from_cmake = false;
    bool parsed_sources = false;
    bool subsystem_windows = true;
    std::string entry_symbol;
    std::vector<fs::path> sources;
    std::vector<fs::path> include_dirs;
    std::vector<fs::path> lib_dirs;
    std::vector<std::string> defines;
    std::vector<std::string> link_libs;
};

std::vector<std::string> read_whole_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        s.erase(0, 3);
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t nl = s.find('\n', pos);
        if (nl == std::string::npos) { lines.push_back(s.substr(pos)); break; }
        lines.push_back(s.substr(pos, nl - pos));
        pos = nl + 1;
    }
    return lines;
}

std::string read_text_all(const fs::path& p) {
    auto lines = read_whole_file(p);
    std::string out;
    for (auto& l : lines) { out += l; out += '\n'; }
    return out;
}

std::vector<std::string> xml_tag_values(const std::string& text, const std::string& tag) {
    std::vector<std::string> out;
    std::regex re("<" + tag + R"(\b[^>]*>([^<]*)</)" + tag + ">", std::regex::icase);
    for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end; ++it)
        out.push_back(trim_ascii((*it)[1].str()));
    return out;
}

bool is_skipped_dir(const std::wstring& w) {
    std::string s = lower_ascii(narrow_ascii(w));
    return s == ".tester" || s == ".git" || s == ".vs" || s == "node_modules" || s == "bower_components";
}

std::string subst_vcx(std::string s, const fs::path& proj_dir, const fs::path& solution_dir) {
    auto replace_all = [&](const std::string& from, const std::string& to) {
        size_t pos = 0;
        while ((pos = s.find(from, pos)) != std::string::npos) {
            s.replace(pos, from.size(), to);
            pos += to.size();
        }
    };
    replace_all("$(ProjectDir)", proj_dir.generic_string() + "/");
    replace_all("$(MSBuildProjectDirectory)", proj_dir.generic_string());
    replace_all("$(SolutionDir)", solution_dir.generic_string() + "/");
    replace_all("$(Configuration)", "Release");
    replace_all("$(Platform)", "x64");
    return s;
}

std::string replace_ci(std::string s, const std::string& from, const std::string& to) {
    size_t pos = 0;
    while (pos + from.size() <= s.size()) {
        if (_strnicmp(s.c_str() + pos, from.c_str(), from.size()) == 0) {
            s.replace(pos, from.size(), to);
            pos += to.size();
        } else {
            ++pos;
        }
    }
    return s;
}

std::vector<std::string> split_ci(const std::string& s, const std::string& sep) {
    std::vector<std::string> out;
    size_t start = 0, pos = 0;
    while (pos + sep.size() <= s.size()) {
        if (_strnicmp(s.c_str() + pos, sep.c_str(), sep.size()) == 0) {
            out.push_back(s.substr(start, pos - start));
            pos += sep.size();
            start = pos;
        } else {
            ++pos;
        }
    }
    out.push_back(s.substr(start));
    return out;
}

std::string clean_operand(std::string s) {
    for (;;) {
        size_t a = 0, b = s.size();
        while (a < b && (std::isspace((unsigned char)s[a]) || s[a] == '(')) ++a;
        while (b > a && (std::isspace((unsigned char)s[b - 1]) || s[b - 1] == ')')) --b;
        s = s.substr(a, b - a);
        if (s.size() >= 2 && ((s.front() == '\'' && s.back() == '\'') || (s.front() == '"' && s.back() == '"'))) {
            s = s.substr(1, s.size() - 2);
            continue;
        }
        break;
    }
    return s;
}

bool eval_condition_atom(const std::string& atom) {
    std::string a = trim_ascii(atom);
    size_t pos = a.find("==");
    bool neq = false;
    if (pos == std::string::npos) {
        pos = a.find("!=");
        neq = true;
    }
    if (pos == std::string::npos) return true;
    std::string lhs = clean_operand(a.substr(0, pos));
    std::string rhs = clean_operand(a.substr(pos + 2));
    bool eq = _stricmp(lhs.c_str(), rhs.c_str()) == 0;
    return neq ? !eq : eq;
}

bool eval_vcx_condition(const std::string& cond) {
    std::string c = replace_ci(cond, "$(Configuration)", "Release");
    c = replace_ci(c, "$(Platform)", "x64");
    for (const auto& or_part : split_ci(c, " or ")) {
        bool all = true;
        for (const auto& and_part : split_ci(or_part, " and ")) {
            if (!eval_condition_atom(and_part)) {
                all = false;
                break;
            }
        }
        if (all) return true;
    }
    return false;
}

std::string filter_vcx_config(const std::string& text) {
    std::string out = text;
    static const std::regex cond_re(R"re(Condition\s*=\s*"([^"]*)")re", std::regex::icase);
    for (const char* tag : {"PropertyGroup", "ItemDefinitionGroup", "ItemGroup"}) {
        std::string open = std::string("<") + tag;
        std::string close = std::string("</") + tag + ">";
        size_t pos = 0;
        while (pos < out.size()) {
            size_t found = std::string::npos;
            for (size_t i = pos; i + open.size() < out.size(); ++i) {
                if (_strnicmp(out.c_str() + i, open.c_str(), open.size()) == 0 &&
                    (std::isspace((unsigned char)out[i + open.size()]) || out[i + open.size()] == '>')) {
                    found = i;
                    break;
                }
            }
            if (found == std::string::npos) break;
            size_t gt = out.find('>', found);
            if (gt == std::string::npos) break;
            std::string attrs = out.substr(found + open.size(), gt - found - open.size());
            bool self_closing = gt > found && out[gt - 1] == '/';
            size_t after_open = gt + 1;
            size_t close_pos = std::string::npos;
            if (!self_closing) {
                for (size_t i = after_open; i + close.size() <= out.size(); ++i) {
                    if (_strnicmp(out.c_str() + i, close.c_str(), close.size()) == 0) {
                        close_pos = i;
                        break;
                    }
                }
            }
            std::smatch m;
            bool has_cond = std::regex_search(attrs, m, cond_re);
            std::string cond = has_cond ? m[1].str() : std::string();
            if (has_cond && !eval_vcx_condition(cond)) {
                size_t end = self_closing ? after_open : (close_pos == std::string::npos ? out.size() : close_pos + close.size());
                out.erase(found, end - found);
                pos = found;
            } else if (self_closing) {
                pos = after_open;
            } else if (close_pos != std::string::npos) {
                pos = close_pos + close.size();
            } else {
                pos = after_open;
            }
        }
    }
    return out;
}

fs::path find_solution_dir(const fs::path& vcx, const fs::path& pkg_dir) {
    std::error_code ec;
    fs::path proj_dir = vcx.parent_path();
    fs::path pkg_norm = fs::weakly_canonical(pkg_dir, ec);
    if (ec) pkg_norm = pkg_dir.lexically_normal();
    fs::path cur = proj_dir;
    for (;;) {
        ec.clear();
        bool has_sln = false;
        for (auto it = fs::directory_iterator(cur, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code e2;
            if (it->is_regular_file(e2) && ext_lower(it->path()) == ".sln") { has_sln = true; break; }
        }
        if (has_sln) return cur;
        fs::path norm = fs::weakly_canonical(cur, ec);
        if (ec) norm = cur.lexically_normal();
        if (_wcsicmp(norm.c_str(), pkg_norm.c_str()) == 0) break;
        fs::path parent = cur.parent_path();
        if (parent.empty() || parent == cur) break;
        cur = parent;
    }
    return proj_dir;
}

std::vector<std::string> split_semi(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == ';') {
            out.push_back(trim_ascii(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(trim_ascii(cur));
    return out;
}

std::map<std::string, fs::path> collect_pkg_libs(const fs::path& pkg_dir, std::vector<fs::path>* all_libs) {
    std::map<std::string, fs::path> by_stem;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(pkg_dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (it->is_directory(e2)) {
            if (is_skipped_dir(it->path().filename().wstring())) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(e2)) continue;
        if (ext_lower(it->path()) == ".lib") {
            if (all_libs) all_libs->push_back(it->path());
            std::string stem = lower_ascii(narrow_ascii(it->path().stem().wstring()));
            if (!by_stem.count(stem)) by_stem[stem] = it->path();
        }
    }
    return by_stem;
}

bool is_dxsdk_root(const fs::path& root) {
    return is_dir(root / L"Include") && is_file(root / L"Include" / L"D3DX11.h") &&
           is_dir(root / L"Lib" / L"x64") && is_file(root / L"Lib" / L"x64" / L"d3dx11.lib");
}

fs::path find_dxsdk_root(const fs::path& pkg_dir) {
    for (const wchar_t* rel : {L"dxsdk", L"thirdparty\\dxsdk", L"third_party\\dxsdk", L"3rdparty\\dxsdk",
                               L"deps\\dxsdk", L"SDK", L"sdk"}) {
        fs::path p = pkg_dir / rel;
        if (is_dxsdk_root(p)) return p;
    }
    wchar_t envbuf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"DXSDK_DIR", envbuf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        fs::path p(envbuf);
        if (is_dxsdk_root(p)) return p;
    }
    std::vector<fs::path> roots;
    roots.push_back(pkg_dir);
    std::error_code ec;
    fs::path parent = pkg_dir.parent_path();
    if (is_dir(parent)) {
        std::vector<fs::path> siblings;
        for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (!it->is_directory(e2)) continue;
            std::wstring name = it->path().filename().wstring();
            if (!name.empty() && name[0] == L'.') continue;
            if (same_path(it->path(), pkg_dir)) continue;
            siblings.push_back(it->path());
        }
        std::sort(siblings.begin(), siblings.end());
        for (const auto& s : siblings) roots.push_back(s);
    }
    for (const auto& root : roots) {
        std::error_code wec;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, wec), end;
        for (; !wec && it != end; it.increment(wec)) {
            std::error_code e2;
            if (!it->is_directory(e2)) continue;
            std::string name = lower_ascii(narrow_ascii(it->path().filename().wstring()));
            if (is_skipped_dir(it->path().filename().wstring()) || name == "bin" || name == "obj" ||
                name == "release" || name == "debug" || name == "packages" || name == "node_modules") {
                it.disable_recursion_pending();
                continue;
            }
            if (name == "dxsdk" && is_dxsdk_root(it->path())) return it->path();
        }
    }
    return {};
}

bool source_uses_d3dx(const fs::path& source) {
    std::string head = read_head(source, 128 * 1024);
    if (head.empty()) return false;
    std::string low = lower_ascii(head);
    return low.find("d3dx11.h") != std::string::npos || low.find("d3dx10.h") != std::string::npos ||
           low.find("d3dx9.h") != std::string::npos;
}

bool project_uses_d3dx(const std::vector<fs::path>& sources, const std::vector<fs::path>& include_dirs,
                       const fs::path& entry_path) {
    std::vector<fs::path> dirs;
    if (!entry_path.empty()) dirs.push_back(entry_path.parent_path());
    for (const auto& s : sources) {
        if (source_uses_d3dx(s)) return true;
        dirs.push_back(s.parent_path());
    }
    for (const auto& d : include_dirs) dirs.push_back(d);
    for (const auto& dir : dirs) {
        std::error_code ec;
        unsigned seen = 0;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end && seen < 400; it.increment(ec)) {
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            std::string ext = ext_lower(it->path());
            if (ext != ".h" && ext != ".hpp" && ext != ".hxx" && ext != ".inl") continue;
            ++seen;
            if (source_uses_d3dx(it->path())) return true;
        }
    }
    return false;
}

bool parse_vcxproj(const fs::path& vcx, const fs::path& pkg_dir, ProjectSpec& spec) {
    std::string raw = read_text_all(vcx);
    if (raw.empty()) return false;
    std::string text = filter_vcx_config(raw);
    fs::path proj_dir = vcx.parent_path();
    fs::path solution_dir = find_solution_dir(vcx, pkg_dir);

    std::regex re_cl(R"RE(<ClCompile\s+Include\s*=\s*"([^"]+)"\s*/?>)RE", std::regex::icase);
    for (std::sregex_iterator it(text.begin(), text.end(), re_cl), end; it != end; ++it) {
        std::string rel = subst_vcx((*it)[1].str(), proj_dir, solution_dir);
        if (contains_unknown_var(rel)) continue;
        fs::path p = resolve_rel(proj_dir, rel);
        if (is_file(p) && is_source_ext(ext_lower(p))) add_unique_path(spec.sources, p);
    }

    std::regex re_lib(R"RE(<Library\s+Include\s*=\s*"([^"]+)"\s*/?>)RE", std::regex::icase);
    for (std::sregex_iterator it(text.begin(), text.end(), re_lib), end; it != end; ++it) {
        std::string rel = subst_vcx((*it)[1].str(), proj_dir, solution_dir);
        if (contains_unknown_var(rel)) continue;
        fs::path p = resolve_rel(proj_dir, rel);
        if (is_file(p)) add_unique_str(spec.link_libs, p.generic_string(), true);
    }

    for (const auto& val : xml_tag_values(text, "PreprocessorDefinitions")) {
        for (const auto& raw : split_semi(val)) {
            if (raw.empty() || raw[0] == '%' || raw.find("$(") != std::string::npos) continue;
            std::string d = raw;
            if (d.rfind("/D", 0) == 0) d.erase(0, 2);
            if (d.empty()) continue;
            std::string up = lower_ascii(d);
            if (up == "_debug" || up == "debug") continue;
            add_unique_str(spec.defines, d, false);
        }
    }

    auto add_include_values = [&](const std::vector<std::string>& values) {
        for (const auto& val : values) {
            for (const auto& raw : split_semi(val)) {
                if (raw.empty() || raw[0] == '%') continue;
                std::string sub = subst_vcx(raw, proj_dir, solution_dir);
                if (contains_unknown_var(sub)) continue;
                fs::path p = resolve_rel(proj_dir, sub);
                if (is_dir(p)) add_unique_path(spec.include_dirs, p);
            }
        }
    };
    add_include_values(xml_tag_values(text, "AdditionalIncludeDirectories"));
    add_include_values(xml_tag_values(text, "IncludePath"));

    for (const auto& val : xml_tag_values(text, "AdditionalDependencies")) {
        for (const auto& raw : split_semi(val)) {
            if (raw.empty() || raw[0] == '%') continue;
            std::string sub = subst_vcx(raw, proj_dir, solution_dir);
            if (contains_unknown_var(sub)) continue;
            fs::path p = resolve_rel(proj_dir, sub);
            if (is_file(p)) {
                add_unique_str(spec.link_libs, p.generic_string(), true);
            } else {
                std::string low = lower_ascii(sub);
                if (low.size() > 4 && low.substr(low.size() - 4) == ".lib") add_unique_str(spec.link_libs, sub, true);
            }
        }
    }

    auto add_lib_dir_values = [&](const std::vector<std::string>& values) {
        for (const auto& val : values) {
            for (const auto& raw : split_semi(val)) {
                if (raw.empty() || raw[0] == '%') continue;
                std::string sub = subst_vcx(raw, proj_dir, solution_dir);
                if (contains_unknown_var(sub)) continue;
                fs::path p = resolve_rel(proj_dir, sub);
                if (is_dir(p)) add_unique_path(spec.lib_dirs, p);
            }
        }
    };
    add_lib_dir_values(xml_tag_values(text, "AdditionalLibraryDirectories"));
    add_lib_dir_values(xml_tag_values(text, "LibraryPath"));

    for (const auto& val : xml_tag_values(text, "SubSystem")) {
        std::string low = lower_ascii(val);
        if (low == "windows") spec.subsystem_windows = true;
        else if (low == "console") spec.subsystem_windows = false;
    }
    for (const auto& val : xml_tag_values(text, "EntryPointSymbol")) {
        if (!val.empty() && val.find("$(") == std::string::npos) spec.entry_symbol = val;
    }

    if (!spec.sources.empty()) spec.parsed_sources = true;
    return true;
}

bool is_hard_vendored_component(const std::wstring& w) {
    std::string s = lower_ascii(narrow_ascii(w));
    return s == "thirdparty" || s == "third_party" || s == "3rdparty" || s == "external" ||
           s == "externals" || s == "deps" || s == "vendor" || s == "node_modules" || s == "bower_components" ||
           s == "freetype-source" || s == "imgui" || s == ".git" || s == ".vs" || s == ".tester" ||
           s == "build" || s == "out";
}

int project_file_tier(const fs::path& pkg_dir, const fs::path& file) {
    std::error_code ec;
    fs::path rel = fs::relative(file.parent_path(), pkg_dir, ec);
    if (ec) return 3;
    int tier = 3;
    for (const auto& part : rel) {
        std::wstring w = part.wstring();
        if (is_hard_vendored_component(w)) return 1;
        std::string s = lower_ascii(narrow_ascii(w));
        if (tier == 3 && (s == "examples" || s == "example" || s.rfind("example_", 0) == 0)) tier = 2;
    }
    return tier;
}
std::vector<std::string> tokenize_cmake_args(const std::string& inner) {
    std::vector<std::string> out;
    std::string cur;
    bool in_quotes = false;
    bool have = false;
    for (size_t i = 0; i < inner.size(); ++i) {
        char c = inner[i];
        if (c == '"') { in_quotes = !in_quotes; have = true; continue; }
        if (!in_quotes && std::isspace((unsigned char)c)) {
            if (have) { out.push_back(cur); cur.clear(); have = false; }
            continue;
        }
        cur += c;
        have = true;
    }
    if (have) out.push_back(cur);
    return out;
}

struct CmakeCmd {
    std::string name;
    std::vector<std::string> args;
};

std::vector<CmakeCmd> parse_cmake_commands(const std::string& text) {
    std::string clean;
    clean.reserve(text.size());
    bool in_str = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '"' && (i == 0 || text[i - 1] != '\\')) in_str = !in_str;
        if (!in_str && c == '#') {
            while (i < text.size() && text[i] != '\n') ++i;
            if (i < text.size()) clean += '\n';
            continue;
        }
        clean += c;
    }
    std::vector<CmakeCmd> cmds;
    size_t i = 0, n = clean.size();
    while (i < n) {
        if (std::isalpha((unsigned char)clean[i]) || clean[i] == '_') {
            size_t s = i;
            while (i < n && (std::isalnum((unsigned char)clean[i]) || clean[i] == '_')) ++i;
            std::string name = lower_ascii(clean.substr(s, i - s));
            size_t j = i;
            while (j < n && std::isspace((unsigned char)clean[j])) ++j;
            if (j < n && clean[j] == '(') {
                size_t k = j + 1;
                int depth = 1;
                bool q = false;
                std::string inner;
                for (; k < n && depth > 0; ++k) {
                    char c = clean[k];
                    if (c == '"' && (k == 0 || clean[k - 1] != '\\')) q = !q;
                    if (!q) {
                        if (c == '(') depth++;
                        else if (c == ')') {
                            depth--;
                            if (depth == 0) break;
                        }
                    }
                    inner += c;
                }
                cmds.push_back({name, tokenize_cmake_args(inner)});
                i = k + 1;
                continue;
            }
            continue;
        }
        ++i;
    }
    return cmds;
}

std::string subst_cmake(const std::string& token, const std::map<std::string, std::string>& vars) {
    std::string s = token;
    for (int pass = 0; pass < 8; ++pass) {
        size_t p = s.find("${");
        if (p == std::string::npos) break;
        size_t e = s.find('}', p + 2);
        if (e == std::string::npos) break;
        std::string name = s.substr(p + 2, e - p - 2);
        auto it = vars.find(name);
        if (it == vars.end()) {
            break;
        }
        s.replace(p, e - p + 1, it->second);
    }
    return s;
}

std::vector<std::string> expand_cmake_token(const std::string& token, const std::map<std::string, std::string>& vars) {
    std::string sub = subst_cmake(token, vars);
    std::vector<std::string> out;
    if (sub.find("${") != std::string::npos) return out;
    if (sub.find("$<") != std::string::npos) return out;
    for (const auto& part : split_semi(sub)) {
        if (!part.empty()) out.push_back(part);
    }
    return out;
}

bool is_cmake_keyword(const std::string& t) {
    static const char* kws[] = {"PRIVATE", "PUBLIC", "INTERFACE", "SYSTEM", "BEFORE", "AFTER", "WIN32",
                                "MACOSX_BUNDLE", "EXCLUDE_FROM_ALL", "IMPORTED", "ALIAS", "GLOBAL", "STATIC",
                                "SHARED", "MODULE", "OBJECT", "IMPORTED_LOCATION", "DEBUG", "OPTIMIZED",
                                "GENERAL", "CONFIGURE_DEPENDS"};
    std::string up = t;
    for (char& c : up) c = (char)std::toupper((unsigned char)c);
    for (const char* k : kws)
        if (up == k) return true;
    return false;
}

void parse_cmake(const fs::path& cmake_file, const fs::path& pkg_dir, ProjectSpec& spec,
                 const std::map<std::string, fs::path>& pkg_libs) {
    spec.from_cmake = true;
    std::string text = read_text_all(cmake_file);
    auto cmds = parse_cmake_commands(text);
    fs::path cmake_dir = cmake_file.parent_path();

    std::map<std::string, std::string> vars;
    auto dir_str = [](const fs::path& p) { return p.generic_string(); };
    vars["CMAKE_SOURCE_DIR"] = dir_str(pkg_dir);
    vars["CMAKE_CURRENT_SOURCE_DIR"] = dir_str(cmake_dir);
    vars["CMAKE_CURRENT_LIST_DIR"] = dir_str(cmake_dir);
    vars["PROJECT_SOURCE_DIR"] = dir_str(cmake_dir);
    vars["CMAKE_BINARY_DIR"] = dir_str(pkg_dir / ".tester" / "project");
    vars["PROJECT_NAME"] = "app";

    std::set<std::string> known_targets;
    std::vector<std::string> raw_link_libs;
    std::vector<std::string> raw_defines;
    std::vector<std::string> raw_includes;

    for (const auto& cmd : cmds) {
        const auto& a = cmd.args;
        if (a.empty()) continue;
        if (cmd.name == "set" && a.size() >= 2) {
            std::string val;
            for (size_t i = 1; i < a.size(); ++i) {
                if (i > 1) val += ';';
                val += subst_cmake(a[i], vars);
            }
            vars[a[0]] = val;
        } else if (cmd.name == "list" && a.size() >= 3 && lower_ascii(a[0]) == "append") {
            std::string add;
            for (size_t i = 2; i < a.size(); ++i) {
                for (const auto& part : expand_cmake_token(a[i], vars)) {
                    if (!add.empty()) add += ';';
                    add += part;
                }
            }
            auto& v = vars[a[1]];
            if (!v.empty() && !add.empty()) v += ';';
            v += add;
        } else if (cmd.name == "add_library") {
            std::string t = subst_cmake(a[0], vars);
            if (t.find("${") == std::string::npos) known_targets.insert(t);
        } else if (cmd.name == "add_executable") {
            for (size_t i = 1; i < a.size(); ++i) {
                if (i == 1) continue;
                if (is_cmake_keyword(a[i])) continue;
                for (const auto& tok : expand_cmake_token(a[i], vars)) {
                    if (is_cmake_keyword(tok)) continue;
                    std::string ext = ext_lower(fs::path(widen_ascii(tok)));
                    if (!is_source_ext(ext)) continue;
                    fs::path p = resolve_rel(cmake_dir, tok);
                    if (is_file(p)) add_unique_path(spec.sources, p);
                }
            }
        } else if (cmd.name == "target_include_directories" || cmd.name == "include_directories") {
            size_t start = (cmd.name == "target_include_directories") ? 1 : 0;
            for (size_t i = start; i < a.size(); ++i) {
                if (is_cmake_keyword(a[i])) continue;
                for (const auto& tok : expand_cmake_token(a[i], vars)) {
                    if (is_cmake_keyword(tok)) continue;
                    raw_includes.push_back(tok);
                }
            }
        } else if (cmd.name == "target_compile_definitions" || cmd.name == "add_compile_definitions" ||
                   cmd.name == "add_definitions" || cmd.name == "target_compile_options") {
            size_t start = (cmd.name == "target_compile_definitions" || cmd.name == "target_compile_options") ? 1 : 0;
            for (size_t i = start; i < a.size(); ++i) {
                if (is_cmake_keyword(a[i])) continue;
                for (const auto& tok : expand_cmake_token(a[i], vars)) {
                    std::string d = tok;
                    if (cmd.name == "target_compile_options") {
                        if (d.rfind("/D", 0) == 0) d.erase(0, 2);
                        else if (d.rfind("-D", 0) == 0) d.erase(0, 2);
                        else continue;
                    } else {
                        if (d.rfind("-D", 0) == 0) d.erase(0, 2);
                        else if (d.rfind("/D", 0) == 0) d.erase(0, 2);
                    }
                    if (!d.empty()) raw_defines.push_back(d);
                }
            }
        } else if (cmd.name == "target_link_libraries") {
            for (size_t i = 1; i < a.size(); ++i) {
                if (is_cmake_keyword(a[i])) continue;
                for (const auto& tok : expand_cmake_token(a[i], vars)) {
                    if (is_cmake_keyword(tok)) continue;
                    raw_link_libs.push_back(tok);
                }
            }
        }
    }

    for (const auto& inc : raw_includes) {
        fs::path p = resolve_rel(cmake_dir, inc);
        if (is_dir(p)) add_unique_path(spec.include_dirs, p);
    }
    for (const auto& d : raw_defines) {
        std::string up = lower_ascii(d);
        if (up == "_debug" || up == "debug" || d.find('$') != std::string::npos) continue;
        add_unique_str(spec.defines, d, false);
    }
    for (const auto& lib : raw_link_libs) {
        if (lib.find("::") != std::string::npos) continue;
        std::string low = lower_ascii(lib);
        fs::path direct = resolve_rel(cmake_dir, lib);
        if (is_file(direct)) {
            add_unique_str(spec.link_libs, direct.generic_string(), true);
            continue;
        }
        if (low.size() > 4 && low.substr(low.size() - 4) == ".lib") {
            add_unique_str(spec.link_libs, lib, true);
            continue;
        }
        auto it = pkg_libs.find(low);
        if (it != pkg_libs.end()) {
            add_unique_str(spec.link_libs, it->second.generic_string(), true);
        } else if (!known_targets.count(lib)) {
            add_unique_str(spec.link_libs, lib + ".lib", true);
        }
    }

    if (!spec.sources.empty()) spec.parsed_sources = true;
}

const std::regex& main_symbol_regex() {
    static const std::regex re(R"(\b(?:int|auto|void)\s+(?:WINAPI\s+|APIENTRY\s+|CALLBACK\s+)?(?:w?WinMain|main)\s*\()");
    return re;
}

bool contains_main_symbol(const std::string& head) {
    return std::regex_search(head, main_symbol_regex());
}

bool contains_imgui_header(const std::string& head) {
    return head.find("imgui.h") != std::string::npos || head.find("imgui_impl_") != std::string::npos;
}

bool path_has_component(const fs::path& rel, const char* name) {
    std::string want = lower_ascii(name);
    for (const auto& part : rel) {
        if (lower_ascii(narrow_ascii(part.wstring())) == want) return true;
    }
    return false;
}

bool is_example_component(const std::wstring& w) {
    std::string s = lower_ascii(narrow_ascii(w));
    return s == "examples" || s == "example" || s.rfind("example_", 0) == 0 || s == "docs" || s == ".git";
}

void discover_generic(const fs::path& pkg_dir, const fs::path& entry_path, bool sources_needed,
                      ProjectSpec& spec, std::vector<fs::path>& header_dirs, std::vector<fs::path>& all_libs) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(pkg_dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (it->is_directory(e2)) {
            if (is_skipped_dir(it->path().filename().wstring())) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(e2)) continue;
        fs::path p = it->path();
        std::string ext = ext_lower(p);
        if (ext == ".h" || ext == ".hpp" || ext == ".hxx" || ext == ".inl") {
            fs::path rel = fs::relative(p.parent_path(), pkg_dir, e2);
            bool skip = false;
            if (!e2) {
                for (const auto& part : rel)
                    if (is_example_component(part.wstring())) { skip = true; break; }
            }
            if (!skip) add_unique_path(header_dirs, p.parent_path());
        } else if (ext == ".lib") {
            if (sources_needed) add_unique_path(all_libs, p);
        } else if (sources_needed && is_source_ext(ext)) {
            if (!same_path(p, entry_path)) {
                std::string head = read_head(p, 128 * 1024);
                if (contains_main_symbol(head)) continue;
            }
            add_unique_path(spec.sources, p);
        }
    }
    if (!spec.sources.empty()) spec.parsed_sources = true;
}

std::vector<std::string> detect_missing_font_symbols(const std::string& log) {
    std::vector<std::string> out;
    for (const char* name : {"inter", "icons"}) {
        std::regex re(std::string("unresolved external symbol") + "[^\\r\\n]*\\b" + name + "\\b");
        if (std::regex_search(log, re)) out.push_back(name);
    }
    return out;
}

bool write_font_stub(const fs::path& stub_path, const std::vector<std::string>& symbols) {
    std::string src;
    src += "// Generated by ImGuiLens: the package does not include the font data\n";
    src += "// (fonts_data.cpp). They are loaded from a system TTF font.\n";
    src += "#include <vector>\n#include <fstream>\n#include <iterator>\n";
    src += "namespace {\n";
    src += "std::vector<unsigned char> tester_load_system_font() {\n";
    src += "    const char* candidates[] = {\"C:\\\\Windows\\\\Fonts\\\\segoeui.ttf\", \"C:\\\\Windows\\\\Fonts\\\\arial.ttf\", "
           "\"C:\\\\Windows\\\\Fonts\\\\tahoma.ttf\"};\n";
    src += "    for (const char* path : candidates) {\n";
    src += "        std::ifstream f(path, std::ios::binary);\n";
    src += "        if (!f) continue;\n";
    src += "        std::vector<unsigned char> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());\n";
    src += "        if (!data.empty()) return data;\n";
    src += "    }\n";
    src += "    return {};\n";
    src += "}\n";
    src += "}  // namespace\n";
    for (const auto& s : symbols)
        src += "std::vector<unsigned char> " + s + " = tester_load_system_font();\n";
    std::ofstream f(stub_path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(src.data(), (std::streamsize)src.size());
    return (bool)f;
}

std::wstring make_command(const Toolchain& tc, const ProjectSpec& spec, const std::vector<fs::path>& sources,
                          const fs::path& exe_path, const fs::path& obj_dir, const std::string& entry_head) {
    std::wstring cmd = wquote(tc.cl_exe);
    cmd += L" /nologo /std:c++20 /EHsc /MT /Od /utf-8 /bigobj /MP /w /Zc:ternary-";
    cmd += L" /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DIMGUI_DEFINE_MATH_OPERATORS";
    cmd += L" /D_CRT_SECURE_NO_WARNINGS /D_SCL_SECURE_NO_WARNINGS";

    std::vector<std::string> defines;
    add_unique_str(defines, "UNICODE", true);
    add_unique_str(defines, "_UNICODE", true);
    add_unique_str(defines, "WIN32_LEAN_AND_MEAN", true);
    add_unique_str(defines, "IMGUI_DEFINE_MATH_OPERATORS", true);
    add_unique_str(defines, "_CRT_SECURE_NO_WARNINGS", true);
    add_unique_str(defines, "_SCL_SECURE_NO_WARNINGS", true);
    std::vector<std::string> extra_defs;
    for (const auto& d : spec.defines) add_unique_str(extra_defs, d, true);
    std::vector<std::string> only_extra;
    for (const auto& d : extra_defs) {
        bool base = false;
        for (const auto& b : defines)
            if (_stricmp(b.c_str(), d.c_str()) == 0) { base = true; break; }
        if (!base) only_extra.push_back(d);
    }
    for (const auto& d : only_extra) cmd += L" /D" + widen_ascii(d);

    auto add_inc = [&](const fs::path& p) {
        if (!is_dir(p)) return;
        cmd += L" /I" + wquote(p.wstring());
    };
    for (const auto& inc : spec.include_dirs) add_inc(inc);

    for (const auto& src : sources) cmd += L" " + wquote(src.wstring());
    cmd += L" /Fe:" + wquote(exe_path.wstring());
    cmd += L" /Fo:" + wquote((obj_dir.wstring() + L"\\\\"));
    cmd += L" /Fd:" + wquote((obj_dir / L"app.pdb").wstring());

    cmd += L" /link";
    cmd += spec.subsystem_windows ? L" /SUBSYSTEM:WINDOWS" : L" /SUBSYSTEM:CONSOLE";
    if (!spec.entry_symbol.empty()) {
        cmd += L" /ENTRY:" + widen_ascii(spec.entry_symbol);
    } else if (spec.subsystem_windows) {
        bool has_w = entry_head.find("wWinMain") != std::string::npos;
        bool has_a = entry_head.find("WinMain") != std::string::npos;
        if (!has_w && !has_a) cmd += L" /ENTRY:mainCRTStartup";
    }
    for (const auto& d : spec.lib_dirs) {
        if (is_dir(d)) cmd += L" /LIBPATH:" + wquote(d.wstring());
    }

    std::vector<std::string> libs;
    for (const auto& l : spec.link_libs) add_unique_str(libs, l, true);
    for (const char* sys : {"d3d11.lib", "dxgi.lib", "d3dcompiler.lib", "dcomp.lib", "dwmapi.lib", "d2d1.lib",
                            "dwrite.lib", "user32.lib", "gdi32.lib", "shell32.lib", "ole32.lib", "oleaut32.lib",
                            "uuid.lib", "advapi32.lib", "comdlg32.lib", "winmm.lib", "shlwapi.lib", "imm32.lib",
                            "windowscodecs.lib"}) {
        bool exists_same = false;
        for (const auto& l : libs) {
            fs::path lp(widen_ascii(l));
            if (_wcsicmp(lp.filename().wstring().c_str(), widen_ascii(sys).c_str()) == 0) { exists_same = true; break; }
        }
        if (!exists_same) libs.push_back(sys);
    }
    for (const auto& l : libs) {
        fs::path lp(widen_ascii(l));
        if (lp.is_absolute() || l.find('\\') != std::string::npos || l.find('/') != std::string::npos)
            cmd += L" " + wquote(lp.wstring());
        else
            cmd += L" " + widen_ascii(l);
    }
    return cmd;
}

}

fs::path project_output_dir(const fs::path& pkg_dir) { return pkg_dir / L".tester" / L"project"; }
fs::path project_exe_path(const fs::path& pkg_dir) { return project_output_dir(pkg_dir) / L"app.exe"; }

CompileResult run_project_build(const Toolchain& tc,
                                const fs::path& pkg_dir,
                                const fs::path& entry_path,
                                std::atomic<bool>* cancel) {
    CompileResult res;
    auto t0 = std::chrono::steady_clock::now();

    if (!tc.valid) {
        res.error = tc.detail.empty() ? L"Invalid toolchain." : tc.detail;
        return res;
    }
    if (cancel && cancel->load()) {
        res.cancelled = true;
        return res;
    }
    fs::path proj_dir = project_output_dir(pkg_dir);
    fs::path obj_dir = proj_dir / L"obj";
    fs::path exe_path = proj_dir / L"app.exe";
    std::error_code ec;
    fs::create_directories(obj_dir, ec);
    if (!is_dir(proj_dir) || !is_dir(obj_dir)) {
        res.error = L"Could not create the project build folder: " + proj_dir.wstring();
        return res;
    }

    fs::remove(exe_path, ec);
    fs::remove(proj_dir / L"app.pdb", ec);
    fs::remove(proj_dir / L"gen_fonts_data.cpp", ec);
    ec.clear();
    for (fs::directory_iterator it(obj_dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (it->path().extension() == L".obj" || it->path().extension() == L".pdb") fs::remove(it->path(), e2);
    }
    fs::remove_all(proj_dir / L"msbuild_out", ec);
    ec.clear();
    fs::remove_all(proj_dir / L"msbuild_obj", ec);
    ec.clear();

    ProjectSpec spec;
    fs::path best_vcx, best_cmake;
    size_t best_vcx_depth = (size_t)-1, best_cmake_depth = (size_t)-1;
    int best_vcx_tier = 0, best_cmake_tier = 0;
    for (fs::recursive_directory_iterator it(pkg_dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (it->is_directory(e2)) {
            if (is_skipped_dir(it->path().filename().wstring())) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(e2)) continue;
        fs::path rel = fs::relative(it->path(), pkg_dir, e2);
        size_t depth = e2 ? 1000 : (size_t)std::distance(rel.begin(), rel.end());
        std::string ext = ext_lower(it->path());
        std::string fn = lower_ascii(narrow_ascii(it->path().filename().wstring()));
        if (ext != ".vcxproj" && fn != "cmakelists.txt") continue;
        int tier = project_file_tier(pkg_dir, it->path());
        if (tier <= 0) continue;
        if (ext == ".vcxproj" && (tier > best_vcx_tier || (tier == best_vcx_tier && depth < best_vcx_depth))) {
            best_vcx = it->path();
            best_vcx_depth = depth;
            best_vcx_tier = tier;
        }
        if (fn == "cmakelists.txt" && (tier > best_cmake_tier || (tier == best_cmake_tier && depth < best_cmake_depth))) {
            best_cmake = it->path();
            best_cmake_depth = depth;
            best_cmake_tier = tier;
        }
    }

    std::vector<fs::path> all_libs;
    auto pkg_libs = collect_pkg_libs(pkg_dir, &all_libs);

    auto try_vcx = [&]() {
        if (best_vcx.empty() || spec.parsed_sources) return;
        ProjectSpec vs;
        vs.vcxproj = best_vcx;
        parse_vcxproj(best_vcx, pkg_dir, vs);
        if (vs.parsed_sources) {
            spec = std::move(vs);
        }
    };
    auto try_cmake = [&]() {
        if (best_cmake.empty() || spec.parsed_sources) return;
        ProjectSpec cm;
        parse_cmake(best_cmake, pkg_dir, cm, pkg_libs);
        if (cm.parsed_sources) {
            spec.sources = cm.sources;
            spec.parsed_sources = true;
            spec.subsystem_windows = cm.subsystem_windows;
            spec.entry_symbol = cm.entry_symbol;
            for (const auto& d : cm.defines) add_unique_str(spec.defines, d, false);
            for (const auto& i : cm.include_dirs) add_unique_path(spec.include_dirs, i);
            for (const auto& i : cm.lib_dirs) add_unique_path(spec.lib_dirs, i);
            for (const auto& l : cm.link_libs) add_unique_str(spec.link_libs, l, true);
        }
    };
    if (!best_vcx.empty() && (best_cmake.empty() || best_vcx_tier >= best_cmake_tier)) {
        try_vcx();
        try_cmake();
    } else {
        try_cmake();
        try_vcx();
    }

    for (auto& l : spec.link_libs) {
        fs::path lp(widen_ascii(l));
        if (lp.is_absolute()) continue;
        std::string want = lower_ascii(narrow_ascii(lp.filename().wstring()));
        const fs::path* pick = nullptr;
        int pick_score = -100;
        for (const auto& cand : all_libs) {
            if (lower_ascii(narrow_ascii(cand.filename().wstring())) != want) continue;
            std::string path_low = lower_ascii(cand.generic_string());
            int score = 0;
            if (path_low.find("/x64/") != std::string::npos || path_low.find("/lib/x64/") != std::string::npos) score += 2;
            if (path_low.find("/x86/") != std::string::npos || path_low.find("/lib/x86/") != std::string::npos) score -= 2;
            if (!pick || score > pick_score) { pick = &cand; pick_score = score; }
        }
        if (pick) l = pick->generic_string();
    }

    std::vector<fs::path> header_dirs;
    if (!entry_path.empty()) add_unique_path(spec.include_dirs, entry_path.parent_path());
    add_unique_path(spec.include_dirs, pkg_dir);
    discover_generic(pkg_dir, entry_path, !spec.parsed_sources, spec, header_dirs, all_libs);
    for (const auto& l : all_libs) {
        std::string s = l.generic_string();
        bool present = false;
        for (const auto& e : spec.link_libs) {
            fs::path ep(widen_ascii(e));
            if (ep.filename() == l.filename()) { present = true; break; }
        }
        if (!present) add_unique_str(spec.link_libs, s, true);
    }

    std::vector<fs::path> all_includes = spec.include_dirs;
    for (const auto& d : header_dirs) add_unique_path(all_includes, d);
    spec.include_dirs = all_includes;

    if (project_uses_d3dx(spec.sources, spec.include_dirs, entry_path)) {
        fs::path dx = find_dxsdk_root(pkg_dir);
        if (!dx.empty()) {
            add_unique_path(spec.include_dirs, dx / L"Include");
            add_unique_path(spec.lib_dirs, dx / L"Lib" / L"x64");
            add_unique_str(spec.link_libs, "d3dx11.lib", true);
        }
    }

    if (spec.sources.empty()) {
        res.error = L"No .cpp files were found in the project.";
        return res;
    }

    bool entry_in = false;
    if (!entry_path.empty()) {
        for (const auto& s : spec.sources)
            if (same_path(s, entry_path)) { entry_in = true; break; }
        if (!entry_in && is_file(entry_path)) spec.sources.insert(spec.sources.begin(), entry_path);
    }
    {
        bool mentions_fonts_data = false;
        for (const auto& s : spec.sources) {
            if (read_head(s, 128 * 1024).find("fonts_data") != std::string::npos) {
                mentions_fonts_data = true;
                break;
            }
        }
        if (mentions_fonts_data) {
            bool have_header = is_file(pkg_dir / L"fonts_data.h");
            for (const auto& dir : spec.include_dirs)
                if (is_file(dir / L"fonts_data.h")) { have_header = true; break; }
            if (!have_header) {
                fs::path gen_dir = proj_dir / L"gen_include";
                std::error_code ge;
                fs::create_directories(gen_dir, ge);
                std::string hdr =
                    "#pragma once\n"
                    "#include <vector>\n\n"
                    "extern std::vector<unsigned char> icons;\n"
                    "extern std::vector<unsigned char> inter;\n";
                std::ofstream hf(gen_dir / L"fonts_data.h", std::ios::binary | std::ios::trunc);
                if (hf) {
                    hf.write(hdr.data(), (std::streamsize)hdr.size());
                    hf.close();
                }
                spec.include_dirs.insert(spec.include_dirs.begin(), gen_dir);
                fs::path stub = proj_dir / L"gen_fonts_data.cpp";
                if (write_font_stub(stub, {"inter", "icons"})) spec.sources.push_back(stub);
            }
        }
    }

    std::sort(spec.sources.begin(), spec.sources.end(),
              [](const fs::path& a, const fs::path& b) { return _wcsicmp(a.wstring().c_str(), b.wstring().c_str()) < 0; });

    std::string entry_head = read_head(entry_path, 64 * 1024);
    if (entry_head.empty() && !spec.sources.empty()) entry_head = read_head(spec.sources.front(), 64 * 1024);
    if (spec.vcxproj.empty() && entry_head.find("WinMain") == std::string::npos)
        spec.subsystem_windows = true;

    std::vector<std::pair<std::wstring, std::wstring>> env;
    env.push_back({L"INCLUDE", tc.include_dirs});
    env.push_back({L"LIB", tc.lib_dirs});
    {
        DWORD n = GetEnvironmentVariableW(L"PATH", nullptr, 0);
        std::wstring path(n ? n - 1 : 0, L'\0');
        if (n > 1) GetEnvironmentVariableW(L"PATH", path.data(), n);
        env.push_back({L"PATH", tc.bin_dir + L";" + path});
    }
    env.push_back({L"VSLANG", L"1033"});

    auto run_cl = [&](const std::vector<fs::path>& sources) -> ProcessResult {
        std::wstring cmd = make_command(tc, spec, sources, exe_path, obj_dir, entry_head);
        return run_process_capture(cmd, obj_dir.wstring(), env, cancel);
    };

    ProcessResult run = run_cl(spec.sources);
    std::string log = run.output;
    bool ok = run.started && !run.cancelled && run.exit_code == 0 && is_file(exe_path);

    auto write_log = [&](const wchar_t* name, const std::string& text) {
        std::ofstream lf(proj_dir / name, std::ios::binary | std::ios::trunc);
        if (lf) lf.write(text.data(), (std::streamsize)text.size());
    };

    if (!ok && run.started && !run.cancelled) {
        auto missing = detect_missing_font_symbols(log);
        if (!missing.empty()) {
            fs::path stub = proj_dir / L"gen_fonts_data.cpp";
            if (write_font_stub(stub, missing)) {
                std::vector<fs::path> with_stub = spec.sources;
                with_stub.push_back(stub);
                ProcessResult run2 = run_cl(with_stub);
                std::string note = "Warning: the package does not include the font data (";
                for (size_t i = 0; i < missing.size(); ++i) note += (i ? ", " : "") + missing[i];
                note += "); a substitute was generated using a system font.\n";
                if (run2.started && !run2.cancelled && run2.exit_code == 0 && is_file(exe_path)) {
                    run = run2;
                    log = note + run2.output;
                    ok = true;
                } else if (!run2.cancelled) {
                    log = note + "--- first attempt ---\n" + log + "\n--- retry with substitute ---\n" + run2.output;
                    run.exit_code = run2.exit_code;
                    run.cancelled = run2.cancelled;
                } else {
                    run = run2;
                    log = note + run2.output;
                }
            }
        }
    }

    if (!ok && run.started && !run.cancelled && !spec.vcxproj.empty() && !tc.msbuild_exe.empty() && !is_file(exe_path)) {
        write_log(L"cl.log", log);
        fs::path out_dir = proj_dir / L"msbuild_out";
        fs::path int_dir = proj_dir / L"msbuild_obj";
        std::error_code e2;
        fs::create_directories(out_dir, e2);
        fs::create_directories(int_dir, e2);
        std::wstring cmd = wquote(tc.msbuild_exe);
        cmd += L" " + wquote(spec.vcxproj.wstring());
        cmd += L" /nologo /m /v:m /p:Configuration=Release /p:Platform=x64";
        cmd += L" /p:TargetName=app";
        cmd += L" /p:OutDir=" + wquote(out_dir.wstring() + L"\\\\");
        cmd += L" /p:IntDir=" + wquote(int_dir.wstring() + L"\\\\");
        fs::path sln_dir = find_solution_dir(spec.vcxproj, pkg_dir);
        cmd += L" /p:SolutionDir=" + wquote(sln_dir.wstring() + L"\\\\");
        ProcessResult run3 = run_process_capture(cmd, sln_dir.wstring(), env, cancel);
        bool copied = false;
        if (run3.started && !run3.cancelled && run3.exit_code == 0) {
            fs::path produced = out_dir / L"app.exe";
            if (is_file(produced)) {
                std::error_code ce;
                fs::copy_file(produced, exe_path, fs::copy_options::overwrite_existing, ce);
                copied = !ce && is_file(exe_path);
            }
        }
        std::string fb = "\n--- fallback MSBuild ---\n" + run3.output;
        if (copied) {
            log = log + fb;
            ok = true;
        } else {
            log = log + fb;
            if (run3.cancelled) run.cancelled = true;
        }
    }

    auto t1 = std::chrono::steady_clock::now();
    res.seconds = std::chrono::duration<double>(t1 - t0).count();
    res.log = log;
    write_log(L"build.log", log);
    if (!run.started) {
        res.error = run.error;
        return res;
    }
    if (run.cancelled || (cancel && cancel->load())) {
        res.cancelled = true;
        return res;
    }
    res.ok = ok && is_file(exe_path);
    if (!res.ok && res.log.empty())
        res.error = L"cl.exe exited with code " + std::to_wstring(run.exit_code) + L" with no output.";
    return res;
}
