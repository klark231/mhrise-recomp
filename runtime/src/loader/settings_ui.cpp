#include "loader/settings_ui.h"
#include "nnsdk/ini.h"
#include <imgui.h>
#include <unistd.h>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {
namespace ini = nnsdk::ini;

struct Choice {
  const char *label;
  const char *flag;  // (null: none of the row's switches)
};
struct Row {
  const char *title, *help;
  std::vector<Choice> choices;
};
struct Section {
  const char *title;
  std::vector<Row> rows;
};

Row on_off(const char *title, const char *help, const char *on_flag) { return {title, help, {{"Off", nullptr}, {"On", on_flag}}}; }
Row on_unless(const char *title, const char *help, const char *off_flag) {
  return {title, help, {{"On", nullptr}, {"Off", off_flag}}};
}

const std::vector<Section> &sections() {
  static const std::vector<Section> all = {
      {"Display",
       {
           {"Base resolution", "The game's 3D resolution. In docked mode the same steps apply to the docked resolution.",
            {{"540p (the game's)", nullptr}, {"240p", "resolution_240"}, {"360p", "resolution_360"}, {"432p", "resolution_432"},
             {"480p", "resolution_480"}, {"576p", "resolution_576"}, {"648p", "resolution_648"}, {"720p", "resolution_720"}}},
           on_unless("Dynamic resolution", "Lowers the resolution in steps, down to 73 % of the base, when the GPU can't "
                     "finish a frame in time.", "no_dynamic_resolution"),
           on_off("Docked mode (next start)", "The game's TV picture, 1080p, about twice the pixels of handheld.", "dock_mode"),
           {"Docked picture (next start)", "The game draws a larger picture that is scaled down to the screen. Docked mode and "
            "a 16:9 picture only. 1620p needs 12 GB of RAM.",
            {{"1080p (the game's)", nullptr}, {"1440p", "render_133"}, {"1620p", "render_150"}}},
           {"Picture shape (next start)", "The shape the game itself draws. Nothing is stretched, and the screen is black "
            "around it where its own shape is another.",
            {{"16:9 (the game's)", nullptr}, {"16:10", "view_16_10"}, {"4:3", "view_4_3"}, {"21:9", "view_21_9"}}},
           on_unless("FSR upscaling", "AMD FSR 1 scales the picture to the screen. Off: linear scaling.", "no_fsr"),
           on_off("FXAA", "Softens edges before FSR scales the picture. Not applied with FSR off.", "fxaa"),
           on_off("HDR (next start)", "For an HDR10 screen with HDR turned on in the system. The picture is scaled without FSR "
                  "and FXAA, and frame generation stays off.", "hdr"),
           {"HDR brightness", "The light of plain white, such as menus and text. Highlights go above it.",
            {{"203 nits", nullptr}, {"100 nits", "hdr_white_100"}, {"150 nits", "hdr_white_150"},
             {"300 nits", "hdr_white_300"}, {"400 nits", "hdr_white_400"}}},
           {"FPS limit", "The game keeps its normal speed at every limit.",
            {{"30 (the game's)", nullptr}, {"20", "fps_20"}, {"25", "fps_25"}, {"40", "fps_40"}, {"45", "fps_45"},
             {"60", "60fps"}, {"120", "fps_120"}}},
       }},
      {"FPS counter",
       {
           on_unless("FPS counter", "The number in the corner.", "no_fps"),
           on_unless("Frame time", "How long frames take, and the fps of the slowest 1 %.", "no_hud_frametime"),
           on_unless("CPU usage", "The game's CPU use, all cores together.", "no_hud_cpu"),
           on_unless("GPU usage", "How busy the GPU is, where the system lets the game read it.", "no_hud_gpu"),
           on_unless("Memory", "The game's RAM, then the system's used and total.", "no_hud_ram"),
           on_unless("Shaders building", "Pipelines being built in the background.", "no_hud_shaders"),
       }},
      {"Graphics",
       {
           on_unless("Shadows", "Off: the shadow maps aren't drawn.", "no_shadows"),
           {"Shadow quality", "The size of the shadow maps.",
            {{"Game's", nullptr}, {"Half", "shadow_half"}, {"Quarter", "shadow_quarter"}}},
           on_unless("Dynamic shadows", "Shadows of things that move. Off: only the scenery's.", "no_dynamic_shadows"),
           on_unless("Ambient occlusion (experimental)", "The soft darkening where things meet.", "no_ao"),
           {"Tessellation (next start)", "The extra detail of some ground. Fast leaves most of it out.",
            {{"Fast", nullptr}, {"Accurate", "tess_accurate"}, {"Off", "no_tess"}}},
           {"Model detail", "How soon models switch to simpler versions with distance.",
            {{"Game's", nullptr}, {"Minimum", "model_detail_min"}, {"Lowest", "model_detail_lowest"},
             {"Low", "model_detail_low"}, {"High", "model_detail_high"}}},
           {"Texture streaming", "How many of the largest texture sizes are skipped. Applies as textures load.",
            {{"Game's", nullptr}, {"One size smaller", "texture_bias_1"}, {"Two sizes smaller", "texture_bias_2"}}},
#ifndef __ANDROID__
           on_off("PC textures (next start)", "The larger textures of your Steam copy of the game, read from its folder. The "
                  "first start with it takes about 20 seconds longer.", "pc_textures"),
#endif
           on_unless("Anisotropic filtering", "Sharper floors and walls at an angle.", "no_af"),
           on_unless("Foliage sway", "Grass and leaves moving in the wind.", "no_foliage_sway"),
           {"Effects resolution (experimental)", "The size of the buffer for particles and smoke.",
            {{"Game's", nullptr}, {"One step lower", "effects_lower"}, {"Two steps lower", "effects_lowest"}}},
           on_unless("Occlusion results", "Off: endemic life and wirebugs stay invisible.", "no_readback_copies"),
           on_unless("GPU occlusion culling", "Skips what is hidden behind something else.", "no_gpu_occlusion"),
       }},
      {"Frame generation",
       {
           on_off("Frame generation (next start)", "Pictures made between two of the game's. It adds input lag.", "lsfg"),
           {"Target", "As many pictures as it takes to reach this rate, never above the screen's. The first needs the FPS limit at 30.",
            {{"30 to 60 fps", nullptr}, {"60 fps", "fg_target_60"}, {"90 fps", "fg_target_90"}, {"120 fps", "fg_target_120"}}},
           {"Quality", "How finely it follows motion. Each step is about twice the GPU work.",
            {{"Light", nullptr}, {"Balanced", "lsfg_flow_50"}, {"Sharp", "lsfg_flow_100"}}},
       }},
      {"Performance",
       {
           on_off("Skip empty GPU barriers", "Turn it off if graphics glitch.", "tight_barriers"),
           on_off("Lighter GPU barriers", "Turn it off if graphics glitch.", "barrier_bits"),
           on_off("Fast depth test", "The colour pass skips hidden pixels earlier.", "fast_depth"),
           on_off("Fast textures", "Less CPU time in busy places. Old glitches can come back, such as large blood patches.",
                  "fast_textures"),
           on_off("GPU texture unswizzle", "The GPU puts textures in order instead of the CPU, so areas load with less stutter.",
                  "gpu_unswizzle"),
           on_off("Asynchronous presentation", "A thread of its own puts frames on screen, at most one frame behind.",
                  "async_present"),
           on_unless("Game threads on the fast cores", "Off: the system places them.", "no_affinity"),
           on_unless("Async shaders", "New shaders are translated in the background, and what needs them shows a moment late.",
                     "no_async_shaders"),
           on_unless("Shader warm-up (next start)", "Builds the pipelines of earlier runs at start.", "no_warmup"),
           {"Pipeline threads (next start)", "Threads that build GPU pipelines.",
            {{"2", nullptr}, {"1", "pipeline_threads_1"}, {"3", "pipeline_threads_3"}, {"4", "pipeline_threads_4"}}},
           on_off("Extended dynamic state (next start)", "Fewer pipelines to build. Some drivers have bugs with it.",
                  "dynamic_state"),
           on_off("Vertex input dynamic state (next start)", "Fewer pipelines again. Some drivers have bugs with it.",
                  "vertex_input_state"),
           on_off("Low memory (next start)", "Smaller caches.", "low_memory"),
       }},
  };
  return all;
}

// What each switch is in the file, read again when it changes
long long read_at = -1;
bool is_on(const char *flag) {
  static ini::Values values;
  static std::unordered_map<std::string, bool> known;
  if (const long long now = ini::stamp(); now != read_at) {
    read_at = now;
    values = ini::read();
    known.clear();
  }
  const auto [it, unseen] = known.try_emplace(flag);
  if (unseen) it->second = ini::on(values, flag, access((ini::data_dir() + "/" + flag).c_str(), F_OK) == 0);
  return it->second;
}

void choose(const Row &row, const char *flag) {
  for (const Choice &c : row.choices)
    if (c.flag && is_on(c.flag) != (c.flag == flag)) ini::set(c.flag, c.flag == flag ? "1" : "");
  read_at = -1;  // (two writes can share a time stamp)
}

void draw_row(const Row &row) {
  const Choice *current = &row.choices.front();
  for (const Choice &c : row.choices)
    if (c.flag && is_on(c.flag)) current = &c;
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .35f);
  bool on = current->label == std::string_view("On");
  if (row.choices.size() == 2) {
    if (ImGui::Checkbox(row.title, &on)) choose(row, row.choices[current == &row.choices[0]].flag);
  } else if (ImGui::BeginCombo(row.title, current->label)) {
    for (const Choice &c : row.choices) {
      if (ImGui::Selectable(c.label, &c == current)) choose(row, c.flag);
      if (&c == current) ImGui::SetItemDefaultFocus();
    }
    ImGui::EndCombo();
  }
  if (ImGui::IsItemFocused() || ImGui::IsItemHovered()) ImGui::TextWrapped("%s", row.help);
}

void restore_defaults() {
  for (const Section &section : sections())
    for (const Row &row : section.rows) choose(row, nullptr);
}
} // namespace

void mod_lua::draw_settings() {
  if (!ImGui::CollapsingHeader("Settings", ImGuiTreeNodeFlags_DefaultOpen)) return;
  for (const Section &section : sections()) {
    if (!ImGui::TreeNode(section.title)) continue;
    for (const Row &row : section.rows) draw_row(row);
    ImGui::TreePop();
  }
  if (ImGui::Button("Restore default settings")) ImGui::OpenPopup("restore");
  if (ImGui::BeginPopup("restore")) {
    if (ImGui::Selectable("Keep my settings")) ImGui::CloseCurrentPopup();
    if (ImGui::Selectable("Restore them all")) restore_defaults();
    ImGui::EndPopup();
  }
  ImGui::Separator();
}
