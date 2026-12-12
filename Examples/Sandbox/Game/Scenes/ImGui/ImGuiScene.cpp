#include "ImGuiScene.hpp"

#include <Levye/LevyeKit.hpp>
namespace Sandbox {
void ImGuiScene::Draw() {
  if (Levye::ImGuiModule::IsAvailable()) {
#if defined(LEVYE_WITH_IMGUI_DOCKING)
    ImGui::DockSpaceOverViewport(
        0,
        ImGui::GetMainViewport(),
        ImGuiDockNodeFlags_PassthruCentralNode);
#endif

    ImGui::Begin("LevyeKit Debug");

    ImGui::Text("ImGui module registered!");
    ImGui::Text("Availability: true");
    ImGui::Text("Hot reload: true");

#if defined(LEVYE_WITH_IMGUI_DOCKING)
    ImGui::Text("Docking: enabled");
#else
    ImGui::Text("Docking: disabled");
#endif

    ImGui::End();

#if defined(LEVYE_WITH_IMGUI_DOCKING)
    ImGui::Begin("Docking Test");
    ImGui::Text("Drag this window to dock it.");
    ImGui::End();
#endif

#if defined(LEVYE_WITH_IMGUI_DEMO)
    ImGui::ShowDemoWindow();
#endif
  }
}
}  // namespace Sandbox
