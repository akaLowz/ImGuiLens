static int counter = 0;
static int choice = 0;
static float color[4] = {0.35f, 0.65f, 1.0f, 1.0f};
static std::string text = "type something...";

if (ImGui::Button("Click me")) counter++;
ImGui::SameLine();
ImGui::Text("Times clicked: %d", counter);

ImGui::Separator();

const char* options[] = {"Option A", "Option B", "Option C"};
ImGui::SetNextItemWidth(180.0f);
ImGui::Combo("Option", &choice, options, IM_ARRAYSIZE(options));

ImGui::ColorEdit4("Color", color);
ImGui::InputText("Text", &text);

ImGui::Separator();

if (ImGui::CollapsingHeader("Example tree", ImGuiTreeNodeFlags_DefaultOpen)) {
    static bool a = true, b = false, c = true;
    ImGui::Checkbox("Branch A", &a);
    ImGui::Checkbox("Branch B", &b);
    ImGui::Checkbox("Branch C", &c);
    if (a) ImGui::BulletText("Contents of branch A");
    if (c) ImGui::BulletText("Contents of branch C");
}

ImGui::Separator();

if (ImGui::BeginTable("table", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
    ImGui::TableSetupColumn("Key");
    ImGui::TableSetupColumn("Value");
    ImGui::TableHeadersRow();
    for (int i = 0; i < 4; ++i) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("Key %d", i);
        ImGui::TableNextColumn();
        ImGui::Text("%.2f", (double)(i * 1.5f));
    }
    ImGui::EndTable();
}
