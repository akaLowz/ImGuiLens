static bool show_a = true;
static bool show_b = true;

if (show_a) {
    if (ImGui::Begin("Own window A", &show_a)) {
        ImGui::Text("This window is created by the snippet.");
        static int clicks = 0;
        if (ImGui::Button("+1")) clicks++;
        ImGui::SameLine();
        ImGui::Text("clicks = %d", clicks);
    }
    ImGui::End();
}

if (show_b) {
    if (ImGui::Begin("Own window B", &show_b)) {
        ImGui::Text("Second window of the same snippet.");
        static float x = 0.0f;
        ImGui::DragFloat("Slider", &x, 0.05f);
    }
    ImGui::End();
}
