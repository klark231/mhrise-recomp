// nn::oe: estado de la aplicación en el sistema. Lo que el juego usa como reloj tiene que avanzar:
// CRI Mana (los vídeos) mide la reproducción con GetProgramTotalActiveTime (main+0xa5154c), y con 0
// fijo el vídeo se queda en los primeros frames.
//
// La Flip es una consola en modo portátil que nunca cambia de estado: rendimiento normal, siempre en primer
// plano y sin mensajes del sistema (los eventos de aviso existen pero no se señalan nunca). Grabación, capturas
// y la imagen de copyright no tienen dónde ir.

#include <sys/system_properties.h>
#ifdef __ANDROID__
#include <jni.h>
#endif
#include <unistd.h>
#include <time.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "nnsdk/runtime.h"
#include "nnsdk/types.h"
#include "nnsdk/ini.h"
#include "nnsdk/activity.h"

namespace {
nnsdk::ActivityState g_activity;
}

nnsdk::ActivityState& nnsdk::activity_state() { return g_activity; }

#ifdef __ANDROID__
extern "C" JNIEXPORT void JNICALL Java_io_github_iamwilmar_mhriseport_GameActivity_00024RuntimeLifecycle_update(
    JNIEnv*, jclass, jboolean resumed, jboolean releasing_surface) {
    if (g_activity.update(resumed, releasing_surface)) nnsdk::update_audio_activity(resumed);
}
#endif

namespace nn {
namespace os {
class SystemEvent;  // su primer miembro es el SystemEventType: misma dirección
}
namespace time {
struct PosixTime {
    int64_t value;
};
}  // namespace time
namespace settings {
enum Language : int;
struct LanguageCode {  // como en settings.cpp
    char string[8];
    static LanguageCode Make(Language language);
};
}  // namespace settings
}  // namespace nn

namespace nn::oe {

enum OperationMode : uint8_t { OperationMode_Handheld = 0, OperationMode_Console = 1 };
enum PerformanceMode : int { PerformanceMode_Normal = 0, PerformanceMode_Boost = 1 };
enum FocusState : uint8_t { FocusState_InFocus = 1, FocusState_OutOfFocus = 2, FocusState_Background = 3 };
enum CpuBoostMode : int {};
enum FocusHandlingMode : int {};
enum WindowOriginMode : int {};

struct DisplayVersion {
    char value[16];
};

namespace {

// El SystemEvent de los mensajes del sistema (en el sdk, un global que devuelve GetNotificationMessageEvent).
// os.cpp crea su evento al primer uso, sin señalar.
alignas(16) unsigned char g_message_event[0x40];

// Configuración de rendimiento por modo (la de serie del portátil: 1020 MHz de CPU, 384 de GPU).
int g_performance_config[2] = {0x00010000, 0x00020000};

// El idioma que pide el juego: el de Android traducido a los que trae MH Rise en su control.nacp (japonés,
// inglés de EE. UU., francés, alemán, italiano, español de España y de Latinoamérica, ruso, coreano y chino
// tradicional y simplificado). Se puede forzar con <datos>/idioma.txt (un código de Nintendo: "es", "es-419"…).
std::string desired_language() {
    const char* env = getenv("NIER_DATA");
    std::string path = std::string(env ? env : "/sdcard/NieR") + "/idioma.txt";
    if (FILE* f = fopen(path.c_str(), "r")) {
        char code[16] = {};
        bool ok = fscanf(f, "%15s", code) == 1;
        fclose(f);
        if (ok) return code;
    }
    char locale[PROP_VALUE_MAX] = {};
    if (__system_property_get("persist.sys.locale", locale) <= 0) __system_property_get("ro.product.locale", locale);
    std::string l = locale;  // "es-CO", "zh-Hant-TW", "en-US"…
    std::string lang = l.substr(0, l.find('-')), rest = l.size() > lang.size() ? l.substr(lang.size()) : "";
    if (lang == "ja" || lang == "fr" || lang == "de" || lang == "it" || lang == "ru" || lang == "ko") return lang;
    if (lang == "es") return rest.empty() || rest == "-ES" ? "es" : "es-419";
    if (lang == "zh")
        return rest.find("Hant") != std::string::npos || rest.find("TW") != std::string::npos ||
                       rest.find("HK") != std::string::npos || rest.find("MO") != std::string::npos
                   ? "zh-Hant"
                   : "zh-Hans";
    return "en-US";
}

}  // namespace

void Initialize() {}

// Tiempo activo desde que arrancó el programa (en la consola no cuenta el tiempo en suspensión).
TimeSpan GetProgramTotalActiveTime() {
    return TimeSpan{std::chrono::duration_cast<std::chrono::nanoseconds>(g_activity.active_time()).count()};
}

settings::LanguageCode GetDesiredLanguage() {
    static const std::string code = [] {
        std::string c = desired_language();
        printf("[oe] idioma: %s\n", c.c_str());
        return c;
    }();
    settings::LanguageCode out{};
    strncpy(out.string, code.c_str(), sizeof out.string - 1);
    return out;
}

void GetDisplayVersion(DisplayVersion* out) {
    memset(out, 0, sizeof *out);
    strcpy(out->value, "16.0.1");
}

}  // namespace nn::oe

namespace {

// Where MH Rise 16.0.2 has its picture size as constants ("mov w, #height", "mov w, #width"): view, window textures
struct SizeSite {
    size_t height_at, width_at;
    uint32_t height_register, width_register;
};
constexpr SizeSite kDockedSites[] = {{0x6b0fa80, 0x6b0fa84, 3, 2}, {0x771d050, 0x771d058, 2, 1}, {0x771d1b8, 0x771d1c8, 2, 1}};
constexpr SizeSite kHandheldSites[] = {{0x6b0f8b8, 0x6b0f8bc, 3, 2}};

constexpr uint32_t mov(uint32_t reg, int value) { return 0x52800000u | (static_cast<uint32_t>(value) << 5) | reg; }

template <size_t N>
bool sites_hold(const SizeSite (&sites)[N], int width, int height) {
    const uint8_t* main = nnsdk::host().main_base;
    for (const SizeSite& s : sites) {
        uint32_t h, w;
        memcpy(&h, main + s.height_at, sizeof h);
        memcpy(&w, main + s.width_at, sizeof w);
        if (h != mov(s.height_register, height) || w != mov(s.width_register, width)) return false;
    }
    return true;
}

float g_view_aspect = 16.0f / 9.0f;

void set_view_size(bool docked) {
    int width = docked ? 1920 : 1280, height = docked ? 1080 : 720;
    const int own_width = width, own_height = height;
    if (nnsdk::ini::on("view_16_10")) height = width * 10 / 16;
    else if (nnsdk::ini::on("view_4_3")) height = width * 3 / 4;
    else if (nnsdk::ini::on("view_21_9")) width = height * 21 / 9;
    // Docked 16:9 only. render_150 needs the larger memory of os_memory.cpp when the game loads an area
    else if (docked && nnsdk::ini::on("render_133")) width = 2560, height = 1440;
    else if (docked && nnsdk::ini::on("render_150")) width = 2880, height = 1620;
    if (width == own_width && height == own_height) return;
    const bool known = nnsdk::host().main_size > 0x771d1cc &&
        (docked ? sites_hold(kDockedSites, own_width, own_height) : sites_hold(kHandheldSites, own_width, own_height));
    if (!known) {
        printf("[oe] view size: not the main this knows (16.0.2), the picture stays %dx%d\n", own_width, own_height);
        return;
    }
    auto write = [&](const SizeSite& s) {
        return nnsdk::write_main_code(s.height_at, mov(s.height_register, height)) &&
               nnsdk::write_main_code(s.width_at, mov(s.width_register, width));
    };
    if (!(docked ? std::ranges::all_of(kDockedSites, write) : std::ranges::all_of(kHandheldSites, write))) return;
    g_view_aspect = static_cast<float>(width) / static_cast<float>(height);
    printf("[oe] view size: %dx%d\n", width, height);
}

}  // namespace

namespace nnsdk {
bool docked() {
    static const bool on = [] {
        const bool d = nnsdk::ini::on("dock_mode");
        printf("[oe] mode: %s\n", d ? "docked (dock_mode)" : "handheld");
        set_view_size(d);
        return d;
    }();
    return on;
}
float view_aspect() { return g_view_aspect; }
}  // namespace nnsdk

namespace nn::oe {

OperationMode GetOperationMode() { return nnsdk::docked() ? OperationMode_Console : OperationMode_Handheld; }
PerformanceMode GetPerformanceMode() { return nnsdk::docked() ? PerformanceMode_Boost : PerformanceMode_Normal; }
FocusState GetCurrentFocusState() { return g_activity.foreground() ? FocusState_InFocus : FocusState_Background; }
bool IsCpuOverclockEnabled() { return false; }

// The handheld's 720p, or the TV's 1080p when docked.
void GetDefaultDisplayResolution(int* width, int* height) {
    *height = nnsdk::docked() ? 1080 : 720;
    *width = nnsdk::docked() ? 1920 : 1280;
}
void GetDefaultDisplayResolutionChangeEvent(os::SystemEvent*) {}

os::SystemEventType* GetNotificationMessageEvent() { return reinterpret_cast<os::SystemEventType*>(g_message_event); }
bool TryPopNotificationMessage(uint32_t*) { return false; }

int GetPerformanceConfiguration(PerformanceMode mode) { return g_performance_config[mode == PerformanceMode_Boost]; }
void SetPerformanceConfiguration(PerformanceMode mode, int config) {
    g_performance_config[mode == PerformanceMode_Boost] = config;
}
void SetCpuBoostMode(CpuBoostMode) {}

void SetFocusHandlingMode(FocusHandlingMode) {}
void SetResumeNotificationEnabled(bool) {}
void SetOperationModeChangedNotificationEnabled(bool) {}
void SetPerformanceModeChangedNotificationEnabled(bool) {}
void EnterExitRequestHandlingSection() {}
void LeaveExitRequestHandlingSection() {}

void FinishStartupLogo() {}
void EnableRecording() {}
void DisableRecording() {}
void EnableScreenShot() {}
void DisableScreenShot() {}
void InitializeCopyrightFrameBuffer(void*, size_t) {}
void SetCopyrightImage(const void*, size_t, int, int, int, int, WindowOriginMode) {}
void SetCopyrightVisibility(bool) {}

// Aviso de mantenimiento de los servidores: no hay servidores.
void SendServerMaintenanceOverlayNotification(time::PosixTime, time::PosixTime) {}

}  // namespace nn::oe
