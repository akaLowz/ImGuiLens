#include "imgui.h"

extern "C" __declspec(dllexport) void render()
{
    ImGui::Text("Hello from a function exported by the snippet.");
    static int n = 0;
    if (ImGui::Button("Click me")) n++;
    ImGui::SameLine();
    ImGui::Text("times = %d", n);
}
