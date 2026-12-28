#pragma once

#include "snippet_compiler.h"

#include <atomic>
#include <filesystem>

CompileResult run_project_build(const Toolchain& tc,
                                const std::filesystem::path& pkg_dir,
                                const std::filesystem::path& entry_path,
                                std::atomic<bool>* cancel);

std::filesystem::path project_output_dir(const std::filesystem::path& pkg_dir);
std::filesystem::path project_exe_path(const std::filesystem::path& pkg_dir);
