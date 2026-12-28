ImGui::Text("Hello from ImGuiLens!");
ImGui::Spacing();

static float value = 0.5f;
ImGui::SliderFloat("Value", &value, 0.0f, 1.0f);
ImGui::ProgressBar(value, ImVec2(-1.0f, 0.0f));

ImGui::Spacing();
static bool flag = false;
ImGui::Checkbox("Enable something", &flag);
ImGui::SameLine();
ImGui::TextDisabled("(example)");
