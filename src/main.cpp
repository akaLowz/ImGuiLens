#include "package.h"
#include "project_builder.h"
#include "archive.h"
#include "crack.h"
#include "resource.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include "misc/cpp/imgui_stdlib.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

namespace fs = std::filesystem;
using util::to_utf8;
using util::to_wide;

static ID3D11Device* g_pd3dDevice = nullptr;
static ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
static IDXGISwapChain* g_pSwapChain = nullptr;
static bool g_SwapChainOccluded = false;
static UINT g_ResizeWidth = 0, g_ResizeHeight = 0;
static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

static bool CreateDeviceD3D(HWND hWnd);
static void CleanupDeviceD3D();
static void CreateRenderTarget();
static void CleanupRenderTarget();
static LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

static ImFont* g_font_body = nullptr;
static ImFont* g_font_bold = nullptr;
static ImFont* g_font_title = nullptr;
static ImFont* g_font_mono = nullptr;

struct FontScope {
    bool pushed = false;
    FontScope(ImFont* font, float size) {
        if (font) {
            ImGui::PushFont(font, size);
            pushed = true;
        }
    }
    ~FontScope() {
        if (pushed) ImGui::PopFont();
    }
    FontScope(const FontScope&) = delete;
    FontScope& operator=(const FontScope&) = delete;
};

static ImVec4 col_red() { return ImVec4(0.94f, 0.42f, 0.42f, 1.0f); }
static ImVec4 col_green() { return ImVec4(0.40f, 0.80f, 0.56f, 1.0f); }
static ImVec4 col_yellow() { return ImVec4(0.90f, 0.71f, 0.33f, 1.0f); }
static ImVec4 col_gray() { return ImVec4(0.46f, 0.48f, 0.52f, 1.0f); }
static ImVec4 col_text() { return ImVec4(0.93f, 0.94f, 0.95f, 1.0f); }
static ImVec4 col_text_dim() { return ImVec4(0.58f, 0.60f, 0.64f, 1.0f); }
static ImVec4 col_accent() { return ImVec4(0.94f, 0.95f, 0.96f, 1.0f); }
static ImVec4 col_accent_hover() { return ImVec4(1.0f, 1.0f, 1.0f, 1.0f); }
static ImVec4 col_accent_active() { return ImVec4(0.82f, 0.84f, 0.87f, 1.0f); }
static ImVec4 col_bg() { return ImVec4(0.075f, 0.079f, 0.090f, 1.0f); }
static ImVec4 col_panel() { return ImVec4(0.092f, 0.097f, 0.110f, 1.0f); }
static ImVec4 col_card() { return ImVec4(0.110f, 0.116f, 0.132f, 1.0f); }
static ImVec4 col_card_hover() { return ImVec4(0.140f, 0.147f, 0.166f, 1.0f); }
static ImVec4 col_border() { return ImVec4(0.168f, 0.176f, 0.200f, 1.0f); }
static ImVec4 col_ink() { return ImVec4(0.075f, 0.080f, 0.095f, 1.0f); }
static ImU32 col_u32(const ImVec4& c) { return ImGui::GetColorU32(c); }

static ImVec4 state_color(PkgState s) {
    switch (s) {
        case PkgState::Idle: return col_gray();
        case PkgState::Compiling: return col_yellow();
        case PkgState::Ready: return col_green();
        case PkgState::Error: return col_red();
    }
    return col_gray();
}

static const char* state_label(PkgState s) {
    switch (s) {
        case PkgState::Idle: return "Not loaded";
        case PkgState::Compiling: return "Compiling...";
        case PkgState::Ready: return "Ready";
        case PkgState::Error: return "Error";
    }
    return "?";
}

static double steady_seconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

static std::string now_local_string() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[40];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

static std::string base_name_of(const std::string& rel) {
    size_t p = rel.find_last_of("/\\");
    return p == std::string::npos ? rel : rel.substr(p + 1);
}

static const char* package_badge_label(const Package& p) {
    if (p.imgui_source) return "IMGUI";
    if (p.project_mode) return "PROJECT";
    if (p.dlls.size() && p.sources.empty()) return "DLL";
    return "SNIPPET";
}

static const char* package_type_long(const Package& p) {
    if (p.imgui_source) return "Dear ImGui source library";
    if (p.project_mode) return "Standalone project";
    if (p.dlls.size() && p.sources.empty()) return "Precompiled DLL";
    return "ImGui snippet";
}

static std::string package_status_line(const Package& p, bool running) {
    if (p.deleting) return "Deleting...";
    if (p.imgui_source) {
        std::string s = "Library ready";
        if (!p.imgui_version.empty()) s += " " + p.imgui_version;
        return s;
    }
    if (p.project_mode) {
        if (p.state == PkgState::Compiling) return "Compiling project...";
        if (p.state == PkgState::Ready) return running ? "Running in its own window" : "Ready to launch";
        if (p.state == PkgState::Error) return "Build error";
        return "Not built";
    }
    if (p.state == PkgState::Compiling) return "Compiling snippet...";
    if (p.state == PkgState::Ready) return p.visible ? "Running" : "Ready";
    if (p.state == PkgState::Error) return "Build error";
    return p.dlls.size() && p.sources.empty() ? "Precompiled DLL" : "Not built";
}

static std::string package_list_subtitle(const Package& p, bool running) {
    if (p.deleting) return "Deleting...";
    if (p.imgui_source) {
        std::string s = "Dear ImGui source";
        if (!p.imgui_version.empty()) s += " " + p.imgui_version;
        return s;
    }
    if (p.project_mode) {
        if (p.state == PkgState::Compiling) return "Compiling project...";
        if (p.state == PkgState::Ready) return (running ? "Running" : "Ready") + std::string(" - v") + p.version;
        if (p.state == PkgState::Error) return "Build error - see log";
        return "Project - not built";
    }
    if (p.state == PkgState::Compiling) return "Compiling - " + base_name_of(p.entry);
    if (p.state == PkgState::Ready) return "Ready - v" + p.version;
    if (p.state == PkgState::Error) return "Error - see log";
    if (!p.dlls.empty() && p.sources.empty()) return "DLL ready";
    return "Not built";
}

static HWND find_window_for_pid(DWORD pid) {
    struct Ctx {
        DWORD pid;
        HWND best;
    } ctx{pid, nullptr};
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            DWORD wp = 0;
            GetWindowThreadProcessId(h, &wp);
            if (wp != c->pid || !IsWindowVisible(h)) return TRUE;
            if (GetWindow(h, GW_OWNER) != nullptr) return TRUE;
            RECT r{};
            if (!GetWindowRect(h, &r) || (r.right - r.left) < 40 || (r.bottom - r.top) < 40) return TRUE;
            c->best = h;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.best;
}

struct BuildJob {
    int pkg_id = 0;
    BuildInput input;
    bool project_mode = false;
    std::shared_ptr<std::atomic<bool>> cancel;
    std::thread thread;
    std::atomic<bool> done{false};
    CompileResult result;
};

struct RunningProc {
    HANDLE process = nullptr;
    DWORD pid = 0;
    HWND hwnd = nullptr;
    double launched_at = 0.0;
    bool focused = false;
    bool closing = false;
    bool kill_sent = false;
    double close_deadline = 0.0;
    double next_window_lookup = 0.0;
};

struct App {
    AppModel model;
    std::vector<std::unique_ptr<BuildJob>> jobs;
    std::unordered_map<int, RunningProc> procs;
    HWND hwnd = nullptr;
    float ui_scale = 1.0f;

    int selected_id = 0;
    int insp_for_id = -1;
    std::string name_buf, author_buf, version_buf, desc_buf, tags_buf, folder_buf;
    std::string search_buf;

    bool import_busy = false;
    std::vector<fs::path> import_queue;
    bool pw_open = false;
    bool pw_open_requested = false;
    bool pw_close_requested = false;
    bool pw_busy = false;
    bool pw_focus = false;
    fs::path pw_path;
    std::string pw_buf, pw_error;
    bool pw_crack_busy = false;
    bool pw_crack_msg_ok = false;
    uint64_t pw_crack_gen = 0;
    double pw_crack_started = 0.0;
    std::shared_ptr<std::atomic<bool>> pw_crack_cancel;
    std::shared_ptr<std::atomic<int>> pw_crack_stage;
    std::string pw_crack_msg;
    std::vector<fs::path> examples;
    std::string imgui_ini_path;
    std::unordered_map<int, std::unordered_set<unsigned int>> raw_known;

    std::string status_msg;
    bool status_error = false;
    double status_until = 0.0;
    bool show_help = false;
    bool show_demo = false;
    bool quit_requested = false;

    void init(HWND h);
    void shutdown();
    void set_status(bool error, const std::string& msg);

    void reveal(const fs::path& p);
    void import_folder_dialog();
    void import_archive_dialog();
    void import_and_open(const fs::path& path);
    void begin_import(const fs::path& path, const std::wstring& password);
    void process_import_queue();
    void begin_crack();
    void import_example(const fs::path& file);

    void poll_jobs();
    void start_build(Package& p, bool open_when_done);
    void cancel_build(int pkg_id);
    void open_package(Package& p);
    void delete_package(int id);
    void export_package_dialog(Package& p, bool as_rar);

    void poll_procs();
    bool project_running(int id) const;
    bool launch_project(Package& p, bool announce);
    void stop_project(int id, bool async_close = false, bool force = false);
    void focus_project(int id);

    void select_package(int id);
    void sync_inspector(Package& p);
    bool buffers_dirty(const Package& p) const;
    void commit_edits_if_dirty();
    void apply_metadata(Package& p, bool announce);

    void draw_ui();
    void draw_menu_bar();
    void draw_left_pane();
    void draw_inspector();
    void draw_status_bar();
    void draw_inspector_metadata(Package& p);
    void draw_inspector_folder(Package& p, bool compiling);
    void draw_inspector_compilation(Package& p, bool compiling);
    void draw_package_windows();
    void draw_help_window();
    void draw_password_modal();
};

void App::init(HWND h) {
    hwnd = h;
    model.init();

    fs::path exdir = AppModel::exe_dir() / L"examples";
    std::error_code ec;
    for (auto it = fs::directory_iterator(exdir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        if (it->is_regular_file(e2) && it->path().extension() == L".cpp") examples.push_back(it->path());
    }
    std::sort(examples.begin(), examples.end());
}

void App::shutdown() {
    model.stop_background();
    std::vector<int> running_ids;
    for (auto& kv : procs) running_ids.push_back(kv.first);
    for (int id : running_ids) stop_project(id, false, true);
    for (auto& j : jobs)
        if (j->cancel) j->cancel->store(true);
    for (auto& j : jobs)
        if (j->thread.joinable()) j->thread.join();
    jobs.clear();
    for (auto& up : model.packages()) {
        if (up->module) {
            FreeLibrary((HMODULE)up->module);
            up->module = nullptr;
            up->render_fn = nullptr;
        }
    }
}

void App::set_status(bool error, const std::string& msg) {
    status_msg = msg;
    status_error = error;
    status_until = steady_seconds() + 12.0;
}

void App::reveal(const fs::path& p) {
    std::wstring arg = L"/select,\"" + p.wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
}

void App::import_folder_dialog() {
    if (auto f = util::pick_folder(hwnd, L"Choose a folder with your ImGui code")) {
        import_and_open(fs::path(*f));
    }
}

void App::import_archive_dialog() {
    static const COMDLG_FILTERSPEC specs[] = {
        {L"Compressed archives (*.zip;*.rar;*.7z;*.tar;*.gz;*.tgz)", L"*.zip;*.rar;*.7z;*.tar;*.gz;*.tgz"},
        {L"All files (*.*)", L"*.*"},
    };
    if (auto f = util::pick_open_file(hwnd, L"Choose a .zip / .rar / .7z file", specs, 2)) {
        import_and_open(fs::path(*f));
    }
}

void App::import_and_open(const fs::path& path) {
    commit_edits_if_dirty();
    {
        std::error_code fec;
        std::string ext = util::to_lower(util::to_utf8(path.extension().wstring()));
        if (fs::is_regular_file(path, fec) &&
            (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".c++")) {
            import_example(path);
            return;
        }
    }
    if (import_busy || pw_open || pw_open_requested) {
        import_queue.push_back(path);
        return;
    }
    begin_import(path, L"");
}

void App::process_import_queue() {
    if (import_busy || pw_open || pw_open_requested || import_queue.empty()) return;
    fs::path next = import_queue.front();
    import_queue.erase(import_queue.begin());
    import_and_open(next);
}

void App::begin_import(const fs::path& path, const std::wstring& password) {
    import_busy = true;
    std::string label = to_utf8(path.filename().wstring());
    set_status(false, (password.empty() ? "Importing " : "Extracting ") + (label.empty() ? std::string("package") : label) +
                          " in the background...");
    auto prep = std::make_shared<AppModel::PreparedImport>();
    AppModel* mdl = &model;
    model.post_background(
        [mdl, path, password, prep]() { *prep = mdl->prepare_import(path, &mdl->background_cancel(), password); },
        [this, path, label, prep]() {
            import_busy = false;
            if (prep->needs_password) {
                if (!pw_open) {
                    ++pw_crack_gen;
                    pw_crack_cancel.reset();
                    pw_crack_stage.reset();
                    pw_crack_busy = false;
                    pw_crack_msg.clear();
                    pw_crack_msg_ok = false;
                    pw_open = true;
                    pw_open_requested = true;
                    pw_path = path;
                    pw_busy = false;
                    pw_focus = true;
                    pw_error.clear();
                    if (pw_buf.size() > 0) {
                        std::fill(pw_buf.begin(), pw_buf.end(), '\0');
                        pw_buf.clear();
                    }
                    set_status(false, "Password required to extract " + (label.empty() ? std::string("the archive") : label) + ".");
                } else {
                    pw_busy = false;
                    pw_focus = true;
                    std::fill(pw_buf.begin(), pw_buf.end(), '\0');
                    pw_buf.clear();
                    pw_crack_msg.clear();
                    pw_crack_msg_ok = false;
                    pw_error = prep->wrong_password ? "Wrong password. Try again." : "This archive needs a password.";
                    set_status(false, "Password required to extract " + (label.empty() ? std::string("the archive") : label) + ".");
                }
                return;
            }
            if (pw_open) {
                pw_close_requested = true;
                pw_busy = false;
            }
            ImportResult r = model.register_import(*prep);
            if (!r.ok) {
                set_status(true, "Could not import: " + to_utf8(r.error));
            } else if (Package* p = model.find(r.pkg_id)) {
                select_package(p->id);
                if (p->imgui_source && prep->imgui_only) {
                    set_status(false, "Dear ImGui source extracted: " + p->folder + " (the rest of the source was ignored).");
                } else if (p->imgui_source) {
                    set_status(false, "ImGui source library imported: " + p->folder + ".");
                } else {
                    set_status(false, "Package imported: " + p->folder + ".");
                    start_build(*p, true);
                }
            }
            process_import_queue();
        });
}

void App::import_example(const fs::path& file) {
    commit_edits_if_dirty();
    ImportResult r = model.import_source_file(file);
    if (!r.ok) {
        set_status(true, "Could not import the example: " + to_utf8(r.error));
        return;
    }
    Package* p = model.find(r.pkg_id);
    if (!p) return;
    select_package(p->id);
    set_status(false, "Example imported: " + p->folder + ".");
    start_build(*p, true);
}

void App::poll_jobs() {
    model.poll_background();
    for (size_t i = 0; i < jobs.size();) {
        if (!jobs[i]->done.load()) {
            ++i;
            continue;
        }
        std::unique_ptr<BuildJob> job = std::move(jobs[i]);
        jobs.erase(jobs.begin() + (std::ptrdiff_t)i);
        if (job->thread.joinable()) job->thread.join();

        Package* p = model.find(job->pkg_id);
        if (!p) continue;
        p->build_seconds = job->result.seconds;
        model.invalidate_fresh(*p);
        if (!p->project_mode) {
            fs::path log_path = model.build_dir(*p) / L"build.log";
            util::write_text(log_path, job->result.log);
        }

        if (job->result.cancelled) {
            p->state = PkgState::Idle;
            p->log = "Compilation cancelled.\n" + job->result.log;
            p->pending_open = false;
            if (p->project_mode) p->visible = false;
            set_status(false, "Compilation cancelled: " + p->folder);
        } else if (job->result.ok) {
            p->log = job->result.log;
            p->build_error.clear();
            if (p->project_mode) {
                bool want_open = p->pending_open;
                p->pending_open = false;
                p->visible = false;
                p->state = PkgState::Ready;
                p->crashed = false;
                char buf[96];
                snprintf(buf, sizeof(buf), "Project compiled in %.2f s: ", p->build_seconds);
                set_status(false, std::string(buf) + p->folder);
                if (want_open) launch_project(*p, false);
            } else {
                std::wstring err;
                if (model.load_dll(*p, &err)) {
                    p->state = PkgState::Ready;
                } else {
                    p->state = PkgState::Error;
                    p->log += "\n" + to_utf8(err) + "\n";
                }
                if (p->pending_open) {
                    p->visible = true;
                    p->pending_open = false;
                }
                p->pending_open = false;
                char buf[96];
                snprintf(buf, sizeof(buf), "Compiled in %.2f s: ", p->build_seconds);
                set_status(false, std::string(buf) + p->folder);
            }
        } else {
            p->state = PkgState::Error;
            p->build_error = to_utf8(job->result.error);
            p->log = job->result.log;
            if (p->log.empty() && !p->build_error.empty()) p->log = p->build_error;
            if (p->pending_open || p->project_mode) {
                p->visible = true;
                p->pending_open = false;
            }
            set_status(true, "Compilation error: " + p->folder);
        }
    }
}

void App::start_build(Package& p, bool open_when_done) {
    if (p.state == PkgState::Compiling || p.deleting) return;
    if (p.files_busy) {
        set_status(true, "Wait for the background file operation to finish.");
        return;
    }
    if (p.imgui_source) {
        set_status(false, "This package is a Dear ImGui source library; there is nothing to compile.");
        return;
    }
    if (p.project_mode) stop_project(p.id, false, true);
    model.invalidate_fresh(p);

    if (p.sources.empty()) {
        model.unload_dll(p);
        if (!p.dlls.empty()) {
            std::wstring err;
            if (model.load_dll(p, &err)) {
                p.state = PkgState::Ready;
                p.log = "DLL loaded directly: " + p.dlls.front() + "\n";
            } else {
                p.state = PkgState::Error;
                p.log = to_utf8(err);
            }
        } else {
            p.state = PkgState::Error;
            p.log = "The package contains no .cpp (source) files and no usable .dll.";
        }
        p.build_error.clear();
        p.build_seconds = 0.0;
        p.pending_open = false;
        if (open_when_done) p.visible = true;
        return;
    }

    model.unload_dll(p);
    p.state = PkgState::Compiling;
    p.log.clear();
    p.build_error.clear();
    p.build_seconds = 0.0;
    p.crashed = false;
    p.pending_open = open_when_done;
    if (open_when_done) p.visible = true;

    auto job = std::make_unique<BuildJob>();
    job->pkg_id = p.id;
    job->input = model.make_build_input(p);
    job->project_mode = p.project_mode;
    job->cancel = std::make_shared<std::atomic<bool>>(false);
    BuildJob* raw = job.get();
    Toolchain tc = model.toolchain();
    fs::path exe = AppModel::exe_dir();
    fs::path inc = exe / L"sdk" / L"imgui";
    fs::path lib = exe;
    job->thread = std::thread([raw, tc, inc, lib]() {
        if (raw->project_mode)
            raw->result = run_project_build(tc, raw->input.pkg_dir, raw->input.entry_path, raw->cancel.get());
        else
            raw->result = run_package_build(tc, raw->input, inc, lib, raw->cancel.get());
        raw->done.store(true);
    });
    jobs.push_back(std::move(job));
}

bool App::project_running(int id) const {
    auto it = procs.find(id);
    if (it == procs.end() || !it->second.process || it->second.closing) return false;
    return WaitForSingleObject(it->second.process, 0) == WAIT_TIMEOUT;
}

void App::focus_project(int id) {
    auto it = procs.find(id);
    if (it == procs.end()) return;
    HWND h = find_window_for_pid(it->second.pid);
    if (!h) return;
    it->second.hwnd = h;
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    SetForegroundWindow(h);
}

bool App::launch_project(Package& p, bool announce) {
    fs::path exe = model.project_exe_path(p);
    if (!util::file_exists(exe)) {
        set_status(true, "The project executable does not exist; click \"Rebuild\".");
        return false;
    }
    stop_project(p.id, false, true);
    std::wstring cwd = exe.parent_path().wstring();
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi)) {
        DWORD e = GetLastError();
        set_status(true, "Could not start project \"" + p.folder + "\" (code " + std::to_string(e) + ").");
        return false;
    }
    CloseHandle(pi.hThread);
    RunningProc rp;
    rp.process = pi.hProcess;
    rp.pid = pi.dwProcessId;
    rp.launched_at = steady_seconds();
    procs[p.id] = rp;
    p.visible = true;
    p.pending_open = false;
    if (announce) set_status(false, "Project started in its own window: " + p.folder);
    return true;
}

void App::stop_project(int id, bool async_close, bool force) {
    auto it = procs.find(id);
    if (it == procs.end()) return;
    RunningProc& rp = it->second;
    if (async_close) {
        HWND h = rp.hwnd;
        if (!h || !IsWindow(h)) h = find_window_for_pid(rp.pid);
        if (h) PostMessageW(h, WM_CLOSE, 0, 0);
        rp.closing = true;
        rp.kill_sent = false;
        rp.close_deadline = steady_seconds() + 1.0;
        if (Package* p = model.find(id)) p->visible = false;
        return;
    }
    HANDLE proc = rp.process;
    HWND h = rp.hwnd;
    if (!h || !IsWindow(h)) h = find_window_for_pid(rp.pid);
    if (h) PostMessageW(h, WM_CLOSE, 0, 0);
    DWORD wait_ms = force ? 150 : 1200;
    if (WaitForSingleObject(proc, wait_ms) == WAIT_TIMEOUT) {
        TerminateProcess(proc, 1);
        WaitForSingleObject(proc, force ? 300 : 1000);
    }
    CloseHandle(proc);
    procs.erase(it);
    if (Package* p = model.find(id)) p->visible = false;
}

void App::poll_procs() {
    std::vector<int> finished;
    double now = steady_seconds();
    for (auto& kv : procs) {
        RunningProc& rp = kv.second;
        if (rp.closing) {
            if (WaitForSingleObject(rp.process, 0) == WAIT_OBJECT_0) {
                finished.push_back(kv.first);
                continue;
            }
            if (!rp.kill_sent && now >= rp.close_deadline) {
                TerminateProcess(rp.process, 1);
                rp.kill_sent = true;
            }
            continue;
        }
        if (!rp.focused && now >= rp.next_window_lookup) {
            rp.next_window_lookup = now + 0.15;
            HWND h = find_window_for_pid(rp.pid);
            if (h) {
                rp.hwnd = h;
                rp.focused = true;
                if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
                SetForegroundWindow(h);
            }
        }
        if (WaitForSingleObject(rp.process, 0) == WAIT_OBJECT_0) finished.push_back(kv.first);
    }
    for (int id : finished) {
        auto it = procs.find(id);
        if (it == procs.end()) continue;
        CloseHandle(it->second.process);
        procs.erase(it);
        if (Package* p = model.find(id)) {
            if (p->visible) {
                p->visible = false;
                set_status(false, "Project closed: " + p->folder);
            }
        }
    }
}

void App::cancel_build(int pkg_id) {
    for (auto& j : jobs) {
        if (j->pkg_id == pkg_id && j->cancel) j->cancel->store(true);
    }
}

void App::open_package(Package& p) {
    if (p.deleting) return;
    if (p.files_busy) {
        set_status(true, "Wait for the background file operation to finish.");
        return;
    }
    if (p.imgui_source) {
        set_status(false, "Dear ImGui source library: opening " + p.folder + " in Explorer.");
        reveal(p.dir);
        return;
    }
    if (p.state == PkgState::Compiling) {
        p.visible = true;
        return;
    }
    if (p.project_mode) {
        if (project_running(p.id) && p.state == PkgState::Ready) {
            p.visible = true;
            focus_project(p.id);
            return;
        }
        if (model.dll_is_fresh(p)) {
            p.state = PkgState::Ready;
            p.crashed = false;
            launch_project(p, true);
            return;
        }
        start_build(p, true);
        return;
    }
    if (p.sources.empty()) {
        start_build(p, true);
        return;
    }
    if (p.state == PkgState::Ready && p.module) {
        p.visible = true;
        return;
    }
    if (model.dll_is_fresh(p)) {
        std::wstring err;
        if (model.load_dll(p, &err)) {
            p.visible = true;
            return;
        }
    }
    start_build(p, true);
}

void App::delete_package(int id) {
    Package* pp = model.find(id);
    if (!pp) return;
    if (pp->state == PkgState::Compiling) {
        set_status(true, "The package is building. Cancel the build before deleting it.");
        return;
    }
    if (pp->deleting || pp->files_busy) {
        set_status(true, "The package is busy with another background operation; try again in a moment.");
        return;
    }
    stop_project(id, false, true);
    model.unload_dll(*pp);
    pp->visible = false;
    pp->deleting = true;
    fs::path dir = pp->dir;
    std::string folder = pp->folder;
    if (selected_id == id) {
        selected_id = 0;
        insp_for_id = -1;
        for (auto& up : model.packages()) {
            if (up->id != id && !up->deleting) {
                select_package(up->id);
                break;
            }
        }
    }
    set_status(false, "Deleting " + folder + " in the background...");
    struct DeleteResult {
        bool ok = false;
        std::wstring err;
    };
    auto result = std::make_shared<DeleteResult>();
    AppModel* m = &model;
    model.post_background(
        [dir, result, m]() {
            std::wstring err;
            bool ok = AppModel::remove_tree(dir, &m->background_cancel(), &err);
            if (m->background_cancel().load()) return;
            result->ok = ok;
            result->err = err;
        },
        [this, id, folder, result]() {
            Package* p = model.find(id);
            if (!p) return;
            p->deleting = false;
            if (result->ok) {
                model.detach_package(id);
                if (selected_id == id) {
                    selected_id = 0;
                    insp_for_id = -1;
                    for (auto& up : model.packages()) {
                        if (!up->deleting) {
                            select_package(up->id);
                            break;
                        }
                    }
                }
                set_status(false, "Package deleted: " + folder + ".");
            } else {
                set_status(true, "Could not delete: " + to_utf8(result->err));
            }
        });
}

void App::select_package(int id) {
    if (selected_id == id) return;
    commit_edits_if_dirty();
    selected_id = id;
    if (Package* p = model.find(id))
        sync_inspector(*p);
    else
        insp_for_id = -1;
}

bool App::buffers_dirty(const Package& p) const {
    return name_buf != p.name || author_buf != p.author || version_buf != p.version ||
           desc_buf != p.description || tags_buf != p.tags;
}

void App::commit_edits_if_dirty() {
    Package* p = model.find(selected_id);
    if (!p || insp_for_id != p->id) return;
    if (!buffers_dirty(*p)) return;
    apply_metadata(*p, false);
}

void App::apply_metadata(Package& p, bool announce) {
    std::string nm = util::trim(name_buf);
    if (nm.empty()) nm = p.folder;
    std::string ve = util::trim(version_buf);
    if (ve.empty()) ve = "1.0.0";
    p.name = nm;
    p.author = util::trim(author_buf);
    p.version = ve;
    p.description = desc_buf;
    p.tags = util::trim(tags_buf);
    name_buf = p.name;
    author_buf = p.author;
    version_buf = p.version;
    tags_buf = p.tags;
    std::wstring err;
    if (!model.save_meta(p, &err)) {
        set_status(true, "Could not save metadata: " + to_utf8(err));
        return;
    }
    if (announce) set_status(false, "Metadata saved to " + p.folder + ".");
}

void App::sync_inspector(Package& p) {
    insp_for_id = p.id;
    name_buf = p.name;
    author_buf = p.author;
    version_buf = p.version;
    desc_buf = p.description;
    tags_buf = p.tags;
    folder_buf = p.folder;
}

static void muted_label(const char* text) {
    ImGui::TextColored(col_text_dim(), "%s", text);
}

static bool primary_button(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f)) {
    ImGui::PushStyleColor(ImGuiCol_Button, col_accent());
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, col_accent_hover());
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, col_accent_active());
    ImGui::PushStyleColor(ImGuiCol_Border, col_accent());
    ImGui::PushStyleColor(ImGuiCol_Text, col_ink());
    bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(5);
    return clicked;
}

static bool danger_button(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f)) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.11f, 0.12f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.28f, 0.14f, 0.16f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.34f, 0.17f, 0.19f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.38f, 0.20f, 0.22f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.96f, 0.62f, 0.62f, 1.0f));
    bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(5);
    return clicked;
}

static void section_header(const char* label) {
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    {
        FontScope fs(g_font_bold, 12.0f);
        ImGui::TextColored(col_text_dim(), "%s", label);
    }
    ImGui::Spacing();
}

static void info_row(const char* label, const std::string& value, float scale) {
    ImGui::TextColored(col_text_dim(), "%s", label);
    ImGui::SameLine(132.0f * scale);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(value.c_str());
    ImGui::PopTextWrapPos();
}

static void draw_log_box(const std::string& log, float scale) {
    if (log.empty()) {
        ImGui::TextColored(col_text_dim(), "No compiler output yet.");
        return;
    }
    const size_t max_display = 24000;
    bool truncated = log.size() > max_display;
    const char* begin = log.c_str();
    const char* end = begin + log.size();
    if (truncated) begin = end - max_display;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.055f, 0.058f, 0.068f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * scale, 9.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f * scale);
    ImGui::BeginChild("##log", ImVec2(-FLT_MIN, 170.0f * scale), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar);
    if (g_font_mono) ImGui::PushFont(g_font_mono, 12.5f);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.76f, 0.78f, 0.82f, 1.0f));
    if (truncated) {
        ImGui::TextDisabled("... (showing the last %d characters; full log: .tester build.log)", (int)max_display);
    }
    ImGui::TextUnformatted(begin, end);
    ImGui::PopStyleColor();
    if (g_font_mono) ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

static ImVec2 text_size(ImFont* font, float size, const char* txt) {
    if (font) return font->CalcTextSizeA(size, FLT_MAX, 0.0f, txt);
    return ImGui::CalcTextSize(txt);
}

static bool g_title_drag_pending = false;
static bool g_title_drag_active = false;
static POINT g_title_drag_press = {0, 0};
static POINT g_title_drag_base = {0, 0};

void App::draw_menu_bar() {
    const float scale = ui_scale;
    const float frame = 2.0f * scale;
    const float bar_h = 42.0f * scale;
    const float cw = ImGui::GetWindowWidth() - frame * 2.0f;
    ImVec2 org(ImGui::GetWindowPos().x + frame, ImGui::GetWindowPos().y + frame);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float wb = 46.0f * scale;
    const float controls_x = cw - wb * 3.0f;

    float title_size = 15.0f * scale;
    ImVec2 title_ts = text_size(g_font_bold ? g_font_bold : g_font_body, title_size, "ImGuiLens");
    float title_x = 16.0f * scale;
    if (g_font_bold) {
        dl->AddText(g_font_bold, title_size, ImVec2(org.x + title_x, org.y + (bar_h - title_ts.y) * 0.5f - 0.5f * scale),
                    col_u32(col_text()), "ImGuiLens");
    }

    const float menu_fs = 13.5f * scale;
    ImFont* mf = g_font_body;
    const float menu_h = 28.0f * scale;
    const float menu_y = (bar_h - menu_h) * 0.5f;
    const char* menu_labels[3] = {"File", "Packages", "Help"};
    const char* menu_ids[3] = {"##menu_file", "##menu_packages", "##menu_help"};
    float menu_x[3], menu_w[3];
    {
        float mx = title_x + title_ts.x + 18.0f * scale;
        for (int i = 0; i < 3; ++i) {
            ImVec2 ts = text_size(mf, menu_fs, menu_labels[i]);
            menu_w[i] = ts.x + 20.0f * scale;
            menu_x[i] = mx;
            mx += menu_w[i] + 2.0f * scale;
        }
    }
    const float menus_end = menu_x[2] + menu_w[2];

    auto drag_area = [&](const char* id, float x0, float x1) {
        if (x1 - x0 < 2.0f * scale) return;
        ImGui::SetCursorPos(ImVec2(frame + x0, frame));
        ImGui::InvisibleButton(id, ImVec2(x1 - x0, bar_h));
        if (ImGui::IsItemActivated()) {
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            } else {
                g_title_drag_pending = true;
                GetCursorPos(&g_title_drag_press);
            }
        }
    };
    drag_area("##title_drag_brand", 0.0f, menu_x[0]);
    drag_area("##title_drag_gap", menus_end, controls_x);

    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        g_title_drag_pending = false;
        g_title_drag_active = false;
    } else if (g_title_drag_pending && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
        g_title_drag_pending = false;
        g_title_drag_active = true;
        POINT cur;
        GetCursorPos(&cur);
        bool placed = false;
        if (IsZoomed(hwnd)) {
            WINDOWPLACEMENT wp{};
            wp.length = sizeof(wp);
            RECT wr;
            if (GetWindowPlacement(hwnd, &wp) && GetWindowRect(hwnd, &wr)) {
                float fx = (float)(cur.x - wr.left) / (float)std::max<LONG>(1, wr.right - wr.left);
                float fy = (float)(cur.y - wr.top) / (float)std::max<LONG>(1, wr.bottom - wr.top);
                int nw = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
                int nh = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
                ShowWindow(hwnd, SW_RESTORE);
                placed = true;
                SetWindowPos(hwnd, nullptr, cur.x - (int)(fx * nw), cur.y - (int)(fy * nh), 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        RECT wr;
        if (GetWindowRect(hwnd, &wr)) {
            POINT ref = placed ? cur : g_title_drag_press;
            g_title_drag_base.x = wr.left - ref.x;
            g_title_drag_base.y = wr.top - ref.y;
            SetWindowPos(hwnd, nullptr, g_title_drag_base.x + cur.x, g_title_drag_base.y + cur.y, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    if (g_title_drag_active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        POINT cur;
        GetCursorPos(&cur);
        SetWindowPos(hwnd, nullptr, g_title_drag_base.x + cur.x, g_title_drag_base.y + cur.y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    for (int i = 0; i < 3; ++i) {
        ImVec2 ts = text_size(mf, menu_fs, menu_labels[i]);
        float bw = menu_w[i];
        ImGui::SetCursorPos(ImVec2(frame + menu_x[i], frame + menu_y));
        ImGui::InvisibleButton(menu_ids[i], ImVec2(bw, menu_h));
        bool hovered = ImGui::IsItemHovered();
        bool open = ImGui::IsPopupOpen(menu_ids[i]);
        ImVec2 p(org.x + menu_x[i], org.y + menu_y);
        if (hovered || open) {
            dl->AddRectFilled(p, ImVec2(p.x + bw, p.y + menu_h),
                              col_u32(open ? ImVec4(0.165f, 0.174f, 0.196f, 1.0f) : col_card()), 5.0f * scale);
        }
        if (mf) {
            dl->AddText(mf, menu_fs, ImVec2(p.x + (bw - ts.x) * 0.5f, p.y + (menu_h - ts.y) * 0.5f - 0.5f * scale),
                        col_u32((hovered || open) ? col_text() : col_text_dim()), menu_labels[i]);
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            ImGui::OpenPopup(menu_ids[i]);
        }
    }

    const float popup_y = org.y + bar_h + 2.0f * scale;

    if (ImGui::IsPopupOpen("##menu_file")) {
        ImGui::SetNextWindowPos(ImVec2(org.x + menu_x[0], popup_y), ImGuiCond_Appearing);
        if (ImGui::BeginPopup("##menu_file")) {
            if (import_busy) ImGui::BeginDisabled();
            if (ImGui::MenuItem("Import folder...")) import_folder_dialog();
            if (ImGui::MenuItem("Import .zip / .rar / .7z...")) import_archive_dialog();
            if (import_busy) ImGui::EndDisabled();
            if (!examples.empty() && ImGui::BeginMenu("Import example", !import_busy)) {
                fs::path chosen;
                for (const auto& ex : examples) {
                    std::string label = to_utf8(ex.stem().wstring());
                    if (ImGui::MenuItem(label.c_str())) chosen = ex;
                }
                ImGui::EndMenu();
                if (!chosen.empty()) import_example(chosen);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Exit", "Alt+F4")) quit_requested = true;
            ImGui::EndPopup();
        }
    }

    if (ImGui::IsPopupOpen("##menu_packages")) {
        ImGui::SetNextWindowPos(ImVec2(org.x + menu_x[1], popup_y), ImGuiCond_Appearing);
        if (ImGui::BeginPopup("##menu_packages")) {
            if (ImGui::MenuItem("Open all")) {
                for (auto& up : model.packages())
                    if (!up->imgui_source) open_package(*up);
            }
            if (ImGui::MenuItem("Rebuild all")) {
                std::vector<int> ids;
                for (auto& up : model.packages())
                    if (!up->imgui_source && !up->sources.empty() && up->state != PkgState::Compiling) ids.push_back(up->id);
                for (int id : ids)
                    if (Package* p = model.find(id)) start_build(*p, p->visible);
            }
            if (ImGui::MenuItem("Close all windows")) {
                std::vector<int> pids;
                for (auto& up : model.packages()) {
                    if (up->project_mode) pids.push_back(up->id);
                    up->visible = false;
                }
                for (int pid : pids) stop_project(pid, true);
            }
            if (ImGui::MenuItem("Gather windows")) {
                for (auto& up : model.packages())
                    if (up->visible && !up->raw_mode && !up->project_mode) up->bring_back_requested = true;
            }
            ImGui::Separator();
            Package* sel = model.find(selected_id);
            bool can_export = sel && !sel->deleting && !sel->files_busy && sel->state != PkgState::Compiling;
            if (ImGui::MenuItem("Export selected as .zip...", nullptr, false, can_export)) export_package_dialog(*sel, false);
            if (ImGui::MenuItem("Export selected as .rar...", nullptr, false, can_export)) export_package_dialog(*sel, true);
            ImGui::EndPopup();
        }
    }

    if (ImGui::IsPopupOpen("##menu_help")) {
        ImGui::SetNextWindowPos(ImVec2(org.x + menu_x[2], popup_y), ImGuiCond_Appearing);
        if (ImGui::BeginPopup("##menu_help")) {
            ImGui::MenuItem("How it works", nullptr, &show_help);
            ImGui::MenuItem("ImGui demo", nullptr, &show_demo);
            ImGui::Separator();
            if (ImGui::MenuItem("Open workspace folder")) reveal(AppModel::workspace_dir());
            ImGui::EndPopup();
        }
    }

    const bool maximized = IsZoomed(hwnd) != 0;
    for (int i = 0; i < 3; ++i) {
        const char* id = i == 0 ? "##win_min" : (i == 1 ? "##win_max" : "##win_close");
        ImGui::SetCursorPos(ImVec2(frame + controls_x + wb * (float)i, frame));
        ImGui::InvisibleButton(id, ImVec2(wb, bar_h));
        bool hovered = ImGui::IsItemHovered();
        bool held = ImGui::IsItemActive();
        ImVec2 p0(org.x + controls_x + wb * (float)i, org.y);
        ImVec2 p1(p0.x + wb, org.y + bar_h);
        if (i == 2) {
            if (held || hovered) dl->AddRectFilled(p0, p1, held ? IM_COL32(160, 36, 36, 255) : IM_COL32(196, 43, 28, 255));
        } else if (held || hovered) {
            dl->AddRectFilled(p0, p1, col_u32(held ? ImVec4(0.20f, 0.21f, 0.24f, 1.0f) : col_card_hover()));
        }
        const ImU32 gc = (i == 2 && (hovered || held)) ? IM_COL32(255, 255, 255, 255) : col_u32(col_text());
        const float cx = p0.x + wb * 0.5f;
        const float cy = p0.y + bar_h * 0.5f;
        const float s = scale;
        const float th = 1.25f * s;
        if (i == 0) {
            dl->AddLine(ImVec2(cx - 5.0f * s, cy), ImVec2(cx + 5.0f * s, cy), gc, th);
        } else if (i == 1) {
            if (maximized) {
                dl->AddRect(ImVec2(cx - 5.0f * s, cy - 3.0f * s), ImVec2(cx + 3.0f * s, cy + 5.0f * s), gc, 1.0f, 0, th);
                dl->AddLine(ImVec2(cx - 2.5f * s, cy - 3.0f * s), ImVec2(cx - 2.5f * s, cy - 5.5f * s), gc, th);
                dl->AddLine(ImVec2(cx - 2.5f * s, cy - 5.5f * s), ImVec2(cx + 5.5f * s, cy - 5.5f * s), gc, th);
                dl->AddLine(ImVec2(cx + 5.5f * s, cy - 5.5f * s), ImVec2(cx + 5.5f * s, cy + 2.5f * s), gc, th);
                dl->AddLine(ImVec2(cx + 5.5f * s, cy + 2.5f * s), ImVec2(cx + 3.0f * s, cy + 2.5f * s), gc, th);
            } else {
                dl->AddRect(ImVec2(cx - 5.0f * s, cy - 5.0f * s), ImVec2(cx + 5.0f * s, cy + 5.0f * s), gc, 1.0f, 0, th);
            }
        } else {
            dl->AddLine(ImVec2(cx - 5.0f * s, cy - 5.0f * s), ImVec2(cx + 5.0f * s, cy + 5.0f * s), gc, th);
            dl->AddLine(ImVec2(cx - 5.0f * s, cy + 5.0f * s), ImVec2(cx + 5.0f * s, cy - 5.0f * s), gc, th);
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            if (i == 0) ShowWindow(hwnd, SW_MINIMIZE);
            else if (i == 1) ShowWindow(hwnd, maximized ? SW_RESTORE : SW_MAXIMIZE);
            else quit_requested = true;
        }
    }

    dl->AddLine(ImVec2(org.x, org.y + bar_h - 0.5f), ImVec2(org.x + cw, org.y + bar_h - 0.5f), col_u32(col_border()), 1.0f);
}

void App::draw_left_pane() {
    const float scale = ui_scale;

    ImVec2 row_pos = ImGui::GetCursorScreenPos();
    float row_w = ImGui::GetContentRegionAvail().x;
    {
        FontScope fs(g_font_bold, 12.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(col_text_dim(), "PACKAGES");
    }
    ImGui::SameLine(0.0f, 6.0f * scale);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(col_gray(), "%d", (int)model.packages().size());
    ImVec2 row_after = ImGui::GetCursorScreenPos();

    const char* ex_label = "Examples";
    float ex_fs = 12.5f * scale;
    ImVec2 ex_ts = text_size(g_font_body, ex_fs, ex_label);
    float ex_w = ex_ts.x + 22.0f * scale;
    float ex_h = 26.0f * scale;
    ImVec2 ex_pos(row_pos.x + std::max(0.0f, row_w - ex_w), row_pos.y);
    bool ex_clicked = false, ex_hover = false;
    {
        ImGui::SetCursorScreenPos(ex_pos);
        if (import_busy) ImGui::BeginDisabled();
        ex_clicked = ImGui::InvisibleButton("##examples_btn", ImVec2(ex_w, ex_h));
        ex_hover = ImGui::IsItemHovered();
        if (import_busy) ImGui::EndDisabled();
        ImGui::SetItemTooltip("Import one of the example snippets.");
    }
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(ex_pos, ImVec2(ex_pos.x + ex_w, ex_pos.y + ex_h), col_u32(ex_hover ? col_card_hover() : col_card()), 5.0f * scale);
        if (g_font_body) {
            dl->AddText(g_font_body, ex_fs, ImVec2(ex_pos.x + (ex_w - ex_ts.x) * 0.5f, ex_pos.y + (ex_h - ex_ts.y) * 0.5f - 0.5f * scale),
                        col_u32(ex_hover ? col_text() : col_text_dim()), ex_label);
        }
    }
    ImGui::SetCursorScreenPos(row_after);
    if (ex_clicked && !import_busy) ImGui::OpenPopup("##examples_popup");

    fs::path chosen_example;
    if (ImGui::BeginPopup("##examples_popup")) {
        if (examples.empty()) {
            ImGui::TextDisabled("No examples found next to the executable.");
        } else {
            ImGui::TextDisabled("Import as an example package:");
            ImGui::Separator();
            for (const auto& ex : examples) {
                std::string label = to_utf8(ex.stem().wstring());
                if (ImGui::Selectable(label.c_str())) chosen_example = ex;
            }
        }
        ImGui::EndPopup();
    }
    if (!chosen_example.empty()) import_example(chosen_example);

    ImGui::Spacing();
    float gap = ImGui::GetStyle().ItemSpacing.x;
    float btn_w = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
    float btn_h = 32.0f * scale;
    if (import_busy) ImGui::BeginDisabled();
    if (primary_button("Import folder", ImVec2(btn_w, btn_h))) import_folder_dialog();
    ImGui::SetItemTooltip("Copy a folder with your ImGui source into the workspace and run it.");
    ImGui::SameLine();
    if (ImGui::Button("Import archive", ImVec2(btn_w, btn_h))) import_archive_dialog();
    ImGui::SetItemTooltip("Extract a .zip, .rar or .7z archive and open it.");
    if (import_busy) ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##package_search", "Search packages...", &search_buf);
    ImGui::Spacing();

    if (model.packages().empty()) {
        ImGui::Spacing();
        {
            FontScope fs(g_font_bold, 15.0f);
            ImGui::TextColored(col_text(), "No packages yet");
        }
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(col_text_dim(), "Import a folder or an archive with your ImGui source to get started.");
        ImGui::PopTextWrapPos();
        return;
    }

    std::string query = util::to_lower(util::trim(search_buf));
    auto matches = [&](const Package& p) {
        if (query.empty()) return true;
        std::string hay = p.name + " " + p.folder + " " + p.tags + " " + p.version + " " +
                          package_badge_label(p) + " " + package_type_long(p);
        return util::to_lower(hay).find(query) != std::string::npos;
    };

    int shown = 0;
    for (auto& up : model.packages())
        if (matches(*up)) ++shown;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##packages_list", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    if (shown == 0) {
        ImGui::Spacing();
        ImGui::TextColored(col_text_dim(), "No packages match your search.");
    }

    int pending_delete = 0;
    bool first_row = true;
    for (auto& up : model.packages()) {
        Package& p = *up;
        if (!matches(p)) continue;
        if (!first_row) ImGui::Dummy(ImVec2(0.0f, 2.0f * scale));
        first_row = false;

        ImGui::PushID(p.id);
        bool selected = (selected_id == p.id);
        bool running = p.project_mode && project_running(p.id);
        float row_h = 48.0f * scale;
        float full_w = ImGui::GetContentRegionAvail().x;
        ImVec2 p0 = ImGui::GetCursorScreenPos();

        if (p.deleting) ImGui::BeginDisabled();
        ImGui::InvisibleButton("##row", ImVec2(full_w, row_h));
        bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        bool hovered = ImGui::IsItemHovered();
        bool dbl = clicked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        if (p.deleting) ImGui::EndDisabled();

        if (clicked && !p.deleting) {
            if (selected_id != p.id) select_package(p.id);
            if (dbl) open_package(p);
        }

        if (ImGui::BeginPopupContextItem("##ctx")) {
            bool idle = !p.deleting;
            if (p.imgui_source) {
                if (ImGui::MenuItem("Show in Explorer", nullptr, false, idle)) reveal(p.dir);
                if (ImGui::MenuItem("Copy path", nullptr, false, idle)) {
                    ImGui::SetClipboardText(to_utf8(p.dir.wstring()).c_str());
                    set_status(false, "Package path copied to the clipboard.");
                }
            } else {
                if (ImGui::MenuItem("Open window", nullptr, false, idle)) open_package(p);
                if (ImGui::MenuItem("Close window", nullptr, false, idle && p.visible)) {
                    p.visible = false;
                    if (p.project_mode) stop_project(p.id, true);
                }
                if (ImGui::MenuItem("Rebuild", nullptr, false, idle && p.state != PkgState::Compiling)) start_build(p, p.visible);
                if (ImGui::MenuItem("Cancel compilation", nullptr, false, p.state == PkgState::Compiling)) cancel_build(p.id);
            }
            ImGui::Separator();
            bool can_export = idle && !p.files_busy && p.state != PkgState::Compiling;
            if (ImGui::MenuItem("Export as .zip...", nullptr, false, can_export)) export_package_dialog(p, false);
            if (ImGui::MenuItem("Export as .rar...", nullptr, false, can_export)) export_package_dialog(p, true);
            ImGui::Separator();
            if (ImGui::MenuItem("Delete package", nullptr, false, idle && !p.files_busy && p.state != PkgState::Compiling))
                pending_delete = p.id;
            ImGui::EndPopup();
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        float rounding = 6.0f * scale;
        ImVec2 p1(p0.x + full_w, p0.y + row_h);
        if (selected) {
            dl->AddRectFilled(p0, p1, col_u32(ImVec4(0.155f, 0.163f, 0.184f, 1.0f)), rounding);
            dl->AddRectFilled(ImVec2(p0.x + 2.0f * scale, p0.y + 10.0f * scale), ImVec2(p0.x + 4.0f * scale, p1.y - 10.0f * scale),
                              col_u32(col_text()), 1.0f);
        } else if (hovered && !p.deleting) {
            dl->AddRectFilled(p0, p1, col_u32(ImVec4(1.0f, 1.0f, 1.0f, 0.035f)), rounding);
        }

        float name_fs = 14.0f * scale;
        float sub_fs = 12.5f * scale;
        ImVec2 nts = text_size(g_font_bold, name_fs, p.name.c_str());
        std::string subtitle = package_list_subtitle(p, running);
        ImVec2 sts = text_size(g_font_body, sub_fs, subtitle.c_str());
        ImVec4 sub_col = col_text_dim();
        if (p.deleting) sub_col = col_gray();
        else if (p.imgui_source) sub_col = col_accent();
        else if (p.state == PkgState::Error) sub_col = col_red();
        else if (p.state == PkgState::Compiling) sub_col = col_yellow();

        ImVec4 dot_col = p.deleting ? col_gray() : (p.imgui_source ? col_text_dim() : state_color(p.state));
        float content_h = nts.y + 3.0f * scale + sts.y;
        float name_y = p0.y + (row_h - content_h) * 0.5f;
        float dot_x = p0.x + 16.0f * scale;
        float text_x = p0.x + 28.0f * scale;
        dl->AddCircleFilled(ImVec2(dot_x, name_y + nts.y * 0.5f), 3.2f * scale, col_u32(dot_col));

        float clip_right = p1.x - 10.0f * scale;
        dl->PushClipRect(ImVec2(text_x - 2.0f * scale, p0.y), ImVec2(clip_right, p1.y), true);
        if (g_font_bold) {
            dl->AddText(g_font_bold, name_fs, ImVec2(text_x, name_y), col_u32(p.deleting ? col_gray() : col_text()), p.name.c_str());
        }
        if (g_font_body) {
            dl->AddText(g_font_body, sub_fs, ImVec2(text_x, name_y + nts.y + 3.0f * scale), col_u32(sub_col), subtitle.c_str());
        }
        dl->PopClipRect();

        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();

    {
        ImVec2 wp = ImGui::GetWindowPos();
        float ww = ImGui::GetWindowWidth(), wh = ImGui::GetWindowHeight();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(wp.x + ww - 0.5f, wp.y), ImVec2(wp.x + ww - 0.5f, wp.y + wh),
                                            col_u32(col_border()), 1.0f);
    }

    if (pending_delete) delete_package(pending_delete);
}

void App::export_package_dialog(Package& p, bool as_rar) {
    if (p.deleting) return;
    if (p.state == PkgState::Compiling) {
        set_status(true, "Cancel the build before exporting the package.");
        return;
    }
    if (p.files_busy) {
        set_status(true, "Wait for the current background operation to finish.");
        return;
    }
    std::string safe = util::sanitize_folder_name(util::trim(p.name).empty() ? p.folder : util::trim(p.name));
    if (safe.empty()) safe = util::sanitize_folder_name(p.folder);
    if (safe.empty()) safe = "package";
    std::wstring default_name = to_wide(safe) + (as_rar ? L".rar" : L".zip");
    static const COMDLG_FILTERSPEC rar_spec[] = {{L"RAR archive (*.rar)", L"*.rar"}};
    static const COMDLG_FILTERSPEC zip_spec[] = {{L"ZIP archive (*.zip)", L"*.zip"}};
    auto picked = util::pick_save_file(hwnd, as_rar ? L"Export package as .rar" : L"Export package as .zip",
                                       as_rar ? L"rar" : L"zip", as_rar ? rar_spec : zip_spec, 1, default_name.c_str());
    if (!picked) return;

    fs::path out(*picked);
    std::string ext = util::to_lower(util::to_utf8(out.extension().wstring()));
    if (ext != ".zip" && ext != ".rar") {
        out += as_rar ? L".rar" : L".zip";
        ext = as_rar ? ".rar" : ".zip";
    }
    bool actual_rar = (ext == ".rar");

    std::error_code ec;
    fs::path pkg_abs = fs::absolute(p.dir, ec).lexically_normal();
    ec.clear();
    fs::path out_abs = fs::absolute(out, ec).lexically_normal();
    if (ec) {
        set_status(true, "Invalid destination path.");
        return;
    }
    std::wstring pkg_s = pkg_abs.wstring();
    std::wstring out_s = out_abs.wstring();
    if (!pkg_s.empty() && out_s.size() >= pkg_s.size() &&
        _wcsnicmp(out_s.c_str(), pkg_s.c_str(), pkg_s.size()) == 0 &&
        (out_s.size() == pkg_s.size() || out_s[pkg_s.size()] == L'\\' || out_s[pkg_s.size()] == L'/')) {
        set_status(true, "Choose a destination outside the package folder.");
        return;
    }

    p.files_busy = true;
    int id = p.id;
    fs::path dir = p.dir;
    std::string folder = p.folder;
    std::string fname = to_utf8(out_abs.filename().wstring());
    struct ExportOutcome {
        archive::CreateResult res;
    };
    auto result = std::make_shared<ExportOutcome>();
    AppModel* mdl = &model;
    set_status(false, "Exporting " + folder + " as " + fname + " in the background...");
    model.post_background(
        [dir, out_abs, actual_rar, result, mdl]() {
            (void)actual_rar;
            result->res = archive::create_archive(dir, out_abs, &mdl->background_cancel());
        },
        [this, id, out_abs, result]() {
            Package* pp = model.find(id);
            if (pp) pp->files_busy = false;
            if (result->res.ok) {
                set_status(false, "Package exported: " + to_utf8(out_abs.wstring()));
                reveal(out_abs);
            } else {
                std::wstring err = result->res.error.empty() ? L"Unknown error." : result->res.error;
                set_status(true, "Could not export the package: " + to_utf8(err));
            }
        });
}

void App::draw_inspector_metadata(Package& p) {
    const float scale = ui_scale;
    section_header("DETAILS");

    muted_label("Display name");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##meta_name", &name_buf);
    ImGui::Spacing();

    float gap = ImGui::GetStyle().ItemSpacing.x;
    float col_w = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
    ImGui::BeginGroup();
    muted_label("Author");
    ImGui::SetNextItemWidth(col_w);
    ImGui::InputText("##meta_author", &author_buf);
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::BeginGroup();
    muted_label("Version");
    ImGui::SetNextItemWidth(col_w);
    ImGui::InputText("##meta_version", &version_buf);
    ImGui::EndGroup();
    ImGui::Spacing();

    muted_label("Tags (comma-separated)");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##meta_tags", &tags_buf);
    ImGui::Spacing();

    muted_label("Description");
    ImGui::SetNextItemWidth(-FLT_MIN);
    float desc_h = ImGui::GetTextLineHeight() * 4.0f + ImGui::GetStyle().FramePadding.y * 2.0f;
    ImGui::InputTextMultiline("##meta_desc", &desc_buf, ImVec2(-FLT_MIN, desc_h));
    ImGui::Spacing();

    bool dirty = buffers_dirty(p);
    float bh = 32.0f * scale;
    if (dirty) {
        if (primary_button("Save changes", ImVec2(0.0f, bh))) apply_metadata(p, true);
        ImGui::SameLine();
        if (ImGui::Button("Discard", ImVec2(0.0f, bh))) sync_inspector(p);
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(col_yellow(), "Unsaved changes");
    } else {
        ImGui::BeginDisabled();
        ImGui::Button("Save changes", ImVec2(0.0f, bh));
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(col_text_dim(), "All changes saved");
    }
}

void App::draw_inspector_folder(Package& p, bool compiling) {
    const float scale = ui_scale;
    section_header("PACKAGE FOLDER");
    muted_label("Folder name inside workspace/packages");
    float rename_w = 96.0f * scale;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - rename_w - ImGui::GetStyle().ItemSpacing.x);
    bool enter = ImGui::InputText("##folder", &folder_buf, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    bool click = ImGui::Button("Rename", ImVec2(rename_w, 0.0f));
    if (enter || click) {
        std::string nn = util::trim(folder_buf);
        if (compiling) {
            set_status(true, "Cancel compilation before renaming the folder.");
            folder_buf = p.folder;
        } else if (p.files_busy || p.deleting) {
            folder_buf = p.folder;
            set_status(true, "Wait for the background file operation to finish.");
        } else if (nn == p.folder) {
            folder_buf = p.folder;
        } else {
            std::wstring err;
            stop_project(p.id, false, true);
            if (model.rename_folder(p, nn, &err)) {
                folder_buf = p.folder;
                set_status(false, "Folder renamed to \"" + p.folder + "\".");
            } else {
                folder_buf = p.folder;
                set_status(true, "Could not rename: " + to_utf8(err));
            }
        }
    }
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, col_text_dim());
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("Path: %s", to_utf8(p.dir.wstring()).c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void App::draw_inspector_compilation(Package& p, bool compiling) {
    const float scale = ui_scale;

    if (p.imgui_source) {
        section_header("IMGUI SOURCE LIBRARY");
        if (!p.imgui_version.empty()) info_row("Detected version", p.imgui_version, scale);
        info_row("Package type", "Dear ImGui source library (not compiled)", scale);
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(col_text_dim(), "This package only contains a Dear ImGui source tree. It was extracted automatically when the imported source embedded a copy of Dear ImGui; the rest of the application was ignored. Nothing is compiled or executed. Use Export .zip / .rar to share the clean tree, or Show in Explorer to browse it.");
        ImGui::PopTextWrapPos();
        return;
    }

    if (p.project_mode) {
        section_header("PROJECT BUILD");
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(col_text_dim(), "Built as a standalone executable and launched in its own native Windows window.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        info_row("Main source", p.entry.empty() ? "(not detected)" : p.entry, scale);
        info_row("Executable", to_utf8(model.project_exe_path(p).wstring()), scale);
        if (p.build_seconds > 0.0) {
            char buf[64];
            snprintf(buf, sizeof(buf), "%.2f s", p.build_seconds);
            info_row("Last build", buf, scale);
        }
        if (!compiling && !model.dll_is_fresh(p)) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, col_yellow());
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted("There are unbuilt changes or the executable does not exist. Click Rebuild (or Open window).");
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
        if (!p.build_error.empty()) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, col_red());
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextWrapped("Error: %s", p.build_error.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();
        muted_label("Compiler output");
        if (!p.log.empty()) {
            ImGui::SameLine();
            float w = ImGui::CalcTextSize("Copy log").x + ImGui::GetStyle().FramePadding.x * 2.0f;
            float avail = ImGui::GetContentRegionAvail().x;
            if (avail > w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - w);
            if (ImGui::SmallButton("Copy log")) {
                ImGui::SetClipboardText(p.log.c_str());
                set_status(false, "Build log copied to the clipboard.");
            }
        }
        ImGui::Spacing();
        draw_log_box(p.log, scale);
        return;
    }

    section_header("BUILD AND RUN");
    muted_label("Entry source file");
    ImGui::SetNextItemWidth(-FLT_MIN);
    const char* preview = p.entry.empty() ? "(no .cpp files)" : p.entry.c_str();
    if (ImGui::BeginCombo("##entry_combo", preview)) {
        if (p.sources.empty()) ImGui::TextDisabled("The package contains no .cpp files");
        for (const auto& s : p.sources) {
            bool sel = (p.entry == s);
            if (ImGui::Selectable(s.c_str(), sel)) {
                if (p.entry != s && !compiling) {
                    p.entry = s;
                    p.entry_manual = true;
                    p.raw_mode = model.detect_raw_mode(p.dir / util::path_from_utf8(s));
                    std::wstring e2;
                    if (!model.save_meta(p, &e2)) set_status(true, "Could not save package.meta.");
                    set_status(false, "Entry changed to " + s + ". Recompiling...");
                    start_build(p, p.visible);
                }
            }
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (p.sources.empty() && !p.dlls.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(col_text_dim(), "DLL-only package: loading %s directly", p.dlls.front().c_str());
    }
    ImGui::Spacing();
    bool raw = p.raw_mode;
    if (ImGui::Checkbox("Own windows mode (skip the snippet wrapper)", &raw)) {
        p.raw_mode = raw;
        std::wstring e2;
        if (!model.save_meta(p, &e2)) set_status(true, "Could not save package.meta.");
    }
    ImGui::SetItemTooltip("Enable this if your code calls ImGui::Begin(...) / ShowDemoWindow() on its own.");

    ImGui::Spacing();
    info_row("Build mode", package_uses_wrapper(p) ? "Body wrapped in an exported function" : "Source exports its own function", scale);
    if (!compiling && !p.sources.empty() && !model.dll_is_fresh(p)) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, col_yellow());
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted("There are unbuilt changes or the DLL does not exist. Click Rebuild.");
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
    if (!p.build_error.empty()) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, col_red());
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextWrapped("Error: %s", p.build_error.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
    if (p.build_seconds > 0.0) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%.2f s", p.build_seconds);
        info_row("Last build", buf, scale);
    }
    ImGui::Spacing();
    muted_label("Compiler output");
    if (!p.log.empty()) {
        ImGui::SameLine();
        float w = ImGui::CalcTextSize("Copy log").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        float avail = ImGui::GetContentRegionAvail().x;
        if (avail > w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - w);
        if (ImGui::SmallButton("Copy log")) {
            ImGui::SetClipboardText(p.log.c_str());
            set_status(false, "Build log copied to the clipboard.");
        }
    }
    ImGui::Spacing();
    draw_log_box(p.log, scale);
}

void App::draw_inspector() {
    const float scale = ui_scale;
    Package* pp = model.find(selected_id);
    if (!pp) {
        ImGui::Dummy(ImVec2(0.0f, 16.0f * scale));
        {
            FontScope fs(g_font_title, 26.0f);
            ImGui::TextColored(col_text(), "Welcome to ImGuiLens");
        }
        ImGui::Spacing();
        ImGui::PushTextWrapPos(760.0f * scale);
        ImGui::TextColored(col_text_dim(), "A clean test bench for Dear ImGui snippets and full projects. Import your source, run it in its own window, and export it back as .zip or .rar.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        ImGui::Spacing();
        float bh = 32.0f * scale;
        if (primary_button("Import folder...", ImVec2(0.0f, bh))) import_folder_dialog();
        ImGui::SameLine();
        if (ImGui::Button("Import archive...", ImVec2(0.0f, bh))) import_archive_dialog();
        ImGui::SameLine();
        if (ImGui::Button("Open help", ImVec2(0.0f, bh))) show_help = true;

        section_header("QUICK START");
        ImGui::PushTextWrapPos(760.0f * scale);
        ImGui::TextColored(col_text_dim(), "1.  Import a folder or archive (.zip, .rar, .7z) containing your ImGui code.");
        ImGui::Spacing();
        ImGui::TextColored(col_text_dim(), "2.  Snippets compile as DLLs and open in their own window; full projects build as standalone executables.");
        ImGui::Spacing();
        ImGui::TextColored(col_text_dim(), "3.  Select a package on the left to edit details, rebuild it, or export it as .zip / .rar.");
        ImGui::PopTextWrapPos();
        return;
    }

    Package& p = *pp;
    if (insp_for_id != p.id) sync_inspector(p);
    ImGui::PushID(p.id);

    bool compiling = (p.state == PkgState::Compiling);
    bool running = p.project_mode && project_running(p.id);

    {
        FontScope fs(g_font_bold, 12.0f);
        ImGui::TextColored(col_text_dim(), "%s", package_type_long(p));
    }
    ImGui::Spacing();
    {
        FontScope fs(g_font_title, 24.0f);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(col_text(), "%s", p.name.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::Spacing();
    {
        ImVec4 sc = p.deleting ? col_gray() : (p.imgui_source ? col_text_dim() : state_color(p.state));
        ImVec2 cur = ImGui::GetCursorScreenPos();
        float lh = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(cur.x + 4.0f * scale, cur.y + lh * 0.5f), 3.2f * scale,
                                                    ImGui::GetColorU32(sc));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 16.0f * scale);
        ImGui::TextColored(col_text_dim(), "%s", package_status_line(p, running).c_str());
        ImGui::SameLine();
        ImGui::TextColored(col_gray(), "/  workspace/packages/%s", p.folder.c_str());
    }
    ImGui::Spacing();
    ImGui::Spacing();

    float bh = 32.0f * scale;
    if (compiling) {
        if (ImGui::Button("Cancel build", ImVec2(0.0f, bh))) cancel_build(p.id);
        ImGui::SameLine();
        if (ImGui::Button("Show in Explorer", ImVec2(0.0f, bh))) reveal(p.dir);
    } else if (p.imgui_source) {
        if (primary_button("Show in Explorer", ImVec2(0.0f, bh))) reveal(p.dir);
        ImGui::SameLine();
        if (ImGui::Button("Copy path", ImVec2(0.0f, bh))) {
            ImGui::SetClipboardText(to_utf8(p.dir.wstring()).c_str());
            set_status(false, "Package path copied to the clipboard.");
        }
    } else if (p.project_mode) {
        if (running) {
            if (primary_button("Bring to front", ImVec2(0.0f, bh))) focus_project(p.id);
            ImGui::SameLine();
            if (ImGui::Button("Close window", ImVec2(0.0f, bh))) stop_project(p.id, true);
            ImGui::SameLine();
            if (ImGui::Button("Rebuild", ImVec2(0.0f, bh))) start_build(p, true);
            ImGui::SetItemTooltip("Recompile the project and launch it again when done.");
            ImGui::SameLine();
            if (ImGui::Button("Show in Explorer", ImVec2(0.0f, bh))) reveal(p.dir);
        } else {
            if (primary_button("Open window", ImVec2(0.0f, bh))) open_package(p);
            ImGui::SetItemTooltip("Launch the built project, or build it first if needed.");
            ImGui::SameLine();
            if (ImGui::Button("Rebuild", ImVec2(0.0f, bh))) start_build(p, p.visible || running);
            ImGui::SetItemTooltip("Recompile the project and launch it again when done.");
            ImGui::SameLine();
            if (ImGui::Button("Show in Explorer", ImVec2(0.0f, bh))) reveal(p.dir);
        }
    } else {
        if (p.visible) {
            if (ImGui::Button("Close window", ImVec2(0.0f, bh))) p.visible = false;
            ImGui::SameLine();
        } else if (compiling) {
        } else {
            if (primary_button("Open window", ImVec2(0.0f, bh))) open_package(p);
            ImGui::SameLine();
        }
        if (compiling) {
            if (ImGui::Button("Cancel build", ImVec2(0.0f, bh))) cancel_build(p.id);
            ImGui::SetItemTooltip("Stop compiling the .cpp files in this package.");
        } else {
            if (ImGui::Button("Rebuild", ImVec2(0.0f, bh))) start_build(p, p.visible);
            ImGui::SetItemTooltip("Recompile the .cpp files in the package and reload the snippet.");
        }
        ImGui::SameLine();
        if (ImGui::Button("Show in Explorer", ImVec2(0.0f, bh))) reveal(p.dir);
        if (!p.raw_mode && p.visible && p.state == PkgState::Ready) {
            ImGui::SameLine();
            if (ImGui::Button("Detach", ImVec2(0.0f, bh))) p.pop_out_requested = true;
            ImGui::SetItemTooltip("Move the window outside the app as an independent native window.");
        }
        if (p.crashed) {
            ImGui::Spacing();
            ImGui::TextColored(col_red(), "The last render failed; the DLL was unloaded.");
        }
    }

    ImGui::Spacing();
    ImGui::BeginDisabled(compiling || p.files_busy || p.deleting);
    if (ImGui::Button("Export .zip", ImVec2(0.0f, 30.0f * scale))) export_package_dialog(p, false);
    ImGui::SetItemTooltip("Repack this package as a .zip archive (without .tester build files).");
    ImGui::SameLine();
    if (ImGui::Button("Export .rar", ImVec2(0.0f, 30.0f * scale))) export_package_dialog(p, true);
    ImGui::SetItemTooltip("Repack this package as a .rar archive (requires WinRAR).");
    ImGui::EndDisabled();
    if (p.files_busy) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(col_yellow(), "Exporting in the background...");
    }

    draw_inspector_metadata(p);
    draw_inspector_folder(p, compiling);
    draw_inspector_compilation(p, compiling);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::Spacing();
    ImGui::BeginDisabled(compiling || p.files_busy || p.deleting);
    if (danger_button("Delete package...", ImVec2(0.0f, 30.0f * scale))) ImGui::OpenPopup("##confirm_delete");
    ImGui::EndDisabled();
    bool do_delete = false;
    if (ImGui::BeginPopupModal("##confirm_delete", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        {
            FontScope fs(g_font_bold, 16.0f);
            ImGui::TextColored(col_text(), "Delete package \"%s\"?", p.folder.c_str());
        }
        ImGui::Spacing();
        ImGui::TextColored(col_text_dim(), "workspace/packages/%s and all its contents will be deleted.", p.folder.c_str());
        ImGui::Spacing();
        ImGui::Spacing();
        if (danger_button("Delete", ImVec2(112.0f * scale, 30.0f * scale))) {
            do_delete = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(112.0f * scale, 30.0f * scale))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    int del_id = do_delete ? p.id : 0;

    ImGui::PopID();
    if (del_id) delete_package(del_id);
}

void App::draw_status_bar() {
    const float scale = ui_scale;
    const float bar_h = ImGui::GetWindowHeight();
    const float win_w = ImGui::GetWindowWidth();
    ImVec2 wp = ImGui::GetWindowPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float pad_x = 14.0f * scale;

    bool show = !status_msg.empty() && steady_seconds() < status_until;
    ImVec4 dot = show ? (status_error ? col_red() : col_green()) : col_gray();
    float dot_r = 3.0f * scale;
    dl->AddCircleFilled(ImVec2(wp.x + pad_x + dot_r, wp.y + bar_h * 0.5f), dot_r, col_u32(dot));

    std::string tc_short = model.toolchain().valid ? "MSVC x64 ready" : "Toolchain unavailable";
    const float fs = 13.0f * scale;
    ImVec2 tc_ts = text_size(g_font_body, fs, tc_short.c_str());
    float right_x = win_w - pad_x - (tc_ts.x + 11.0f * scale);

    std::string left = show ? status_msg
                            : (std::to_string(model.packages().size()) + " package" +
                               (model.packages().size() == 1 ? "" : "s"));
    float left_x = pad_x + dot_r * 2.0f + 7.0f * scale;
    float clip_r = std::max(left_x + 30.0f * scale, right_x - 12.0f * scale);
    dl->PushClipRect(ImVec2(wp.x + left_x - 1.0f, wp.y), ImVec2(wp.x + clip_r, wp.y + bar_h), true);
    ImVec2 lts = text_size(g_font_body, fs, left.c_str());
    if (g_font_body) {
        dl->AddText(g_font_body, fs, ImVec2(wp.x + left_x, wp.y + (bar_h - lts.y) * 0.5f),
                    col_u32(show ? (status_error ? col_red() : col_text()) : col_text_dim()), left.c_str());
    }
    dl->PopClipRect();

    ImVec4 tc_col = model.toolchain().valid ? col_green() : col_red();
    dl->AddCircleFilled(ImVec2(wp.x + right_x - 6.0f * scale, wp.y + bar_h * 0.5f), 2.6f * scale, col_u32(tc_col));
    if (g_font_body) {
        dl->AddText(g_font_body, fs, ImVec2(wp.x + right_x, wp.y + (bar_h - tc_ts.y) * 0.5f), col_u32(col_text_dim()), tc_short.c_str());
    }
    ImGui::SetCursorPos(ImVec2(std::max(0.0f, right_x - 4.0f * scale), 0.0f));
    ImGui::InvisibleButton("##tc_tip", ImVec2(tc_ts.x + 8.0f * scale, bar_h));
    ImGui::SetItemTooltip("%s", to_utf8(model.toolchain_detail()).c_str());

    dl->AddLine(ImVec2(wp.x, wp.y + 0.5f), ImVec2(wp.x + win_w, wp.y + 0.5f), col_u32(col_border()), 1.0f);
}

void App::draw_package_windows() {
    for (auto& up : model.packages()) {
        Package& p = *up;
        if (!p.visible) continue;
        if (p.imgui_source) continue;
        if (p.project_mode && p.state == PkgState::Ready) continue;

        std::string title = p.name + " (" + p.folder + ")###pkg" + std::to_string(p.id);

        if (p.state == PkgState::Ready && p.module) {
            if (p.raw_mode) {
                ImGuiContext* g = ImGui::GetCurrentContext();
                std::unordered_set<unsigned int> host_windows;
                for (ImGuiWindow* w : g->Windows)
                    if (w->Active) host_windows.insert(w->ID);
                model.call_render(p);
                if (p.state == PkgState::Ready && p.module) {
                    auto& known = raw_known[p.id];
                    const ImGuiViewport* mvp = ImGui::GetMainViewport();
                    for (ImGuiWindow* w : g->Windows) {
                        if (!w->Active || host_windows.count(w->ID)) continue;
                        if (w->ParentWindow != nullptr) continue;
                        if (w->Flags & (ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_Popup | ImGuiWindowFlags_ChildWindow)) continue;
                        if (!known.insert(w->ID).second) continue;
                        float idx = std::fmod((float)(known.size() - 1), 6.0f);
                        ImVec2 pos(mvp->WorkPos.x + mvp->WorkSize.x * 0.50f + idx * 30.0f * ui_scale,
                                   mvp->WorkPos.y + 80.0f * ui_scale + idx * 30.0f * ui_scale);
                        ImGui::SetWindowPos(w, pos);
                    }
                }
                continue;
            }

            ImGuiViewport* mvp = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(
                ImVec2(mvp->WorkPos.x + mvp->WorkSize.x * 0.58f + (float)(p.id % 4) * 30.0f * ui_scale,
                       mvp->WorkPos.y + mvp->WorkSize.y * 0.42f + (float)(p.id % 4) * 30.0f * ui_scale),
                ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
            if (p.pop_out_requested) {
                float off = (float)(p.id % 5) * 34.0f * ui_scale;
                ImVec2 pos(std::max(mvp->WorkPos.x + 20.0f, mvp->WorkPos.x + mvp->WorkSize.x - 500.0f * ui_scale - off),
                           mvp->WorkPos.y + 60.0f * ui_scale + off);
                ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
                p.pop_out_requested = false;
            }
            if (p.bring_back_requested) {
                ImVec2 pos(mvp->WorkPos.x + mvp->WorkSize.x * 0.35f + (float)(p.id % 5) * 30.0f,
                           mvp->WorkPos.y + 90.0f + (float)(p.id % 5) * 30.0f);
                ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
                p.bring_back_requested = false;
            }
            ImGui::SetNextWindowSize(ImVec2(460.0f * ui_scale, 360.0f * ui_scale), ImGuiCond_FirstUseEver);
            bool open = true;
            if (ImGui::Begin(title.c_str(), &open)) {
                model.call_render(p);
            }
            ImGui::End();
            if (!open) p.visible = false;
            continue;
        }

        ImGui::SetNextWindowSize(ImVec2(480.0f * ui_scale, 320.0f * ui_scale), ImGuiCond_FirstUseEver);
        bool open = true;
        if (ImGui::Begin(title.c_str(), &open)) {
            if (p.state == PkgState::Compiling) {
                ImGui::TextUnformatted(p.project_mode ? "Compiling the project (this may take a while)..." : "Compiling the snippet...");
                ImGui::ProgressBar(-1.0f * (float)ImGui::GetTime(), ImVec2(-1.0f, 0.0f), "");
                ImGui::Spacing();
                ImGui::TextWrapped("Source: %s", p.entry.c_str());
                if (ImGui::Button("Cancel compilation")) cancel_build(p.id);
            } else if (p.state == PkgState::Error) {
                ImGui::PushStyleColor(ImGuiCol_Text, col_red());
                ImGui::TextUnformatted("The package could not be run.");
                ImGui::PopStyleColor();
                if (!p.build_error.empty()) ImGui::TextWrapped("%s", p.build_error.c_str());
                if (!p.log.empty()) {
                    ImGui::Spacing();
                    ImGui::BeginChild("##pkglog", ImVec2(-1.0f, 150.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
                    ImGui::TextUnformatted(p.log.c_str());
                    ImGui::EndChild();
                }
                if (ImGui::Button("Rebuild")) start_build(p, true);
                ImGui::SameLine();
                if (ImGui::Button("Close")) p.visible = false;
            } else {
                ImGui::TextDisabled("Package not loaded.");
                if (ImGui::Button("Compile and open")) open_package(p);
            }
        }
        ImGui::End();
        if (!open) p.visible = false;
    }
}

namespace {
void bullet_wrapped(const char* text) {
    ImGui::Bullet();
    ImGui::SameLine();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextWrapped("%s", text);
    ImGui::PopTextWrapPos();
}
}

void App::draw_help_window() {
    if (!show_help) return;
    ImGui::SetNextWindowSize(ImVec2(680.0f * ui_scale, 580.0f * ui_scale), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("How ImGuiLens works", &show_help)) {
        ImGui::TextWrapped("ImGuiLens compiles your ImGui snippets into a DLL that links against imgui_core.dll and runs the exported function "
                           "inside its own ImGui context, in one or more windows.");
        ImGui::SeparatorText("Supported inputs");
        bullet_wrapped("Folder with .cpp / .h files (copied to workspace/packages).");
        bullet_wrapped(".zip (tar.exe / Expand-Archive), .rar (WinRAR UnRAR or 7-Zip), .7z and .tar archives. Encrypted .zip/.7z without 7-Zip installed use a portable 7za.exe downloaded once into %LOCALAPPDATA%\\ImGuiLens\\tools.");
        bullet_wrapped("Password-protected .rar / .7z / .zip archives ask for the password before extracting.");
        bullet_wrapped("Crack button (password prompt): downloads John the Ripper once into %LOCALAPPDATA%\\ImGuiLens\\crack, tries its built-in wordlist against .rar / .zip / .7z (portable Perl is fetched too for .7z, and 7-Zip's 7zr is used to unpack John) and fills in the password it finds. It runs in the background; Cancel stops it and removes the partial download or cracking process.");
        bullet_wrapped("Precompiled DLL: if there are no .cpp files, the package .dll is loaded directly.");
        bullet_wrapped("Dear ImGui extraction: if the imported folder or archive is a full application source with an embedded Dear ImGui source tree (for example libs\\imgui, vendor\\imgui or thirdparty\\imgui), only the Dear ImGui source is kept. A clean library package is created (core files, backends, misc, examples, docs, license) and the rest of the application is ignored.");
        bullet_wrapped("Full ImGui project: if the package brings its own main() / WinMain / wWinMain (or a .vcxproj / CMakeLists.txt), it is compiled as a standalone executable and opened in its own native window. Its .vcxproj / CMakeLists.txt sources, includes, defines and libraries are respected. Utility mains (misc, tools, docs, vendored examples) are ignored.");
        bullet_wrapped("If a project does not include its font data (fonts_data.cpp), a substitute is generated using a system TTF font.");
        ImGui::SeparatorText("Snippet contract");
        ImGui::TextWrapped("Body mode (recommended): write ImGui calls directly. The app generates the exported function:");
        ImGui::PushStyleColor(ImGuiCol_Text, col_accent());
        ImGui::TextUnformatted("    ImGui::Text(\"Hello from my snippet\");\n    ImGui::SliderFloat(\"Value\", &value, 0.0f, 1.0f);");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::TextWrapped("Function mode: export your own function (detected by __declspec(dllexport)):");
        ImGui::PushStyleColor(ImGuiCol_Text, col_accent());
        ImGui::TextUnformatted("    extern \"C\" __declspec(dllexport) void render() { ... }");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::TextWrapped("Recognized names when loading a DLL: imgui_lens_render, render, render_ui, draw_ui, RenderUI, imgui_render, Render, Draw, ui.");
        ImGui::TextWrapped("If your code calls ImGui::Begin(...) / ImGui::ShowDemoWindow() on its own, the app detects it and marks it as "
                           "\"own windows\" mode: it runs without wrapping.");
        ImGui::SeparatorText("Multiple windows");
        bullet_wrapped("Each loaded snippet has its own ImGui window.");
        bullet_wrapped("Drag a window outside the main window (or click \"Detach\") to turn it into a native Windows window.");
        bullet_wrapped("\"Packages > Gather windows\" brings them back into the main window.");
        bullet_wrapped("Full projects run as independent processes with their own window: \"Close window\" closes them and \"Rebuild\" builds and launches them again. You can have several open at once.");
        ImGui::SeparatorText("Details, folders and export");
        bullet_wrapped("Details: display name, author, version, tags and description are stored in package.meta.");
        bullet_wrapped("Rename folder: changes workspace/packages/<folder> and automatically reloads the DLL.");
        bullet_wrapped("Export .zip / .rar: repacks the selected package with a single top-level folder. Build metadata (.tester) and VCS folders are left out, so the archive is ready to share or import again. RAR export requires WinRAR to be installed; ZIP works out of the box.");
        ImGui::SeparatorText("Requirements");
        bullet_wrapped("Compiling: Visual Studio with MSVC x64 + Windows SDK 10 (cl.exe).");
        bullet_wrapped(".zip import: tar.exe or PowerShell (included in Windows). .rar import: WinRAR UnRAR or 7-Zip. .7z or encrypted .zip without 7-Zip: a portable 7za.exe is downloaded once into %LOCALAPPDATA%\\ImGuiLens\\tools.");
    }
    ImGui::End();
}

void App::begin_crack() {
    if (!pw_open || pw_busy || pw_crack_busy || pw_path.empty()) return;
    std::string fname = to_utf8(pw_path.filename().wstring());
    pw_error.clear();
    pw_crack_msg.clear();
    pw_crack_msg_ok = false;
    pw_crack_busy = true;
    ++pw_crack_gen;
    uint64_t gen = pw_crack_gen;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    auto stage = std::make_shared<std::atomic<int>>((int)crack::Stage::Preparing);
    pw_crack_cancel = cancel;
    pw_crack_stage = stage;
    pw_crack_started = steady_seconds();
    fs::path path = pw_path;
    AppModel* mdl = &model;
    auto out = std::make_shared<crack::Result>();
    set_status(false, "Cracking " + (fname.empty() ? std::string("the archive") : fname) +
                          " in the background with John the Ripper...");
    model.post_background(
        [path, cancel, stage, mdl, out]() {
            *out = crack::crack_archive(path, cancel.get(), &mdl->background_cancel(), stage.get());
        },
        [this, gen, fname, out]() {
            if (gen != pw_crack_gen) return;
            pw_crack_busy = false;
            pw_crack_cancel.reset();
            pw_crack_stage.reset();
            if (out->cancelled) return;
            if (out->ok) {
                if (out->password.find('"') != std::string::npos) {
                    pw_crack_msg_ok = false;
                    pw_crack_msg = "Password found: " + out->password;
                    pw_error = "The found password contains a double quote and cannot be used.";
                    set_status(true, "Password found for " + (fname.empty() ? std::string("the archive") : fname) +
                                         ", but it cannot be used (it contains a double quote).");
                } else {
                    pw_buf = out->password;
                    pw_focus = true;
                    pw_error.clear();
                    pw_crack_msg_ok = true;
                    pw_crack_msg = "Password found: " + out->password;
                    set_status(false, "Password found for " + (fname.empty() ? std::string("the archive") : fname) +
                                          ". Click Extract to open it.");
                }
                return;
            }
            std::string msg = to_utf8(out->error);
            if (msg.empty()) msg = "Cracking failed.";
            pw_crack_msg_ok = false;
            pw_crack_msg = msg;
            pw_error.clear();
            set_status(true, "Crack failed: " + msg);
        });
}

void App::draw_password_modal() {
    static const char* kPopupId = "Archive password###archive_password";
    if (pw_open_requested) {
        ImGui::OpenPopup(kPopupId);
        pw_open_requested = false;
    }
    if (!pw_open && !pw_close_requested) return;

    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(480.0f * ui_scale, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
    bool closed_now = false;
    if (ImGui::BeginPopupModal(kPopupId, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (pw_close_requested || !pw_open) {
            pw_close_requested = false;
            pw_open = false;
            ImGui::CloseCurrentPopup();
            closed_now = true;
        } else {
            std::string fname = to_utf8(pw_path.filename().wstring());
            const bool locked = pw_busy || pw_crack_busy;
            {
                FontScope fs(g_font_bold, 17.0f);
                ImGui::TextColored(col_text(), "Password required");
            }
            ImGui::Spacing();
            ImGui::PushTextWrapPos(430.0f * ui_scale);
            ImGui::TextColored(col_text_dim(), "\"%s\" is encrypted. Enter its password, or click Crack to try to recover it with John the Ripper.",
                               fname.c_str());
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            ImGui::Spacing();
            if (locked) ImGui::BeginDisabled();
            if (pw_focus && !locked) {
                ImGui::SetKeyboardFocusHere();
                pw_focus = false;
            }
            bool enter = ImGui::InputTextWithHint("##archive_pw", "Password", &pw_buf,
                                                  ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
            if (locked) ImGui::EndDisabled();
            bool submit = enter && !locked;
            if (!pw_error.empty()) ImGui::TextColored(col_red(), "%s", pw_error.c_str());
            if (pw_crack_busy) {
                int st = pw_crack_stage ? pw_crack_stage->load(std::memory_order_relaxed) : 0;
                double elapsed = steady_seconds() - pw_crack_started;
                ImGui::TextDisabled("%s (%.0fs)", crack::stage_label(st), elapsed);
                ImGui::TextDisabled("This can take a while. Click Cancel to stop.");
            } else if (!pw_crack_msg.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, pw_crack_msg_ok ? col_green() : col_red());
                ImGui::TextWrapped("%s", pw_crack_msg.c_str());
                ImGui::PopStyleColor();
            }
            ImGui::Spacing();
            if (pw_busy) {
                ImGui::TextDisabled("Extracting...");
            } else {
                const ImVec2 btn(112.0f * ui_scale, 30.0f * ui_scale);
                if (pw_crack_busy) {
                    ImGui::BeginDisabled();
                    ImGui::Button("Extract", btn);
                    ImGui::SameLine();
                    ImGui::Button("Cracking...", btn);
                    ImGui::EndDisabled();
                } else {
                    if (primary_button("Extract", btn)) submit = true;
                    ImGui::SameLine();
                    if (ImGui::Button("Crack", btn)) begin_crack();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel", btn)) {
                    std::fill(pw_buf.begin(), pw_buf.end(), '\0');
                    pw_buf.clear();
                    pw_error.clear();
                    pw_open = false;
                    pw_busy = false;
                    pw_focus = false;
                    ImGui::CloseCurrentPopup();
                    closed_now = true;
                    set_status(false, "Import cancelled" + (fname.empty() ? std::string(".") : ": " + fname + "."));
                }
            }

            if (submit && !pw_busy && !pw_crack_busy && pw_open) {
                if (pw_buf.empty()) {
                    pw_error = "Enter the password.";
                    pw_focus = true;
                } else if (pw_buf.find('"') != std::string::npos) {
                    pw_error = "The password cannot contain double quotes.";
                    pw_focus = true;
                } else {
                    pw_error.clear();
                    pw_crack_msg.clear();
                    pw_busy = true;
                    fs::path p = pw_path;
                    std::wstring pwd = to_wide(pw_buf);
                    begin_import(p, pwd);
                }
            }
        }
        ImGui::EndPopup();
    } else if (!pw_open) {
        pw_close_requested = false;
        closed_now = true;
    }
    if (closed_now) {
        pw_close_requested = false;
        ++pw_crack_gen;
        if (pw_crack_cancel) pw_crack_cancel->store(true);
        pw_crack_busy = false;
        pw_crack_cancel.reset();
        pw_crack_stage.reset();
        pw_crack_msg.clear();
        pw_crack_msg_ok = false;
        if (!pw_open) {
            std::fill(pw_buf.begin(), pw_buf.end(), '\0');
            pw_buf.clear();
            pw_error.clear();
            pw_busy = false;
            pw_focus = false;
        }
        process_import_queue();
    }
}

void App::draw_ui() {
    poll_procs();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float scale = ui_scale;
    const float frame = 2.0f * scale;
    const float radius = IsZoomed(hwnd) ? 0.0f : 10.0f * scale;
    const float title_h = 42.0f * scale;
    const float status_h = 30.0f * scale;
    const float left_w = 304.0f * scale;
    const ImVec2 vsize = vp->Size;
    const float inner_w = vsize.x - frame * 2.0f;
    const float inner_h = vsize.y - frame * 2.0f;

    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vsize);
    ImGuiWindowFlags main_flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                  ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
                                  ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, col_bg());
    ImGui::Begin("##MainShell", nullptr, main_flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    ImGui::SetCursorPos(ImVec2(frame, frame));
    draw_menu_bar();

    float top = frame + title_h;
    float content_h = inner_h - title_h - status_h;

    if (!model.toolchain().valid) {
        float banner_h = 32.0f * scale;
        ImGui::SetCursorPos(ImVec2(frame, top));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.175f, 0.095f, 0.105f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * scale, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::BeginChild("##toolchain_warn", ImVec2(inner_w, banner_h), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        float th = ImGui::GetTextLineHeight();
        ImGui::SetCursorPosY((banner_h - th) * 0.5f);
        ImGui::TextColored(ImVec4(0.96f, 0.70f, 0.70f, 1.0f), "MSVC x64 + Windows SDK 10 was not found. Snippets cannot be compiled, but packages can still be managed.");
        ImGui::SetItemTooltip("%s", to_utf8(model.toolchain_detail()).c_str());
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
        top += banner_h;
        content_h -= banner_h;
    }
    if (content_h < 80.0f * scale) content_h = 80.0f * scale;

    ImGui::SetCursorPos(ImVec2(frame, top));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col_panel());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * scale, 14.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::BeginChild("##leftpane", ImVec2(left_w, content_h), ImGuiChildFlags_AlwaysUseWindowPadding);
    draw_left_pane();
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    ImGui::SetCursorPos(ImVec2(frame + left_w, top));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col_bg());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(26.0f * scale, 18.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::BeginChild("##rightpane", ImVec2(inner_w - left_w, content_h), ImGuiChildFlags_AlwaysUseWindowPadding);
    draw_inspector();
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    ImGui::SetCursorPos(ImVec2(frame, frame + inner_h - status_h));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col_panel());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::BeginChild("##statusbar", ImVec2(inner_w, status_h), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    draw_status_bar();
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    draw_password_modal();

    ImGui::End();

    if (show_help) draw_help_window();
    if (show_demo) ImGui::ShowDemoWindow(&show_demo);
    draw_package_windows();

    ImDrawList* fg = ImGui::GetForegroundDrawList();
    ImVec2 o = vp->Pos;
    fg->AddRect(o, ImVec2(o.x + vsize.x, o.y + vsize.y), IM_COL32(247, 247, 249, 255), radius, 0, 2.0f * scale);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    ImGui_ImplWin32_EnableDpiAwareness();
    float main_scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY));

    HICON icon_big = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                       GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    HICON icon_small = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                         GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    WNDCLASSEXW wc = {sizeof(wc), CS_CLASSDC, WndProc, 0L, 0L, hInstance, icon_big, LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr,
                      L"ImGuiLensWndClass", icon_small};
    RegisterClassExW(&wc);
    RECT work{0, 0, 1280, 720};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int work_w = work.right - work.left, work_h = work.bottom - work.top;
    int win_w = std::min((int)(1360 * main_scale), std::max(640, work_w - 40));
    int win_h = std::min((int)(840 * main_scale), std::max(480, work_h - 40));
    int win_x = work.left + (work_w - win_w) / 2, win_y = work.top + (work_h - win_h) / 2;
    const DWORD win_style = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"ImGuiLens", win_style, win_x, win_y, win_w, win_h, nullptr, nullptr, wc.hInstance, nullptr);
    if (icon_big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon_big);
    if (icon_small) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon_small);
    DWORD corner_pref = 2;
    DwmSetWindowAttribute(hwnd, 33 , &corner_pref, sizeof(corner_pref));

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        CoUninitialize();
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
    io.ConfigWindowsMoveFromTitleBarOnly = true;

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.ChildRounding = 0.0f;
    style.FrameRounding = 5.0f;
    style.PopupRounding = 7.0f;
    style.ScrollbarRounding = 6.0f;
    style.GrabRounding = 5.0f;
    style.TabRounding = 6.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;
    style.ScrollbarSize = 11.0f;
    style.GrabMinSize = 11.0f;
    style.WindowPadding = ImVec2(16.0f, 12.0f);
    style.FramePadding = ImVec2(10.0f, 5.0f);
    style.ItemSpacing = ImVec2(10.0f, 8.0f);
    style.ItemInnerSpacing = ImVec2(8.0f, 6.0f);
    style.IndentSpacing = 18.0f;
    style.DisabledAlpha = 0.42f;

    const ImVec4 accent(0.94f, 0.95f, 0.96f, 1.0f);
    auto& colors = style.Colors;
    colors[ImGuiCol_Text] = ImVec4(0.93f, 0.94f, 0.95f, 1.00f);
    colors[ImGuiCol_TextDisabled] = ImVec4(0.50f, 0.52f, 0.56f, 1.00f);
    colors[ImGuiCol_WindowBg] = ImVec4(0.075f, 0.079f, 0.090f, 1.00f);
    colors[ImGuiCol_ChildBg] = ImVec4(0.092f, 0.097f, 0.110f, 1.00f);
    colors[ImGuiCol_PopupBg] = ImVec4(0.135f, 0.142f, 0.162f, 1.00f);
    colors[ImGuiCol_Border] = ImVec4(0.168f, 0.176f, 0.200f, 1.00f);
    colors[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_FrameBg] = ImVec4(0.060f, 0.064f, 0.074f, 1.00f);
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.080f, 0.085f, 0.098f, 1.00f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.096f, 0.102f, 0.118f, 1.00f);
    colors[ImGuiCol_TitleBg] = ImVec4(0.092f, 0.097f, 0.110f, 1.00f);
    colors[ImGuiCol_TitleBgActive] = ImVec4(0.110f, 0.116f, 0.132f, 1.00f);
    colors[ImGuiCol_MenuBarBg] = ImVec4(0.092f, 0.097f, 0.110f, 1.00f);
    colors[ImGuiCol_ScrollbarBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.22f, 0.23f, 0.26f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.30f, 0.31f, 0.35f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.40f, 0.42f, 0.47f, 1.00f);
    colors[ImGuiCol_CheckMark] = accent;
    colors[ImGuiCol_SliderGrab] = accent;
    colors[ImGuiCol_SliderGrabActive] = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    colors[ImGuiCol_Button] = ImVec4(0.140f, 0.147f, 0.166f, 1.00f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(0.190f, 0.199f, 0.224f, 1.00f);
    colors[ImGuiCol_ButtonActive] = ImVec4(0.232f, 0.243f, 0.273f, 1.00f);
    colors[ImGuiCol_Header] = ImVec4(1.0f, 1.0f, 1.0f, 0.07f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(1.0f, 1.0f, 1.0f, 0.11f);
    colors[ImGuiCol_HeaderActive] = ImVec4(1.0f, 1.0f, 1.0f, 0.15f);
    colors[ImGuiCol_Separator] = ImVec4(0.168f, 0.176f, 0.200f, 1.00f);
    colors[ImGuiCol_SeparatorHovered] = ImVec4(0.94f, 0.95f, 0.96f, 0.45f);
    colors[ImGuiCol_SeparatorActive] = accent;
    colors[ImGuiCol_ResizeGrip] = ImVec4(1.0f, 1.0f, 1.0f, 0.10f);
    colors[ImGuiCol_ResizeGripHovered] = ImVec4(1.0f, 1.0f, 1.0f, 0.35f);
    colors[ImGuiCol_ResizeGripActive] = accent;
    colors[ImGuiCol_Tab] = ImVec4(0.092f, 0.097f, 0.110f, 1.0f);
    colors[ImGuiCol_TabHovered] = ImVec4(1.0f, 1.0f, 1.0f, 0.12f);
    colors[ImGuiCol_TabSelected] = ImVec4(0.110f, 0.116f, 0.132f, 1.0f);
    colors[ImGuiCol_TextSelectedBg] = ImVec4(1.0f, 1.0f, 1.0f, 0.22f);
    colors[ImGuiCol_NavCursor] = accent;
    colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.02f, 0.022f, 0.026f, 0.66f);
    style.ScaleAllSizes(main_scale);
    style.FontScaleDpi = main_scale;
    io.ConfigDpiScaleFonts = true;
    io.ConfigDpiScaleViewports = true;
    style.FontSizeBase = 16.0f;

    g_font_body = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 16.0f);
    if (!g_font_body) g_font_body = io.Fonts->AddFontDefault();
    g_font_bold = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeuib.ttf", 16.0f);
    if (!g_font_bold) g_font_bold = g_font_body;
    g_font_title = g_font_bold;

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    App app;
    app.ui_scale = main_scale;
    app.init(hwnd);
    app.imgui_ini_path = to_utf8((AppModel::workspace_dir() / L"imgui.ini").wstring());
    io.IniFilename = app.imgui_ini_path.c_str();

    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv) {
            for (int i = 1; i < argc; ++i) app.import_and_open(fs::path(argv[i]));
            LocalFree(argv);
        }
    }

    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    bool done = false;
    while (!done) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;

        if (g_SwapChainOccluded && g_pSwapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) {
            Sleep(10);
            continue;
        }
        g_SwapChainOccluded = false;

        if (g_ResizeWidth != 0 && g_ResizeHeight != 0) {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, g_ResizeWidth, g_ResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_ResizeWidth = g_ResizeHeight = 0;
            CreateRenderTarget();
        }

        app.poll_jobs();

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        app.draw_ui();

        if (app.quit_requested) {
            ImGui::EndFrame();
            done = true;
            break;
        }

        ImGui::Render();
        const float clear_color[4] = {0.075f, 0.079f, 0.090f, 1.0f};
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear_color);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
        }

        HRESULT hr = g_pSwapChain->Present(1, 0);
        g_SwapChainOccluded = (hr == DXGI_STATUS_OCCLUDED);
    }

    app.shutdown();

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    CoUninitialize();
    return 0;
}

static bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT createDeviceFlags = 0;
    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    HRESULT res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags, featureLevelArray, 2,
                                                D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res == DXGI_ERROR_UNSUPPORTED) {
        res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createDeviceFlags, featureLevelArray, 2,
                                            D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    }
    if (res != S_OK) return false;

    IDXGIFactory* pSwapChainFactory = nullptr;
    if (SUCCEEDED(g_pSwapChain->GetParent(IID_PPV_ARGS(&pSwapChainFactory)))) {
        pSwapChainFactory->MakeWindowAssociation(hWnd, DXGI_MWA_NO_ALT_ENTER);
        pSwapChainFactory->Release();
    }
    CreateRenderTarget();
    return true;
}

static void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

static void CreateRenderTarget() {
    ID3D11Texture2D* pBackBuffer = nullptr;
    if (g_pSwapChain && SUCCEEDED(g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer)))) {
        g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
        pBackBuffer->Release();
    }
}

static void CleanupRenderTarget() {
    if (g_mainRenderTargetView) { g_mainRenderTargetView->Release(); g_mainRenderTargetView = nullptr; }
}

static void update_window_region(HWND hWnd) {
    static bool busy = false;
    static LONG last_w = -1, last_h = -1;
    static int last_r = -1;
    static bool last_square = true;
    if (busy || !hWnd || !IsWindow(hWnd)) return;
    busy = true;
    if (IsZoomed(hWnd) || IsIconic(hWnd)) {
        if (!last_square) {
            SetWindowRgn(hWnd, nullptr, TRUE);
            last_square = true;
            last_w = last_h = -1;
        }
        busy = false;
        return;
    }
    RECT rc;
    if (GetWindowRect(hWnd, &rc)) {
        LONG w = rc.right - rc.left, h = rc.bottom - rc.top;
        UINT dpi = GetDpiForWindow(hWnd);
        int r = (int)(10.0f * (float)(dpi ? dpi : 96) / 96.0f + 0.5f);
        if (w > 0 && h > 0 && (w != last_w || h != last_h || r != last_r || last_square)) {
            HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, r * 2, r * 2);
            if (rgn && SetWindowRgn(hWnd, rgn, TRUE)) {
                last_w = w;
                last_h = h;
                last_r = r;
                last_square = false;
            } else if (rgn) {
                DeleteObject(rgn);
            }
        }
    }
    busy = false;
}

static LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return true;

    switch (msg) {
        case WM_NCCALCSIZE:
            if (wParam == TRUE) return 0;
            break;
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = (MINMAXINFO*)lParam;
            HMONITOR mon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi)) {
                mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
            }
            UINT dpi = GetDpiForWindow(hWnd);
            float s = (float)(dpi ? dpi : 96) / 96.0f;
            mmi->ptMinTrackSize.x = (LONG)(880.0f * s);
            mmi->ptMinTrackSize.y = (LONG)(560.0f * s);
            return 0;
        }
        case WM_NCHITTEST: {
            if (IsZoomed(hWnd)) return HTCLIENT;
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            RECT rc;
            GetWindowRect(hWnd, &rc);
            UINT dpi = GetDpiForWindow(hWnd);
            float s = (float)(dpi ? dpi : 96) / 96.0f;
            int bw = (int)(6.0f * s + 0.5f);
            bool left = pt.x < rc.left + bw, right = pt.x >= rc.right - bw;
            bool top = pt.y < rc.top + bw, bottom = pt.y >= rc.bottom - bw;
            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
            return HTCLIENT;
        }
        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) return 0;
            g_ResizeWidth = (UINT)LOWORD(lParam);
            g_ResizeHeight = (UINT)HIWORD(lParam);
            update_window_region(hWnd);
            return 0;
        case WM_WINDOWPOSCHANGED: {
            LRESULT r = DefWindowProcW(hWnd, msg, wParam, lParam);
            update_window_region(hWnd);
            return r;
        }
        case WM_SYSCOMMAND:
            if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}
