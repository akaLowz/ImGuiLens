#pragma once

#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

struct Toolchain {
    bool valid = false;
    std::wstring cl_exe;
    std::wstring bin_dir;
    std::wstring include_dirs;
    std::wstring lib_dirs;
    std::wstring vs_install;
    std::wstring msbuild_exe;
    std::wstring detail;
};

struct ProcessResult {
    bool started = false;
    bool cancelled = false;
    unsigned long exit_code = 1;
    std::wstring error;
    std::string output;
};

ProcessResult run_process_capture(const std::wstring& cmdline,
                                  const std::wstring& cwd,
                                  const std::vector<std::pair<std::wstring, std::wstring>>& env_overrides,
                                  std::atomic<bool>* cancel,
                                  unsigned long extra_flags = 0);

struct CompileResult {
    bool ok = false;
    bool cancelled = false;
    double seconds = 0.0;
    std::string log;
    std::wstring error;
};

Toolchain find_toolchain();

CompileResult compile_snippet(const Toolchain& tc,
                              const std::filesystem::path& src_path,
                              const std::filesystem::path& dll_path,
                              const std::filesystem::path& obj_path,
                              const std::filesystem::path& imgui_include_dir,
                              const std::filesystem::path& imgui_lib_dir,
                              std::atomic<bool>* cancel);

CompileResult compile_sources(const Toolchain& tc,
                              const std::vector<std::filesystem::path>& sources,
                              const std::filesystem::path& dll_path,
                              const std::filesystem::path& obj_dir,
                              const std::filesystem::path& imgui_include_dir,
                              const std::filesystem::path& imgui_lib_dir,
                              std::atomic<bool>* cancel,
                              const std::vector<std::filesystem::path>& extra_include_dirs = {});
