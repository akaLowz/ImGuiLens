#pragma once
#include "archive.h"
#include "snippet_compiler.h"
#include "util.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

enum class PkgState { Idle, Compiling, Ready, Error };

struct Package {
    int id = 0;
    std::string folder;
    std::filesystem::path dir;

    std::string name;
    std::string author;
    std::string version = "1.0.0";
    std::string description;
    std::string tags;

    std::string entry;
    bool entry_manual = false;
    bool raw_mode = false;
    bool project_mode = false;
    bool imgui_source = false;
    std::string imgui_version;

    PkgState state = PkgState::Idle;
    std::string log;
    double build_seconds = 0.0;
    std::string build_error;
    bool visible = false;
    bool pending_open = false;
    bool pop_out_requested = false;
    bool bring_back_requested = false;
    HMODULE module = nullptr;
    void* render_fn = nullptr;
    bool crashed = false;

    std::vector<std::string> sources;
    std::vector<std::string> dlls;
    bool has_built_dll = false;

    bool deleting = false;
    bool files_busy = false;

    mutable bool fresh_known = false;
    mutable bool fresh_value = false;
    mutable double fresh_at = 0.0;
};

struct ImportResult {
    bool ok = false;
    int pkg_id = 0;
    std::wstring error;
};

struct BuildInput {
    int pkg_id = 0;
    std::filesystem::path pkg_dir;
    std::filesystem::path entry_path;
    bool snippet_mode = true;
    std::vector<std::filesystem::path> extra_sources;
};

class AppModel {
public:
    AppModel();
    ~AppModel();
    AppModel(const AppModel&) = delete;
    AppModel& operator=(const AppModel&) = delete;

    void init();
    const Toolchain& toolchain() const { return tc_; }
    const std::wstring& toolchain_detail() const { return tc_detail_; }

    std::vector<std::unique_ptr<Package>>& packages() { return packages_; }
    Package* find(int id);

    struct PreparedImport {
        bool ok = false;
        std::wstring error;
        std::filesystem::path dest;
        std::string display_name;
        bool internal_folder = false;
        bool needs_password = false;
        bool wrong_password = false;
        bool imgui_only = false;
        std::string imgui_from;
    };
    PreparedImport prepare_import(const std::filesystem::path& path,
                                  const std::atomic<bool>* cancel = nullptr,
                                  const std::wstring& password = L"") const;
    ImportResult register_import(const PreparedImport& prep);
    ImportResult import_source_file(const std::filesystem::path& file);

    bool save_meta(Package& p, std::wstring* err = nullptr);
    void load_meta(Package& p);
    void rescan(Package& p);
    std::string choose_entry(const Package& p) const;
    bool detect_raw_mode(const std::filesystem::path& file) const;

    bool rename_folder(Package& p, const std::string& new_name, std::wstring* err);
    static bool remove_tree(const std::filesystem::path& dir, const std::atomic<bool>* cancel, std::wstring* err);

    bool detach_package(int id);
    void invalidate_fresh(const Package& p) const;

    void post_background(std::function<void()> work, std::function<void()> ui_done);
    std::atomic<bool>& background_cancel() { return bg_cancel_; }
    void stop_background();
    void poll_background();

    std::filesystem::path built_dll_path(const Package& p) const;
    std::filesystem::path active_dll_path(const Package& p) const;
    bool dll_is_fresh(const Package& p) const;
    bool load_dll(Package& p, std::wstring* err = nullptr);
    void unload_dll(Package& p);
    bool call_render(Package& p);

    static std::filesystem::path exe_dir();
    static std::filesystem::path workspace_dir();
    static std::filesystem::path packages_dir();
    static std::filesystem::path meta_path(const Package& p);
    static std::filesystem::path build_dir(const Package& p);
    static std::filesystem::path project_exe_path(const Package& p);

    BuildInput make_build_input(const Package& p) const;

private:
    Package* add_package_from_dir(const std::filesystem::path& dir, const std::string& default_name,
                                  bool imgui_only = false, const std::string& imgui_from = std::string());

    void start_bg_worker();
    void bg_worker();

    std::vector<std::unique_ptr<Package>> packages_;
    int next_id_ = 1;
    Toolchain tc_;
    std::wstring tc_detail_;

    std::thread bg_thread_;
    std::mutex bg_mu_;
    std::condition_variable bg_cv_;
    std::deque<std::pair<std::function<void()>, std::function<void()>>> bg_queue_;
    std::vector<std::function<void()>> bg_done_;
    bool bg_stop_ = false;
    std::atomic<bool> bg_cancel_{false};
};

bool is_skipped_package_dir(const std::wstring& name);

bool package_uses_wrapper(const Package& p);
CompileResult run_package_build(const Toolchain& tc,
                                const BuildInput& in,
                                const std::filesystem::path& imgui_include_dir,
                                const std::filesystem::path& imgui_lib_dir,
                                std::atomic<bool>* cancel);
