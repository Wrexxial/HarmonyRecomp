// harmonyrecomp - in-game graphics menu (F6) and FPS counter (F2)

#include "graphics_menu.h"

#include "cheats.h"
#include "netplay/online.h"
#include "saves.h"

#include <fstream>
#include <iterator>
#include <string_view>
#include <utility>

#include <imgui.h>

#include "update_check.h"
#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(show_fps, false, "HarmonyRecomp", "Show the FPS counter (toggle with F2)");

namespace harmony {
namespace {

std::string Get(const char* name) { return rex::cvar::GetFlagByName(name); }
void Set(const char* name, std::string_view value) { rex::cvar::SetFlagByName(name, value); }
bool GetBool(const char* name) {
  const std::string v = Get(name);
  return v == "true" || v == "1";
}
void SetBool(const char* name, bool on) { Set(name, on ? "true" : "false"); }

struct Choice {
  const char* label;
  const char* value;
};

// Combo box bound to a setting. Unknown current values are shown as-is.
template <size_t N>
void ComboSetting(const char* label, const char* cvar, const Choice (&choices)[N]) {
  const std::string current = Get(cvar);
  int index = -1;
  for (size_t i = 0; i < N; ++i) {
    if (current == choices[i].value) {
      index = static_cast<int>(i);
    }
  }
  const char* preview = index >= 0 ? choices[index].label : current.c_str();
  if (ImGui::BeginCombo(label, preview)) {
    for (size_t i = 0; i < N; ++i) {
      const bool selected = static_cast<int>(i) == index;
      if (ImGui::Selectable(choices[i].label, selected)) {
        Set(cvar, choices[i].value);
      }
      if (selected) {
        ImGui::SetItemDefaultFocus();
      }
    }
    ImGui::EndCombo();
  }
}

void RestartHint(const std::string& start_value, const char* cvar) {
  if (Get(cvar) != start_value) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "restart");
  }
}

// anisotropic_override: -1 = game decides, else xenos::AnisoFilter
// (0 off, 1 = 1:1, 2 = 2:1, 3 = 4:1, 4 = 8:1, 5 = 16:1).
constexpr Choice kAniso[] = {
    {"Game default", "-1"}, {"Off", "0"}, {"2x", "2"},
    {"4x", "3"},                 {"8x", "4"},  {"16x", "5"},
};
// resolution_scale multiplies the guest's 1280x720 render targets.
// aspect_ratio (src/widescreen.cpp): the game's back buffer shape.
constexpr Choice kAspect[] = {
    {"Auto (16:9, Steam Deck: 1280x800)", "auto"},
    {"16:9 (original)", "16:9"},
    {"16:10", "16:10"},
    {"Steam Deck native (1280x800)", "1280x800"},
    {"21:9", "21:9"},
    {"32:9", "32:9"},
};
constexpr Choice kScale[] = {
    {"1x (1280x720)", "1"},
    {"2x (2560x1440)", "2"},
    {"3x (3840x2160)", "3"},
};
// user_language: XLanguage ids. The game picks its text and voice language
// from it at startup (SDK change 22).
constexpr Choice kLanguages[] = {
    {"English", "1"}, {"Japanese", "2"}, {"German", "3"},
    {"French", "4"},  {"Spanish", "5"},  {"Italian", "6"},
};
constexpr Choice kAntiAlias[] = {
    {"Off", "none"},
    {"FXAA", "fxaa"},
    {"FXAA strong", "fxaa_extreme"},
};

}  // namespace

bool ShowFps() { return REXCVAR_GET(show_fps); }
void SetShowFps(bool on) { SetBool("show_fps", on); }

namespace {
std::string& ConfigErrorStorage() {
  static std::string error;
  return error;
}
}  // namespace

void SetConfigError(std::string message) { ConfigErrorStorage() = std::move(message); }

void WriteConfigValues(const std::filesystem::path& config_path,
                       const std::vector<std::pair<std::string, std::string>>& values) {
  // harmonyrecomp.toml is flat ("key = value" lines, written by SaveConfig);
  // replace the keys' lines or append them, and leave everything else as it is.
  std::vector<std::string> lines;
  {
    std::ifstream in(config_path);
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      lines.push_back(line);
    }
  }
  for (const auto& [key, value] : values) {
    const std::string entry = key + " = " + value;
    bool replaced = false;
    for (auto& line : lines) {
      const auto eq = line.find('=');
      if (eq == std::string::npos) continue;
      std::string name = line.substr(0, eq);
      while (!name.empty() && name.back() == ' ') name.pop_back();
      if (name == key) {
        line = entry;
        replaced = true;
      }
    }
    if (!replaced) lines.push_back(entry);
  }
  std::ofstream out(config_path, std::ios::trunc);
  for (const auto& line : lines) out << line << "\n";
}
const std::string& ConfigError() { return ConfigErrorStorage(); }

//=============================================================================
// FPS counter
//=============================================================================

FpsCounterDialog::FpsCounterDialog(rex::ui::ImGuiDrawer* drawer, FrameCounter guest_frames)
    : ImGuiDialog(drawer),
      guest_frames_(std::move(guest_frames)),
      last_poll_(std::chrono::steady_clock::now()) {}

void FpsCounterDialog::OnDraw(ImGuiIO& io) {
  const auto now = std::chrono::steady_clock::now();
  const double elapsed = std::chrono::duration<double>(now - last_poll_).count();
  if (guest_frames_) {
    // Recompute about four times a second so the number stays readable.
    if (elapsed >= 0.25) {
      const uint32_t count = guest_frames_();
      if (have_sample_) {
        fps_ = static_cast<double>(count - last_count_) / elapsed;
      }
      last_count_ = count;
      have_sample_ = true;
      last_poll_ = now;
      peers_ = netplay::online::Peers();
    }
  } else {
    fps_ = io.Framerate;
    if (elapsed >= 0.25) {
      last_poll_ = now;
      peers_ = netplay::online::Peers();
    }
  }

  ImGui::SetNextWindowPos(ImVec2(8.0f, 8.0f), ImGuiCond_Always);
  ImGui::SetNextWindowBgAlpha(0.5f);
  constexpr ImGuiWindowFlags kFlags =
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
  if (ImGui::Begin("##harmony_fps", nullptr, kFlags)) {
    ImGui::Text("%.0f FPS", fps_);
    ImGui::TextDisabled("%.1f ms", fps_ > 0.0 ? 1000.0 / fps_ : 0.0);
    // Online: the round trip to each player (F6 > Online has the details).
    for (const auto& peer : peers_) {
      if (!peer.reachable) {
        ImGui::TextColored(ImVec4(0.95f, 0.4f, 0.35f, 1.0f), "%s: -", peer.name.c_str());
      } else if (peer.ping_ms >= 0) {
        const ImVec4 colour = peer.ping_ms < 80    ? ImVec4(0.4f, 0.9f, 0.4f, 1.0f)
                              : peer.ping_ms < 160 ? ImVec4(0.95f, 0.85f, 0.3f, 1.0f)
                                                   : ImVec4(0.95f, 0.4f, 0.35f, 1.0f);
        ImGui::TextColored(colour, "%s: %d ms%s", peer.name.c_str(), peer.ping_ms,
                           peer.direct ? "" : " (relay)");
      }
    }
  }
  ImGui::End();
}

//=============================================================================
// Graphics menu
//=============================================================================

GraphicsMenuDialog::GraphicsMenuDialog(rex::ui::ImGuiDrawer* drawer,
                                       std::filesystem::path config_path, ToggleFps toggle_fps)
    : ImGuiDialog(drawer),
      config_path_(std::move(config_path)),
      toggle_fps_(std::move(toggle_fps)),
      start_scale_(Get("resolution_scale")),
      start_aa_(Get("swap_post_effect")),
      start_fullscreen_(Get("fullscreen")),
      start_language_(Get("user_language")),
      start_aspect_(Get("aspect_ratio")) {}

void GraphicsMenuDialog::OnDraw(ImGuiIO& io) {
  ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                          ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(340.0f, 0.0f), ImGuiCond_FirstUseEver);
  const std::string title =
      std::string("Settings - HarmonyRecomp ") + BuildVersion() + " (F6 to close)###settings";
  if (!ImGui::Begin(title.c_str(), nullptr,
                    ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::End();
    return;
  }

  if (const std::string update = AvailableUpdate(); !update.empty()) {
    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.4f, 1.0f), "Update available: %s", update.c_str());
    ImGui::TextDisabled("%s", UpdateHowTo().c_str());
    ImGui::Separator();
  }

  if (!ConfigError().empty()) {
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                       "harmonyrecomp.toml was invalid and was ignored at startup:");
    ImGui::TextWrapped("%s", ConfigError().c_str());
    ImGui::TextDisabled("\"Save\" writes a valid file.");
    ImGui::PopTextWrapPos();
    ImGui::Separator();
  }

  if (ImGui::BeginTabBar("##settings")) {
    if (ImGui::BeginTabItem("Graphics")) {
      DrawGraphics();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Controls")) {
      controls_.Draw();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Online")) {
      online_.Draw();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Saves")) {
      DrawSaves();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Cheats")) {
      DrawCheats();
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }

  ImGui::Spacing();
  ImGui::Separator();
  if (ImGui::Button("Save")) {
    rex::cvar::SaveConfig(config_path_);
    status_ = "saved to " + config_path_.filename().string();
    SetConfigError({});
  }
  if (!status_.empty()) {
    ImGui::SameLine();
    ImGui::TextDisabled("%s", status_.c_str());
  }

  ImGui::End();
}

void GraphicsMenuDialog::DrawSaves() {
  const auto folder = saves::SaveFolder();
  ImGui::TextDisabled("Your save data:");
  ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
  ImGui::TextWrapped("%s", folder.string().c_str());
  ImGui::PopTextWrapPos();
  if (ImGui::Button("Open folder")) saves::OpenFolder(folder);
  ImGui::Spacing();
  if (ImGui::Button("Back up now")) saves_status_ = saves::BackupNow();
  ImGui::SameLine();
  if (ImGui::Button("Open backups")) saves::OpenFolder(saves::BackupFolder());
  if (!saves_status_.empty()) ImGui::TextDisabled("%s", saves_status_.c_str());
  ImGui::TextDisabled("%d backup(s) so far.", saves::BackupCount());
  ImGui::Spacing();
  ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
  ImGui::TextDisabled(
      "To restore a backup, quit the game and copy the backup's contents back into the folder "
      "above.");
  ImGui::PopTextWrapPos();
}

// The cheats themselves: src/cheats.cpp.
void GraphicsMenuDialog::DrawCheats() {
  ImGui::TextDisabled("Applies immediately");
  bool hp = GetBool("cheat_infinite_hp");
  if (ImGui::Checkbox("Infinite HP", &hp)) SetBool("cheat_infinite_hp", hp);
  bool mp = GetBool("cheat_infinite_mp");
  if (ImGui::Checkbox("Infinite MP", &mp)) SetBool("cheat_infinite_mp", mp);
  const auto gold = Gold();
  ImGui::BeginDisabled(!gold);
  if (ImGui::Button("+100,000 gold")) AddGold();
  ImGui::EndDisabled();
  if (gold) {
    ImGui::SameLine();
    ImGui::Text("You have %u", *gold);
  }
  ImGui::TextDisabled("Off in online sessions. Needs title update 2.");
}

void GraphicsMenuDialog::DrawGraphics() {
  ImGui::TextDisabled("Applies immediately");
  bool vsync = GetBool("vsync");
  // The SDK's "vsync" drives the game's own frame clock (guest vblank) and
  // vsync_rate its rate (SDK change 13): that is the frame rate limit. The
  // game measures time itself, so a higher limit is smoother, not faster.
  {
    const std::string rate = Get("vsync_rate");
    const char* current = !vsync                       ? "Unlocked"
                          : rate == "30"                  ? "30 FPS"
                          : (rate == "0" || rate == "60") ? "60 FPS"
                          : rate == "90"                  ? "90 FPS"
                          : rate == "120"                 ? "120 FPS"
                          : rate == "144"                 ? "144 FPS"
                                                          : "Custom";
    constexpr Choice kRates[] = {
        {"30 FPS", "30"},   {"60 FPS", "60"},   {"90 FPS", "90"},
        {"120 FPS", "120"}, {"144 FPS", "144"}, {"Unlocked", ""},
    };
    if (ImGui::BeginCombo("Frame rate limit", current)) {
      for (const auto& choice : kRates) {
        const bool selected = std::string_view(current) == choice.label;
        if (ImGui::Selectable(choice.label, selected)) {
          const bool unlocked = choice.value[0] == '\0';
          SetBool("vsync", !unlocked);
          if (!unlocked) {
            Set("vsync_rate", choice.value);
          }
        }
        if (selected) {
          ImGui::SetItemDefaultFocus();
        }
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("60 FPS is the Xbox 360's rate. Higher limits are smoother on fast\n"
                        "monitors; the game speed stays the same, but a few enemies still act\n"
                        "faster above 60. 30 FPS (F7 switches 30/60): for speedruns, glitches\n"
                        "that need a lower frame rate. Unlocked: as fast as possible.");
    }
  }
  bool fps = ShowFps();
  if (ImGui::Checkbox("FPS counter (F2)", &fps) && toggle_fps_) {
    toggle_fps_(fps);
  }
  ComboSetting("Anisotropic filtering", "anisotropic_override", kAniso);
  ImGui::TextDisabled("  applies to newly loaded textures");

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::TextDisabled("Applies after a restart");
  ComboSetting("Resolution", "resolution_scale", kScale);
  RestartHint(start_scale_, "resolution_scale");
  ComboSetting("Anti-aliasing", "swap_post_effect", kAntiAlias);
  RestartHint(start_aa_, "swap_post_effect");
  bool fullscreen = GetBool("fullscreen");
  if (ImGui::Checkbox("Fullscreen (borderless, F11 switches)", &fullscreen)) {
    SetBool("fullscreen", fullscreen);
  }
  RestartHint(start_fullscreen_, "fullscreen");
  ComboSetting("Language", "user_language", kLanguages);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Language of the game's text and voices, like the Xbox 360's\n"
                      "system language.");
  }
  RestartHint(start_language_, "user_language");
  ComboSetting("Aspect ratio (experimental)", "aspect_ratio", kAspect);
  RestartHint(start_aspect_, "aspect_ratio");
}

}  // namespace harmony
