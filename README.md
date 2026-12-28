<div align="center">

# ImGuiLens

**Drop in Dear ImGui code. Watch it compile and run — instantly.**

A lightweight Windows workbench that turns loose ImGui snippets, archives and full projects into live, inspectable windows.

[![Download](https://img.shields.io/badge/Download-v1.0.0%20%C2%B7%20Windows%20x64-2ea043?style=for-the-badge&logo=windows11&logoColor=white)](https://github.com/akaLowz/ImGuiLens/releases/latest)
[![GitHub stars](https://img.shields.io/github/stars/akaLowz/ImGuiLens?style=for-the-badge&logo=github&label=Stars&color=f5c542)](https://github.com/akaLowz/ImGuiLens/stargazers)
[![Platform](https://img.shields.io/badge/Platform-Windows%2010%20%7C%2011-0078D6?style=for-the-badge&logo=windows&logoColor=white)](#runtime-requirements)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](#build-from-source)
[![Dear ImGui](https://img.shields.io/badge/Dear%20ImGui-1.93.2-ff69b4?style=for-the-badge)](https://github.com/ocornut/imgui)
[![License](https://img.shields.io/badge/License-MIT-3da639?style=for-the-badge)](LICENSE)

![ImGuiLens screenshot](docs/screenshot.png)

</div>

## Why ImGuiLens?

Testing a Dear ImGui snippet usually means creating a project, wiring up Win32 and DirectX 11, copying headers around and compiling again and again. **ImGuiLens removes that loop.**

Import a folder, a `.zip`, `.rar`, `.7z` or `.tar`, or just a loose `.cpp` file. ImGuiLens picks the entry point, compiles it with your installed MSVC toolchain, and opens the result in a dark, modern ImGui workspace. Every package stays in a workspace where you can inspect it, edit its metadata, rebuild it, detach its windows or repack it as an archive.

## Features

- **Import anything** — folders, loose `.cpp` files, `.zip`, `.rar`, `.7z` and `.tar` archives, including password-protected ones.
- **Compile and run in one click** — snippets become DLLs linked against the bundled `imgui_core.dll`; full projects become standalone `.exe` apps.
- **Three snippet styles** — body snippets (just ImGui calls), exported functions, and "own windows" snippets that manage their own `ImGui::Begin` windows.
- **Full project support** — packages with `main()` / `WinMain()` / `wWinMain()`, a `.vcxproj`, a `CMakeLists.txt` or their own Dear ImGui copy are built as native executables and launched in their own window.
- **Dear ImGui extraction** — point it at a full application that embeds Dear ImGui and ImGuiLens keeps only the Dear ImGui library as a clean, reusable package.
- **Multi-window workflow** — run several snippets at once, detach any window into a real native Windows window (ImGui multi-viewport), and gather them back when you are done.
- **Package inspector** — edit display name, author, version, tags and description; rename the package folder on disk; read compiler diagnostics and build logs.
- **Repack and share** — export any package back to `.zip` or `.rar` with one clean top-level folder and no build metadata.
- **Encrypted archives** — password prompt with an optional **Crack** button powered by a cached John the Ripper download.
- **Never blocks** — imports, builds, exports, deletions and cracking run on background workers while the UI stays responsive.
- **Clean dark UI** — custom title bar, flat graphite palette, rounded outline, sharp typography and zero clutter.

## Download

Get the ready-to-run portable build:

1. Download **[`ImGuiLens-win64.zip`](https://github.com/akaLowz/ImGuiLens/releases/latest/download/ImGuiLens-win64.zip)** from the [latest release](https://github.com/akaLowz/ImGuiLens/releases/latest).
2. Extract it anywhere.
3. Run `ImGuiLens.exe`.

The archive contains everything the app needs at runtime:

```text
ImGuiLens-win64/
  ImGuiLens.exe       the application
  imgui_core.dll      shared Dear ImGui runtime (used by compiled snippets)
  imgui_core.lib      import library used when snippets are compiled
  sdk/imgui/          Dear ImGui headers copied next to the app
  examples/           example snippets ready to import
  licenses/           third-party license texts
  README.md
  LICENSE
```

> A copy of the same archive is also kept in [`release/`](release/) for convenience.

## Quick start

1. Launch `ImGuiLens.exe`.
2. Click **Import folder**, **Import archive**, or **Examples** — or pass paths directly:
   ```powershell
   ImGuiLens.exe my_snippet.cpp my_project.zip
   ```
3. Pick a package from the left sidebar and click **Open window**.
4. Drag windows around, click **Detach** to pull one out into its own native window, or use **Packages > Gather windows** to bring them back.
5. Edit package details, rebuild with **Rebuild**, close with **Close window**, or share with **Export .zip** / **Export .rar**.

## Snippet formats

### Body mode (recommended)

Write ImGui calls directly. ImGuiLens wraps them in an exported function and runs them inside the package's own window.

```cpp
ImGui::Text("Hello from ImGuiLens!");
static float value = 0.5f;
ImGui::SliderFloat("Value", &value, 0.0f, 1.0f);
```

### Function mode

Export your own entry point. Recognized names include `imgui_lens_render`, `render`, `render_ui`, `draw_ui`, `RenderUI`, `imgui_render`, `Render`, `Draw` and `ui`.

```cpp
#include "imgui.h"

extern "C" __declspec(dllexport) void render() {
    ImGui::Text("Hello from an exported function");
}
```

### Own windows

If your code already calls `ImGui::Begin(...)`, `ImGui::ShowDemoWindow(...)` or `ImGui::BeginMainMenuBar()`, ImGuiLens detects it automatically and runs it without adding another window. Those windows can also be detached.

A package with no `.cpp` files but a prebuilt `.dll` is loaded directly if it exports one of the names above and links against `imgui_core`.

## Full projects and Dear ImGui libraries

- **Standalone projects** — a package with its own `main()` / `WinMain()` / `wWinMain()`, `.vcxproj` or `CMakeLists.txt` is compiled into `<package>/.tester/project/app.exe` and launched as a child process. Several projects can run at once; **Close window**, **Rebuild** and **Bring to front** manage the process. If linking fails because font data is missing, ImGuiLens generates a substitute from a system TTF font.
- **Dear ImGui extraction** — when an imported folder or archive is a full application with an embedded Dear ImGui tree (for example `libs/imgui`, `vendor/imgui` or `thirdparty/imgui`), ImGuiLens keeps only the Dear ImGui distribution as a library package (`imgui_source=1`). Library packages are listed with their version and can be browsed and exported, but are never compiled.
- **Exports** — **Export .zip** and **Export .rar** repack a package with a single top-level folder while leaving out `.tester`, VCS folders and `node_modules`. `.rar` export requires WinRAR; `.zip` works out of the box.

## Build from source

### Requirements

- Windows 10 or 11 (x64)
- Visual Studio 2022 or newer with **MSVC v143+** and the **Windows 10/11 SDK**
- CMake 3.20 or newer

### Compile

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

Or, with an explicit generator:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

The output lands in `build\bin\Release\`:

```text
ImGuiLens.exe
imgui_core.dll / .lib
sdk\imgui\
examples\
```

Dear ImGui 1.93.2 WIP (docking branch) is vendored in `third_party/imgui` and statically compiled into `imgui_core.dll` and the app.

## Project structure

```text
.
├── assets/
│   ├── imguilens.png          source logo (transparent eye)
│   ├── imguilens_icon.png     icon master: logo on a white rounded plate
│   └── imguilens.ico          multi-size Windows application icon
├── docs/
│   ├── screenshot.png         in-app screenshot used in this README
│   └── social-preview.png     GitHub social preview card (1280x640)
├── examples/                  importable example snippets
│   ├── entry_export.cpp       function mode
│   ├── hello_snippet.cpp      body mode
│   ├── self_windows.cpp       own-windows mode
│   └── widgets_snippet.cpp    common widgets and tables
├── release/
│   ├── ImGuiLens-win64.zip    ready-to-run portable build
│   └── RELEASE_NOTES.md
├── src/
│   ├── main.cpp               Win32 + DirectX 11 + Dear ImGui app, theme and panels
│   ├── package.h/.cpp         package model: import, metadata, builds, DLL loading
│   ├── project_builder.h/.cpp standalone .vcxproj / CMake project builds
│   ├── snippet_compiler.h/.cpp MSVC toolchain detection and cl.exe execution
│   ├── archive.h              .zip / .rar / .7z / .tar import and archive export
│   ├── crack.h                optional password recovery (John the Ripper cache)
│   ├── crypto.h               random tokens and hex helpers
│   ├── util.h                 UTF-8/UTF-16, paths, files and process helpers
│   ├── resource.h             resource ID for the application icon
│   └── imgui_core_exports.h   export macro injected when compiling imgui_core
├── third_party/imgui/         Dear ImGui (docking + viewports)
├── tools/make_icon.ps1        regenerates assets/imguilens_icon.png and .ico
├── CMakeLists.txt
├── resources.rc
├── LICENSE
└── README.md
```

The eye logo is used only as the application icon; it is not drawn inside the UI.

## Runtime requirements

- **Compiling snippets** needs Visual Studio with MSVC x64 and the Windows SDK (`cl.exe`). ImGuiLens detects the toolchain through `vswhere` and the registry and shows its status in the bottom bar.
- **Import** works with `.zip` and `.tar` out of the box. `.rar` needs WinRAR (`UnRAR.exe`) or 7-Zip. `.7z` or encrypted `.zip` files without 7-Zip installed use a portable `7za.exe` downloaded once.
- **Export `.rar`** needs WinRAR installed; `.zip` export works without it.
- **Crack** downloads John the Ripper (plus portable Perl for `.7z`) on first use, so it needs an internet connection.
- Running full **standalone projects** still needs the same MSVC + Windows SDK toolchain used for building them.

## Data and cache

Everything ImGuiLens creates lives in a `workspace\` folder next to the executable:

```text
workspace/
  imgui.ini                              window layout
  packages/<package>/                    imported package contents
  packages/<package>/.tester/package.meta
  packages/<package>/.tester/build/      generated wrapper, objects, snippet.dll
  packages/<package>/.tester/project/    app.exe and project build files
```

Optional helpers are cached in `%LOCALAPPDATA%\ImGuiLens\`:

- `tools\` — portable `7za.exe`
- `crack\` — John the Ripper, `7zr.exe`, portable Perl and its wordlist

An older `%LOCALAPPDATA%\ImguiTester\` cache is migrated automatically on first run.

## License

MIT — see [LICENSE](LICENSE). Dear ImGui is also MIT licensed (see `third_party/imgui/LICENSE.txt`).

---

<div align="center">

If ImGuiLens saves you time, **consider giving the repository a star** — it helps other ImGui developers find it.

</div>
