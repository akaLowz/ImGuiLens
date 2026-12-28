<div align="center">

# ImGuiLens v1.0.0

**Drop in Dear ImGui code. Watch it compile and run — instantly.**

</div>

## Highlights

- **Import anything** — folders, loose `.cpp` snippets, `.zip`, `.rar`, `.7z` and `.tar` archives, including password-protected ones.
- **One-click compile and run** — ImGuiLens wraps snippets, compiles them with your MSVC toolchain and opens the result in a live window.
- **Three snippet modes** — body snippets, exported functions and self-managed windows.
- **Standalone projects** — packages with `main()`, a `.vcxproj` or a `CMakeLists.txt` are built as native `.exe` apps and launched without a console window behind them.
- **Dear ImGui extraction** — pull the embedded Dear ImGui tree out of a full project as a clean, reusable library package.
- **Detachable windows** — pop snippet windows out into real Windows windows and gather them back when you are done.
- **Package inspector** — edit name, author, version, tags and description; rename folders; view compiler diagnostics and build logs.
- **Export and repack** — save any package as a clean `.zip` or `.rar` without build metadata.
- **Non-blocking** — imports, builds, exports, deletions and archive cracking all run in the background.
- **Clean dark UI** — custom title bar, flat graphite palette and a white-plate eye icon in the taskbar.

## Download

| File | Description |
| --- | --- |
| `ImGuiLens-win64.zip` | Portable Windows x64 build (extract and run `ImGuiLens.exe`) |

## Requirements

- Windows 10 or Windows 11 (x64)
- Visual Studio 2022 or newer with the MSVC x64 toolchain and Windows 10/11 SDK for compiling snippets and projects
- WinRAR (`UnRAR.exe`) or 7-Zip for `.rar` archives and `.rar` export; `.zip` and `.tar` work out of the box
- Internet access for the optional **Crack** button (downloads John the Ripper once) and for portable `7za.exe` on encrypted archives without 7-Zip installed

## Package contents

```text
ImGuiLens-win64/
  ImGuiLens.exe
  imgui_core.dll
  imgui_core.lib
  sdk/imgui/
  examples/
  licenses/
  README.md
  LICENSE
```

## Quick start

1. Extract `ImGuiLens-win64.zip`.
2. Run `ImGuiLens.exe`.
3. Click **Examples**, **Import folder** or **Import archive** — or drag files onto `ImGuiLens.exe`.
4. Select a package on the left and click **Open window**.

Everything ImGuiLens creates stays in a `workspace\` folder next to the executable.

## SHA-256

`ImGuiLens-win64.zip`: `28420030a418f8c0c48ce71454a2279b95a5ea4275bebe6ebf6f096f46ac21ef`

## License

MIT — see `LICENSE`. Dear ImGui is MIT licensed — see `licenses/Dear-ImGui-LICENSE.txt`.
