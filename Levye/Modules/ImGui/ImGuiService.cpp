#include "ImGuiService.hpp"

#include <cmath>
#include <imgui.h>
#include <raylib.h>
#include <rlImGui.h>

namespace Levye {

namespace {

// Preserve rlImGui's default font sizing while avoiding automatic font selection.
void LoadDefaultFonts() {
  ImFontConfig config{};
  config.SizePixels = 13.0f;
#if !defined(__APPLE__)
#if defined(__EMSCRIPTEN__)
  const float scale = 1.0f;
#else
  const float scale = GetWindowScaleDPI().y;
#endif
  if (!IsWindowState(FLAG_WINDOW_HIGHDPI)) {
    config.SizePixels = std::ceil(config.SizePixels * scale);
  }
  config.ExtraSizeScale = scale;
#endif
  config.PixelSnapH = true;
  ImGui::GetIO().Fonts->AddFontDefaultVector(&config);
}

}  // namespace

bool ImGuiService::Initialize() {
  if (m_Initialized) {
    return true;
  }

  rlImGuiSetLoadFontsCallback(LoadDefaultFonts);
  rlImGuiSetup(true);
  rlImGuiSetLoadFontsCallback(nullptr);

#if defined(LEVYE_WITH_IMGUI_DOCKING)
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
#endif

  m_Initialized = true;
  return true;
}

void ImGuiService::BeginFrame() {
  if (!m_Initialized) {
    return;
  }

  rlImGuiBegin();
}

void ImGuiService::EndFrame() {
  if (!m_Initialized) {
    return;
  }

  rlImGuiEnd();
}

void ImGuiService::Shutdown() {
  if (!m_Initialized) {
    return;
  }

  rlImGuiShutdown();

  m_Initialized = false;
}

void ImGuiService::SetCaptureSettings(const ImGuiCaptureSettings& settings) {
  m_CaptureSettings = settings;
}

ImGuiCaptureSettings ImGuiService::GetCaptureSettings() const {
  return m_CaptureSettings;
}

}  // namespace Levye