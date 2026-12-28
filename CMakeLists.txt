cmake_minimum_required(VERSION 3.20)
project(ImGuiLens VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)

add_library(imgui_core SHARED
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/misc/cpp/imgui_stdlib.cpp
)
target_include_directories(imgui_core PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/misc/cpp)
target_compile_options(imgui_core PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/src/imgui_core_exports.h")
target_compile_definitions(imgui_core PRIVATE NOMINMAX)
set_target_properties(imgui_core PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)

add_executable(ImGuiLens WIN32
    src/main.cpp
    src/package.cpp
    src/project_builder.cpp
    src/snippet_compiler.cpp
    src/resource.h
    resources.rc
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
)
target_include_directories(ImGuiLens PRIVATE src ${IMGUI_DIR} ${IMGUI_DIR}/backends ${IMGUI_DIR}/misc/cpp)
target_compile_options(ImGuiLens PRIVATE /utf-8)
target_compile_definitions(ImGuiLens PRIVATE
    IMGUI_IMPL_API=
    UNICODE
    _UNICODE
    NOMINMAX
)
target_link_libraries(ImGuiLens PRIVATE imgui_core d3d11 d3dcompiler comdlg32)
set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT ImGuiLens)

set(IMGUI_HEADERS
    ${IMGUI_DIR}/imgui.h
    ${IMGUI_DIR}/imgui_internal.h
    ${IMGUI_DIR}/imconfig.h
    ${IMGUI_DIR}/imstb_rectpack.h
    ${IMGUI_DIR}/imstb_textedit.h
    ${IMGUI_DIR}/imstb_truetype.h
)
set(IMGUI_BACKEND_HEADERS
    ${IMGUI_DIR}/backends/imgui_impl_dx11.h
    ${IMGUI_DIR}/backends/imgui_impl_win32.h
)

add_custom_command(TARGET ImGuiLens POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ImGuiLens>/sdk/imgui/backends"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ImGuiLens>/sdk/imgui/misc/cpp"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${IMGUI_HEADERS} "$<TARGET_FILE_DIR:ImGuiLens>/sdk/imgui"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${IMGUI_DIR}/misc/cpp/imgui_stdlib.h" "${IMGUI_DIR}/misc/cpp/imgui_stdlib.cpp" "$<TARGET_FILE_DIR:ImGuiLens>/sdk/imgui/misc/cpp"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${IMGUI_BACKEND_HEADERS} "$<TARGET_FILE_DIR:ImGuiLens>/sdk/imgui/backends"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/examples" "$<TARGET_FILE_DIR:ImGuiLens>/examples"
)
