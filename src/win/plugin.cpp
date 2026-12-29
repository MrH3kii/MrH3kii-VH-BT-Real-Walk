
// SCS telemetry SDK entry points and telemetry reception.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <optional>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <ctime>
#include "scssdk_telemetry.h"
#include "common/scssdk_telemetry_common_configs.h"
#include "common/scssdk_telemetry_common_gameplay_events.h"
#include "common/scssdk_telemetry_truck_common_channels.h"
#include "amtrucks/scssdk_ats.h"
#include "eurotrucks2/scssdk_eut2.h"
#include "core/config.h"
#include "core/coords.h"
#include "core/door_animation.h"
#include "core/door_choice.h"
#include "core/door_path.h"
#include "core/game_layout.h"
#include "core/hint.h"
#include "core/keys.h"
#include "core/recovery.h"
#include "core/settings.h"
#include "core/text.h"
#include "core/walk_session.h"
#include "core/walker.h"
#include "core/world.h"
#include "win/driver_hider.h"
#include "win/fade_window.h"
#include "win/game_camera.h"
#include "win/hint_window.h"
#include "win/input.h"
#include "win/log.h"
#include "win/physx_scene.h"
#include "win/region_focus.h"
#include "win/settings_window.h"
#include "win/dashboard_window.h"
#include <mmsystem.h>
#include <cstdint>

namespace {

void play_seatbelt_sound(bool fastened) {
  // Halk, rövid mechanikus csat-/kioldókattanás.
  // A statikus WAV-adat az aszinkron lejátszás alatt is érvényben marad.
  auto make_wav = [](bool latch) {
    constexpr unsigned rate = 22050;
    const unsigned count = latch ? 2205u : 1985u; // kb. 100 / 90 ms
    std::vector<unsigned char> wav(44 + count * 2, 0);
    auto put16 = [&wav](unsigned p, std::uint16_t v) {
      wav[p] = static_cast<unsigned char>(v);
      wav[p + 1] = static_cast<unsigned char>(v >> 8);
    };
    auto put32 = [&wav](unsigned p, std::uint32_t v) {
      for (unsigned i = 0; i < 4; ++i) wav[p + i] = static_cast<unsigned char>(v >> (i * 8));
    };
    wav[0]='R'; wav[1]='I'; wav[2]='F'; wav[3]='F';
    put32(4, static_cast<std::uint32_t>(wav.size() - 8));
    wav[8]='W'; wav[9]='A'; wav[10]='V'; wav[11]='E';
    wav[12]='f'; wav[13]='m'; wav[14]='t'; wav[15]=' ';
    put32(16, 16); put16(20, 1); put16(22, 1);
    put32(24, rate); put32(28, rate * 2); put16(32, 2); put16(34, 16);
    wav[36]='d'; wav[37]='a'; wav[38]='t'; wav[39]='a';
    put32(40, count * 2);
    for (unsigned i = 0; i < count; ++i) {
      const double t = static_cast<double>(i) / rate;
      // Két nagyon rövid ütés adja a műanyag/fém csat száraz kattanását.
      const double snap = (i < 90 ? std::exp(-t * 420.0) : 0.0);
      const double ring_freq = latch ? 760.0 : 590.0;
      const double ring_decay = latch ? 48.0 : 55.0;
      const double ring = std::sin(6.283185307179586 * ring_freq * t) *
                          std::exp(-t * ring_decay);
      const double secondary = (t > 0.012)
          ? 0.22 * std::sin(6.283185307179586 * (latch ? 1120.0 : 880.0) * (t - 0.012)) *
                std::exp(-(t - 0.012) * 75.0)
          : 0.0;
      const double sample = std::clamp(0.52 * snap + 0.34 * ring + secondary, -1.0, 1.0);
      // Körülbelül 15 dB-lel halkabb az előző változatnál.
      const auto pcm = static_cast<std::int16_t>(sample * (latch ? 4300.0 : 3900.0));
      put16(44 + i * 2, static_cast<std::uint16_t>(pcm));
    }
    return wav;
  };
  static const std::vector<unsigned char> latch_wav = make_wav(true);
  static const std::vector<unsigned char> release_wav = make_wav(false);
  const auto& wav = fastened ? latch_wav : release_wav;
  PlaySoundW(reinterpret_cast<LPCWSTR>(wav.data()), nullptr,
             SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}


constexpr const char* kVersion = "0.9.9";
constexpr double kTwoPi = 6.28318530717958647692;
struct DriverTelemetry {
  double fuel_liters = 0.0;
  double adblue_liters = 0.0;
  double average_consumption = 0.0;
  double fuel_range_km = 0.0;
  double odometer_km = 0.0;
  double oil_temperature_c = 0.0;
  double water_temperature_c = 0.0;
  bool fuel_warning = false;
  bool water_temperature_warning = false;
  bool fuel_valid = false;
  bool adblue_valid = false;
  bool consumption_valid = false;
  bool range_valid = false;
  bool odometer_valid = false;
  bool oil_temperature_valid = false;
  bool water_temperature_valid = false;
};

struct State {
  fw::Config config;
  fw::TruckState truck;
  DriverTelemetry telemetry;
  double trip_distance_km = 0.0;
  double engine_rpm = 0.0;
  int engine_gear = 0;
  bool speed_valid = false;
  bool engine_rpm_valid = false;
  bool engine_gear_valid = false;
  bool low_beam = false;
  bool high_beam = false;
  bool dashboard_started = false;
  bool seatbelt_fastened = false;
  std::string seatbelt_notice;
  double seatbelt_notice_time = 0.0;
  fw::Vec3 cabin_position;
  fw::Vec3 head_position;
  bool paused = true;
  fw::GameCamera camera;
  bool camera_ready = false;
  double unknown_camera_diagnostic_timer = 0.0;
  int unknown_camera_diagnostic_runs = 0;
  bool layout_confirmed = false;
  std::vector<fw::SavedSetting> pending_recovery;
  LARGE_INTEGER frequency{};
  LARGE_INTEGER last_frame{};
  double discovery_timer = 0;
  double input_check_timer = 0;
  fw::EdgeDetector toggle;
  fw::EdgeDetector settings_key;

  // G: fekvés / felkelés.
  fw::EdgeDetector lie_key;
  fw::EdgeDetector seatbelt_key;
  fw::EdgeDetector dashboard_key;
  std::optional<fw::GameCamera::SeatCamera> lie_base;
  bool lying = false;

  fw::Config wanted;
  bool ini_had_unknown_keys = false;
  int saved_camera = -1;
  fw::WalkSession session;
  fw::Walker walker;
  fw::PhysxScene physx;
  fw::RegionFocus region_focus;
  bool walking_on_physics = false;
  bool have_eye = false;
  fw::Vec3 eye;
  fw::DoorAnimation door;
  fw::DoorPath door_path;
  double door_final_yaw = 0;
  std::string door_reason;
  fw::DriverHider driver;
  std::optional<fw::GameCamera::SeatCamera> seat_base;
  bool door_switching = false;
};

State* g = nullptr;

void start_walk(const fw::SessionOutput& out);

std::wstring plugin_directory() {
  HMODULE module = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&plugin_directory), &module);
  wchar_t path[MAX_PATH] = {};
  GetModuleFileNameW(module, path, MAX_PATH);
  std::wstring result(path);
  const auto slash = result.find_last_of(L"\\/");
  return result.substr(0, slash == std::wstring::npos ? 0 : slash + 1);
}

std::wstring ini_path() { return plugin_directory() + L"VH-BT-Real-Walk.ini"; }

std::wstring g_documents_folder = L"Euro Truck Simulator 2";

std::wstring log_path() { return plugin_directory() + L"VH-BT-Real-Walk.log"; }

std::wstring fallback_log_path() {
  PWSTR documents = nullptr;
  std::wstring path;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents)))
    path = std::wstring(documents) + L"\\" + g_documents_folder + L"\\VH-BT-Real-Walk.log";
  CoTaskMemFree(documents);
  return path;
}

void apply_game_log() { fw::log_use_game(g->config.game_log || fw::log_file().empty()); }

std::wstring recovery_path() { return plugin_directory() + L"VH-BT-Real-Walk.recovery"; }

void remember_for_recovery(const std::vector<fw::SavedSetting>& settings) {
  std::ofstream out(std::filesystem::path(recovery_path()), std::ios::binary | std::ios::trunc);
  out << fw::format_recovery(settings);
  if (!out) fw::log_warning("VH-BT-Real-Walk.recovery could not be written: if the game quits while walking, the walking settings may stay saved");
}

void forget_recovery() {
  std::error_code ignored;
  std::filesystem::remove(std::filesystem::path(recovery_path()), ignored);
}

void load_recovery() {
  std::ifstream in(std::filesystem::path(recovery_path()), std::ios::binary);
  if (!in) return;
  std::stringstream text;
  text << in.rdbuf();
  g->pending_recovery = fw::parse_recovery(text.str());
}

void apply_pending_recovery() {
  if (g->pending_recovery.empty() || !g->camera_ready || g->paused || !g->truck.valid || g->session.phase() != fw::Phase::Driving) return;
  for (const auto& s : g->pending_recovery) {
    const bool ok = g->camera.restore_setting(s);
    fw::log_info(fw::strf("setting from a walk the game quit during: %s = \"%s\" %s", s.name.c_str(), s.value.c_str(),
                          ok ? "restored" : "could NOT be restored"));
  }
  g->pending_recovery.clear();
  forget_recovery();
}

void load_config() {
  std::ifstream in(std::filesystem::path(ini_path()), std::ios::binary);
  if (!in) {
    fw::log_warning("VH-BT-Real-Walk.ini was not found next to the DLL: the defaults are used");
    g->wanted = g->config;
    return;
  }
  std::stringstream text;
  text << in.rdbuf();
  std::vector<std::string> warnings;
  g->config = fw::parse_config(text.str(), warnings);
  for (const auto& w : warnings) {
    fw::log_warning("VH-BT-Real-Walk.ini " + w);
    if (w.find("unknown setting") != std::string::npos) g->ini_had_unknown_keys = true;
  }
  g->wanted = g->config;
  fw::log_info(fw::strf("settings: toggle key 0x%02X, lie key 0x%02X, discovery_log %d, switch_test %d, write_on_frame_start %d",
                        g->config.key_toggle, g->config.key_lie, g->config.discovery_log ? 1 : 0,
                        g->config.switch_test ? 1 : 0, g->config.write_on_frame_start ? 1 : 0));
}

SCSAPI_VOID on_placement(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (!value || value->type != SCS_VALUE_TYPE_dplacement) return;
  const auto& p = value->value_dplacement;
  g->truck.position = {p.position.x, p.position.y, p.position.z};
  g->truck.heading = p.orientation.heading * kTwoPi;
  g->truck.valid = true;
}

SCSAPI_VOID on_speed(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_float) {
    g->truck.speed = value->value_float.value;
    g->speed_valid = true;
  }
}

SCSAPI_VOID on_gameplay_event(const scs_event_t, const void* const event_info, const scs_context_t) {
  if (!g || !event_info) return;
  const auto* info = static_cast<const scs_telemetry_gameplay_event_t*>(event_info);
  if (!info->id || std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_job_delivered) != 0) return;

  std::string source;
  std::string target;
  double distance_km = 0.0;

  for (const scs_named_value_t* a = info->attributes; a && a->name; ++a) {
    if (std::strcmp(a->name, SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_distance_km) == 0 &&
        a->value.type == SCS_VALUE_TYPE_float) {
      distance_km = a->value.value_float.value;
    } else if (std::strcmp(a->name, SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_source_name) == 0 &&
               a->value.type == SCS_VALUE_TYPE_string && a->value.value_string.value) {
      source = a->value.value_string.value;
    } else if (std::strcmp(a->name, SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_target_name) == 0 &&
               a->value.type == SCS_VALUE_TYPE_string && a->value.value_string.value) {
      target = a->value.value_string.value;
    }
  }

  const auto path = std::filesystem::path(plugin_directory()) / L"VH-BT-Digital-Logbook.csv";
  const bool new_file = !std::filesystem::exists(path);
  std::ofstream file(path, std::ios::binary | std::ios::app);
  if (!file) {
    fw::log_warning("VH-BT Digital Logbook: could not open CSV file");
    return;
  }

  auto csv = [](const std::string& value) {
    std::string result(1, '"');
    for (char c : value) {
      if (c == '"') result += '"';
      result += c;
    }
    result += '"';
    return result;
  };

  if (new_file) file << "Date;Time;From;To;Distance_km\r\n";

  std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_s(&local, &now);
  char date[16]{};
  char time[16]{};
  std::strftime(date, sizeof(date), "%Y-%m-%d", &local);
  std::strftime(time, sizeof(time), "%H:%M:%S", &local);

  file << date << ';' << time << ';' << csv(source) << ';' << csv(target)
       << ';' << distance_km << "\r\n";
  if (!file) fw::log_warning("VH-BT Digital Logbook: CSV write failed");
}
SCSAPI_VOID on_parking_brake(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (value && value->type == SCS_VALUE_TYPE_bool) g->truck.parking_brake = value->value_bool.value != 0;
}

SCSAPI_VOID on_adblue(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_float) {
    g->telemetry.adblue_liters = value->value_float.value;
    g->telemetry.adblue_valid = true;
  }
}
SCSAPI_VOID on_engine_rpm(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_float) {
    g->engine_rpm = value->value_float.value;
    g->engine_rpm_valid = true;
  }
}
SCSAPI_VOID on_engine_gear(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_s32) {
    g->engine_gear = value->value_s32.value;
    g->engine_gear_valid = true;
  }
}
SCSAPI_VOID on_low_beam(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_bool)
    g->low_beam = value->value_bool.value != 0;
}
SCSAPI_VOID on_high_beam(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_bool)
    g->high_beam = value->value_bool.value != 0;
}
SCSAPI_VOID on_fuel(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_float) {
    g->telemetry.fuel_liters = value->value_float.value;
    g->telemetry.fuel_valid = true;
  }
}
SCSAPI_VOID on_fuel_warning(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (value && value->type == SCS_VALUE_TYPE_bool) g->telemetry.fuel_warning = value->value_bool.value != 0;
}
SCSAPI_VOID on_fuel_consumption(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_float) {
    g->telemetry.average_consumption = value->value_float.value;
    g->telemetry.consumption_valid = true;
  }
}
SCSAPI_VOID on_fuel_range(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_float) {
    g->telemetry.fuel_range_km = value->value_float.value;
    g->telemetry.range_valid = true;
  }
}
SCSAPI_VOID on_odometer(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_float) {
    g->telemetry.odometer_km = value->value_float.value;
    g->telemetry.odometer_valid = true;
  }
}
SCSAPI_VOID on_oil_temperature(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_float) {
    g->telemetry.oil_temperature_c = value->value_float.value;
    g->telemetry.oil_temperature_valid = true;
  }
}
SCSAPI_VOID on_water_temperature(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (g && value && value->type == SCS_VALUE_TYPE_float) {
    g->telemetry.water_temperature_c = value->value_float.value;
    g->telemetry.water_temperature_valid = true;
  }
}
SCSAPI_VOID on_water_temperature_warning(const scs_string_t, const scs_u32_t, const scs_value_t* const value, const scs_context_t) {
  if (value && value->type == SCS_VALUE_TYPE_bool) g->telemetry.water_temperature_warning = value->value_bool.value != 0;
}
SCSAPI_VOID on_configuration(const scs_event_t, const void* const event_info, const scs_context_t) {
  const auto* info = static_cast<const scs_telemetry_configuration_t*>(event_info);
  if (std::strcmp(info->id, SCS_TELEMETRY_CONFIG_truck) != 0) return;
  g->cabin_position = {};
  bool head_found = false;
  for (const scs_named_value_t* a = info->attributes; a->name; ++a) {
    if (a->value.type != SCS_VALUE_TYPE_fvector) continue;
    const auto& v = a->value.value_fvector;
    if (std::strcmp(a->name, SCS_TELEMETRY_CONFIG_ATTRIBUTE_cabin_position) == 0) g->cabin_position = {v.x, v.y, v.z};
    if (std::strcmp(a->name, SCS_TELEMETRY_CONFIG_ATTRIBUTE_head_position) == 0) {
      g->head_position = {v.x, v.y, v.z};
      head_found = true;
    }
  }
  g->truck.head_known = head_found;
  g->truck.head_in_truck = g->cabin_position + g->head_position;
  fw::log_info(fw::strf("truck configuration: driver's head at (%.2f, %.2f, %.2f) in truck space%s", g->truck.head_in_truck.x,
                        g->truck.head_in_truck.y, g->truck.head_in_truck.z, head_found ? "" : " (head position missing)"));
}

SCSAPI_VOID on_paused(const scs_event_t, const void*, const scs_context_t) { g->paused = true; }
SCSAPI_VOID on_started(const scs_event_t, const void*, const scs_context_t) { g->paused = false; }

double frame_seconds() {
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  const double dt = static_cast<double>(now.QuadPart - g->last_frame.QuadPart) / static_cast<double>(g->frequency.QuadPart);
  g->last_frame = now;
  return dt;
}

void log_lines(const std::vector<std::string>& lines, const std::string& prefix = "") {
  for (const auto& line : lines) fw::log_info(prefix + line);
}

void discovery(double dt) {
  g->discovery_timer += dt;
  if (g->discovery_timer < 1.0) return;
  g->discovery_timer = 0;
  std::vector<std::string> lines;
  g->camera.resolve_cameras(lines);
  g->camera.describe(g->truck.position, lines);
  for (const auto& line : g->physx.describe()) lines.push_back(line);
  if (g->session.phase() == fw::Phase::Walking)
    for (const auto& line : g->physx.probe(g->walker.feet(), g->truck.position)) lines.push_back(line);
  lines.push_back(fw::strf("truck: (%.2f, %.2f, %.2f) heading %.4f rad, speed %.2f m/s, parking brake %d, paused %d",
                           g->truck.position.x, g->truck.position.y, g->truck.position.z, g->truck.heading,
                           g->truck.speed, g->truck.parking_brake ? 1 : 0, g->paused ? 1 : 0));
  log_lines(lines, "[discovery] ");
}

void switch_test() {
  const bool down = fw::combo_down(g->config.key_toggle, fw::key_down);
  const bool focused = fw::game_window_focused();
  if (!g->toggle.update(down)) return;
  std::vector<std::string> lines;
  lines.push_back(fw::strf("toggle key pressed, game window focused %d", focused ? 1 : 0));
  if (!focused) {
    log_lines(lines, "[switch-test] ");
    return;
  }
  g->camera.resolve_cameras(lines);
  const int active = g->camera.active_index();
  const int free = g->camera.free_index();
  if (active != free) {
    g->saved_camera = active;
    lines.push_back(fw::strf("requesting the free camera (%d), the active one was %d: %s", free, active,
                             g->camera.request(free) ? "written" : "FAILED"));
  } else {
    lines.push_back(fw::strf("requesting the previous camera (%d): %s", g->saved_camera,
                             g->camera.request(g->saved_camera) ? "written" : "FAILED"));
  }
  log_lines(lines, "[switch-test] ");
}

// Restore the camera offset saved when the lying view was activated.
// Keep the current yaw and pitch so mouse-look does not snap back.
void lie_restore() {
  if (!g->lie_base) {
    g->lying = false;
    return;
  }

  const auto current = g->camera.seat_camera();
  if (!current || current->object != g->lie_base->object) {
    fw::log_warning("the lying camera could not be restored because the interior camera changed");
    g->lie_base.reset();
    g->lying = false;
    return;
  }

  fw::GameCamera::SeatCamera restore = *g->lie_base;
  restore.yaw = current->yaw;
  restore.pitch = current->pitch;

  if (!g->camera.write_seat(restore))
    fw::log_warning("the original interior camera position could not be restored");

  g->lie_base.reset();
  g->lying = false;
  fw::log_info("lying view ended; original camera position restored");
}

// G toggles the lowered interior camera view.
void lie_toggle() {
  if (g->lying) {
    lie_restore();
    return;
  }

  const auto base = g->camera.seat_camera();
  if (!base) {
    fw::log_info("lying view unavailable: the active camera is not the truck interior camera");
    return;
  }

  fw::GameCamera::SeatCamera lowered = *base;

  // Lower the interior camera by approximately 35 cm.
  // The exact bed position differs between truck models and is not measured yet.
  lowered.offset[2] -= 0.35f;

  if (!g->camera.write_seat(lowered)) {
    fw::log_warning("the lying camera position could not be applied");
    return;
  }

  g->lie_base = *base;
  g->lying = true;
  fw::log_info("lying camera view activated; press the lie key again to get up");
}

// The interior camera's own values during an in-cab door move.
void seat_frame(const fw::DoorFrame& f) {
  if (f.seat == fw::SeatMotion::None) return;
  if (!g->seat_base) {
    g->seat_base = g->camera.seat_camera();
    if (!g->seat_base) return;
    const auto& b = *g->seat_base;
    fw::log_info(fw::strf("seat camera: offset (%.2f, %.2f, %.2f), yaw %.2f, pitch %.2f",
                          b.offset[1], b.offset[2], b.offset[3], b.yaw, b.pitch));
  }
  const auto& base = *g->seat_base;
  const int side = g->door_path.side;
  const fw::SeatPose p = f.seat == fw::SeatMotion::Turn
                             ? fw::seat_turn(f.seat_t, side, base.yaw, base.pitch)
                             : fw::seat_climb(f.seat_t, side, base.yaw, base.pitch, g->door_path.steps > 0 ? 0.45 : 0.12);
  fw::GameCamera::SeatCamera s = base;
  s.offset[1] += static_cast<float>(p.lateral);
  s.offset[2] += static_cast<float>(p.up);
  s.yaw = static_cast<float>(p.yaw);
  s.pitch = static_cast<float>(p.pitch);
  g->camera.write_seat(s);
}

void seat_restore() {
  if (g->seat_base) g->camera.write_seat(*g->seat_base);
  g->seat_base.reset();
}

void driver_hide() {
  if (!g->config.hide_driver) return;
  std::vector<std::string> lines;
  g->driver.hide(lines);
  log_lines(lines);
}

void return_to_truck(bool restore_camera, const std::string& reason) {
  // Never leave the interior camera lowered when returning to the truck.
  lie_restore();

  if (!g->door_switching) {
    g->door.cancel();
    fw::fade_window_set(0);
    seat_restore();
  }
  {
    std::vector<std::string> driver_lines;
    g->driver.show(driver_lines);
    log_lines(driver_lines);
  }
  g->session.force_return(reason);
  g->have_eye = false;
  if (restore_camera && g->saved_camera >= 0 && !g->camera.request(g->saved_camera))
    fw::log_warning("the previous camera could not be requested back");
  g->camera.speed_restore();
  g->camera.look_scale_restore();
  g->camera.mirrors_restore();
  g->camera.adviser_restore();
  g->camera.developer_restore();
  forget_recovery();
  g->saved_camera = -1;
  fw::log_info("back in the truck: " + reason);
}

bool free_camera_position_plausible() {
  return fw::free_camera_position_plausible(g->camera.read_position(), g->truck.position, g->layout_confirmed);
}

void layout_check_failed() {
  return_to_truck(true, "the free camera's position does not look right");
  fw::log_error("walking is switched off for this session: the free camera layout check failed");
  g->camera_ready = false;
}

void begin_exit(const std::string& reason, fw::Vec3 feet, fw::Vec3 eye) {
  fw::log_info(reason);
  g->saved_camera = g->camera.active_index();
  if (!free_camera_position_plausible()) {
    layout_check_failed();
    return;
  }
  g->walker.reset(feet);
  if (!g->camera.write_position(fw::to_camera(eye)))
    fw::log_warning("the exit point could not be written before the switch: the game may load the map at the old camera position");
  if (!g->camera.developer_enable()) fw::log_warning("g_developer could not be switched on: the free camera may not activate");
  if (!g->camera.speed_freeze()) fw::log_warning("the free camera speed could not be set to 0: the view may drift while walking");
  if (!g->camera.mirrors_hide()) fw::log_warning("the HUD mirrors could not be hidden");
  if (g->config.hide_hud && !g->camera.adviser_hide()) fw::log_warning("the speedometer and the map could not be hidden");
  remember_for_recovery(g->camera.saved_settings());
  if (!g->camera.request(g->camera.free_index())) return_to_truck(true, "the free camera could not be requested");
}

void begin_exit(const std::string& reason) {
  const fw::Vec3 feet = fw::exit_point(g->truck, g->config);
  fw::Walker w;
  w.reset(feet);
  begin_exit(reason, feet, w.eye(g->config));
}

fw::World* physics_world() { return g->config.collision_enabled ? g->physx.world() : nullptr; }

fw::DoorPath door_geometry(int side, std::optional<double> ground) {
  const fw::DoorSettings settings = fw::door_settings(g->config);
  const double estimate = ground.value_or(g->truck.position.y + g->config.ground_offset);
  fw::DoorPath path = fw::door_path(g->truck, g->config, side, estimate, settings);
  if (ground) return path;
  if (fw::World* world = physics_world()) {
    if (const auto hit = world->ground_below({path.ground.x, path.sill.y, path.ground.z}, 6.0))
      path = fw::door_path(g->truck, g->config, side, hit->height, settings);
  }
  return path;
}

std::string free_text(std::optional<double> free) { return free ? fw::strf("%.2f m", *free) : std::string("not measured"); }

fw::DoorTiming door_timing() {
  fw::DoorTiming timing = fw::door_timing(g->config);
  timing.switch_timeout = fw::kSwitchTimeout;
  return timing;
}

void begin_door_exit() {
  const int driver = fw::driver_side(g->truck);
  const fw::DoorPath driver_path = door_geometry(driver, std::nullopt);
  const auto driver_free = fw::door_free_space(physics_world(), driver_path);
  std::optional<double> passenger_free;
  fw::DoorPath passenger_path;
  if (driver_free && *driver_free < g->config.door_min_free) {
    passenger_path = door_geometry(-driver, std::nullopt);
    passenger_free = fw::door_free_space(physics_world(), passenger_path);
  }
  const fw::DoorSide choice = fw::choose_door(driver_free, passenger_free, g->config.door_min_free);
  if (choice == fw::DoorSide::None) {
    g->session.force_return("both doors are squeezed");
    fw::log_info("not leaving the truck: both doors are squeezed (driver side " + free_text(driver_free) + ", passenger side " +
                 free_text(passenger_free) + ")");
    return;
  }
  g->door_path = choice == fw::DoorSide::Driver ? driver_path : passenger_path;
  g->door_final_yaw = fw::exit_yaw_on(g->truck, g->config, g->door_path.side);
  g->door.start_exit(g->door_path, g->door_final_yaw, door_timing());
  fw::log_info(fw::strf("leaving by the %s door (driver side %s, passenger side %s): sill %.2f m above the ground, %d step(s)",
                        choice == fw::DoorSide::Driver ? "driver" : "passenger", free_text(driver_free).c_str(),
                        free_text(passenger_free).c_str(), g->door_path.sill.y - g->door_path.ground.y, g->door_path.steps));
}

void begin_door_enter(const std::string& reason, bool by_key) {
  g->have_eye = false;
  const fw::Vec3 feet = g->walker.feet();
  const int side = fw::nearer_door(g->truck, g->config, feet, fw::door_settings(g->config));
  g->door_path = door_geometry(side, feet.y);
  const double distance = fw::horizontal_distance(feet, g->door_path.sill);
  const bool close = by_key && fw::near_door(g->door_path, feet, g->config.enter_near_door);
  const double yaw = fw::layout::camera_yaw_to_heading(g->camera.yaw().value_or(0.0));
  g->door_reason = reason;
  g->door.start_enter(g->door_path, feet, yaw, close, door_timing());
  fw::log_info(fw::strf("entering the truck (%s, %.1f m from the door): %s", close ? "near: steps up" : "far: blink", distance,
                        reason.c_str()));
}

void door_frame(double dt) {
  const fw::DoorFrame f = g->door.step(g->paused ? 0.0 : (std::min)(dt, fw::kMaxStepSeconds));
  fw::fade_window_set(g->paused ? 0.0 : f.blackout);
  const bool entering = g->door.entering();
  if (!g->paused) seat_frame(f);
  if (f.switch_now) {
    if (entering) {
      g->door_switching = true;
      return_to_truck(true, g->door_reason);
      g->door_switching = false;
      g->door.switched();
    } else {
      seat_restore();
      begin_exit("leaving the truck", g->door_path.ground, f.eye);
    }
    return;
  }
  if (f.camera && (entering || g->session.phase() == fw::Phase::Walking)) {
    if (!g->camera.write_position(fw::to_camera(f.eye))) {
      return_to_truck(true, "the free camera's position could not be written");
      return;
    }
    g->camera.set_yaw(fw::layout::heading_to_camera_yaw(f.yaw));
    g->camera.set_pitch(0.0);
  }
  if (!f.done) return;
  seat_restore();
  if (f.failed) {
    return_to_truck(true, "the game did not switch to the free camera");
  } else if (!entering) {
    fw::SessionOutput out;
    out.command = fw::Command::StartWalk;
    out.start_feet = g->door_path.ground;
    out.start_yaw = g->door_final_yaw;
    start_walk(out);
  }
}

void door_switched() {
  if (!free_camera_position_plausible()) {
    layout_check_failed();
    return;
  }
  g->layout_confirmed = true;
  if (!g->camera.look_scale_set(g->config.mouse_sensitivity)) fw::log_warning("the mouse sensitivity could not be set");
  g->door.switched();
  driver_hide();
}

void hint_frame(bool focused) {
  fw::HintInput in;
  in.enabled = g->config.key_hints && g->config.key_toggle != 0;
  in.focused = focused;
  in.paused = g->paused;
  in.animating = g->door.active();
  in.driving = g->session.phase() == fw::Phase::Driving;
  in.walking = g->session.phase() == fw::Phase::Walking && g->have_eye;
  in.can_leave = fw::truck_parked(g->truck);
  if (in.enabled && in.walking) {
    const fw::Vec3 feet = g->walker.feet();
    const int side = fw::nearer_door(g->truck, g->config, feet, fw::door_settings(g->config));
    const fw::DoorPath path = fw::door_path(g->truck, g->config, side, feet.y, fw::door_settings(g->config));
    in.at_door = fw::near_door(path, feet, fw::kDoorHintDistance);
  }
  const fw::Hint hint = fw::choose_hint(in);
  fw::hint_window_show(fw::key_name(g->config.key_toggle), fw::hint_text(hint, g->camera.language()));
}

fw::World& walking_world(fw::FlatWorld& flat) {
  fw::World* physics = g->config.collision_enabled ? g->physx.world() : nullptr;
  if ((physics != nullptr) != g->walking_on_physics) {
    g->walking_on_physics = physics != nullptr;
    if (physics) g->walker.settle(*physics);
    fw::log_info(physics ? std::string("ground and collision: from the game's physics")
                         : "ground and collision: flat ground (physx " + g->physx.status() + ")");
  }
  return physics ? *physics : flat;
}

void start_walk(const fw::SessionOutput& out) {
  if (!free_camera_position_plausible()) {
    layout_check_failed();
    return;
  }
  g->layout_confirmed = true;
  driver_hide();
  g->walker.reset(out.start_feet);
  g->region_focus.reset();
  {
    fw::FlatWorld flat(out.start_feet.y);
    g->walking_on_physics = false;
    walking_world(flat);
  }
  if (!g->camera.set_pitch(0.0)) fw::log_warning("the free camera's pitch could not be set");
  if (!g->camera.set_yaw(fw::layout::heading_to_camera_yaw(out.start_yaw))) fw::log_warning("the free camera's direction could not be set");
  if (!g->camera.look_scale_set(g->config.mouse_sensitivity)) fw::log_warning("the mouse sensitivity could not be set");
  g->eye = g->walker.eye(g->config);
  g->have_eye = true;
  const fw::Vec3 f = g->walker.feet();
  fw::log_info(fw::strf("walking from (%.2f, %.2f, %.2f), estimated ground %.2f", f.x, f.y, f.z, out.start_feet.y));
}

void walk(double dt, bool focused) {
  const auto yaw = g->camera.yaw();
  if (!yaw) {
    return_to_truck(true, "the free camera's direction could not be read");
    return;
  }
  const auto down = [](int key) { return fw::keyboard_hook_down(key) || fw::key_down(key); };
  const fw::WalkKeys keys = fw::map_keys(focused, g->paused, down, g->config);
  if (g->config.collision_enabled) {
    std::vector<std::string> focus_lines;
    g->region_focus.update(g->walker.feet(), dt, focus_lines);
    log_lines(focus_lines);
  }
  fw::FlatWorld flat(g->walker.feet().y);
  g->walker.step(keys, fw::layout::camera_yaw_to_heading(*yaw), dt, g->config, walking_world(flat));
  g->eye = g->walker.eye(g->config);
  {
    std::vector<std::string> driver_lines;
    if (g->config.hide_driver) {
      g->driver.hide(driver_lines);
      g->driver.tick(dt, driver_lines);
    } else {
      g->driver.show(driver_lines);
    }
    log_lines(driver_lines);
  }
}

void write_eye() {
  if (!g->have_eye || g->session.phase() != fw::Phase::Walking) return;
  if (!g->camera.write_position(fw::to_camera(g->eye))) return_to_truck(true, "the free camera's position could not be written");
}

void check_input(double dt) {
  if (!g->config.directinput_filter) return;
  g->input_check_timer += dt;
  if (g->input_check_timer < 2.0) return;
  g->input_check_timer = 0;
  const std::string report = fw::directinput_filter_check();
  if (report.empty()) return;
  if ((g->config.discovery_log && g->session.phase() != fw::Phase::Driving) || report.find("overwritten") != std::string::npos)
    fw::log_info("DirectInput reads in the last 2 s: " + report);
}

void take_settings() {
  for (const auto& line : fw::settings_window_take_log()) {
    fw::log_info(line);
    if (line == "settings saved to VH-BT-Real-Walk.ini") g->ini_had_unknown_keys = false;
  }
  if (auto wanted = fw::settings_window_take_wanted()) g->wanted = *wanted;
  const bool walking = g->session.phase() != fw::Phase::Driving;
  const fw::Config next = fw::apply_settings(g->config, g->wanted, walking);
  if (fw::same_settings(next, g->config)) return;

  const bool keys_changed =
      next.key_forward != g->config.key_forward ||
      next.key_back != g->config.key_back ||
      next.key_left != g->config.key_left ||
      next.key_right != g->config.key_right ||
      next.key_run != g->config.key_run ||
      next.key_lie != g->config.key_lie ||
      next.key_seatbelt != g->config.key_seatbelt ||
      next.key_dashboard != g->config.key_dashboard;

  const bool sensitivity_changed = next.mouse_sensitivity != g->config.mouse_sensitivity;
  g->config = next;
  apply_game_log();

  if (keys_changed) {
    const std::vector<int> keys{
        g->config.key_forward,
        g->config.key_back,
        g->config.key_left,
        g->config.key_right,
        g->config.key_run,
        g->config.key_lie,
        g->config.key_seatbelt,
        g->config.key_dashboard
    };
    fw::keyboard_hook_watch(keys);
    fw::keyboard_hook_block_always({g->config.key_seatbelt, g->config.key_dashboard});
    if (g->config.directinput_filter)
      fw::directinput_filter_watch(keys);
    else
      fw::directinput_filter_watch({g->config.key_seatbelt, g->config.key_dashboard});
  }

  if (walking && sensitivity_changed && g->camera_ready && !g->camera.look_scale_set(g->config.mouse_sensitivity))
    fw::log_warning("the mouse sensitivity could not be set");
}

void settings_hotkey(bool focused) {
  if (!g->settings_key.update(focused && fw::combo_down(g->config.key_settings, fw::key_down))) return;
  if (fw::settings_window_is_open()) {
    fw::settings_window_close();
    return;
  }
  fw::SettingsWindowSetup setup;
  setup.current = g->wanted;
  setup.ini_path = ini_path();
  setup.ini_had_unknown_keys = g->ini_had_unknown_keys;
  setup.game_window = GetForegroundWindow();
  setup.version = kVersion;
  if (!fw::settings_window_open(setup)) fw::log_warning("the settings window could not be opened");
}

void update_dashboard() {
  if (!g || !g->dashboard_started) return;

  vhbt::dashboard::DashboardData data{};

  data.speed_kmh = std::fabs(g->truck.speed) * 3.6;
  data.speed_valid = g->speed_valid;

  data.rpm = g->engine_rpm;
  data.rpm_valid = g->engine_rpm_valid;

  data.gear = g->engine_gear;
  data.gear_valid = g->engine_gear_valid;

  data.fuel_liters = g->telemetry.fuel_liters;
  data.fuel_valid = g->telemetry.fuel_valid;

  data.adblue_liters = g->telemetry.adblue_liters;
  data.adblue_valid = g->telemetry.adblue_valid;

  data.average_consumption = g->telemetry.average_consumption;
  data.consumption_valid = g->telemetry.consumption_valid;

  data.odometer_km = g->telemetry.odometer_km;
  data.odometer_valid = g->telemetry.odometer_valid;
  data.trip_km = g->trip_distance_km;
  data.trip_valid = true;

  data.fuel_range_km = g->telemetry.fuel_range_km;
  data.range_valid = g->telemetry.range_valid;

  data.oil_temp_c = g->telemetry.oil_temperature_c;
  data.oil_valid = g->telemetry.oil_temperature_valid;

  data.water_temp_c = g->telemetry.water_temperature_c;
  data.water_valid = g->telemetry.water_temperature_valid;

  data.low_beam = g->low_beam;
  data.high_beam = g->high_beam;
  data.parking_brake = g->truck.parking_brake;
  data.seatbelt_fastened = g->seatbelt_fastened;

  vhbt::dashboard::update(data);
}
SCSAPI_VOID on_frame_start(const scs_event_t, const void*, const scs_context_t) {
  if (g->camera_ready && g->config.write_on_frame_start) write_eye();
}

SCSAPI_VOID on_frame_end(const scs_event_t, const void*, const scs_context_t) {
  const double dt = frame_seconds();
  if (g->session.phase() == fw::Phase::Driving && !g->paused && g->speed_valid && std::isfinite(g->truck.speed) && std::isfinite(dt) && dt > 0.0 && dt <= 1.0) {
    g->trip_distance_km += std::fabs(g->truck.speed) * dt / 1000.0;
  }
  if (g->config.discovery_log) discovery(dt);
  apply_pending_recovery();
  take_settings();
  settings_hotkey(fw::game_window_focused());

  const bool dashboard_focused = fw::game_window_focused();
  const auto vhbt_key_down = [](int key) {
    return fw::keyboard_hook_down(key) || fw::key_down(key);
  };

  const bool dashboard_pressed = g->dashboard_key.update(
      dashboard_focused &&
      fw::combo_down(g->config.key_dashboard, vhbt_key_down));

  if (dashboard_pressed) vhbt::dashboard::toggle_visible();

  const bool seatbelt_pressed = g->seatbelt_key.update(
      dashboard_focused &&
      !g->paused &&
      g->session.phase() == fw::Phase::Driving &&
      fw::combo_down(g->config.key_seatbelt, vhbt_key_down));

  if (seatbelt_pressed) {
    g->seatbelt_fastened = !g->seatbelt_fastened;
    play_seatbelt_sound(g->seatbelt_fastened);
    g->seatbelt_notice = g->seatbelt_fastened
        ? "Biztonsági öv becsatolva"
        : "Biztonsági öv kicsatolva";
    g->seatbelt_notice_time = 2.5;
  }
  update_dashboard();

  if (!g->camera_ready) {
    // Sample on frame callbacks rather than relying on telemetry started/placement state.
    // This diagnostic performs reads only and is safe while the player is in the cab.
    if (g->unknown_camera_diagnostic_runs < 10) {
      g->unknown_camera_diagnostic_timer += std::max(0.0, dt);
      if (g->unknown_camera_diagnostic_timer >= 1.0) {
        g->unknown_camera_diagnostic_timer = 0.0;
        ++g->unknown_camera_diagnostic_runs;
        std::vector<std::string> diagnostic_lines;
        fw::log_info(fw::strf("delayed camera diagnostic sample %d/10 (paused=%d, truck_valid=%d, speed_valid=%d, speed=%.3f)",
                              g->unknown_camera_diagnostic_runs, g->paused ? 1 : 0, g->truck.valid ? 1 : 0,
                              g->speed_valid ? 1 : 0, g->truck.speed));
        g->camera.diagnose_unknown_build(diagnostic_lines);
        log_lines(diagnostic_lines);
      }
    }
    fw::keyboard_hook_block(false);
    fw::hint_window_show("", "");
    return;
  }

  {
    std::vector<std::string> physx_lines;
    g->physx.update(g->camera.world_key(), g->truck.position, g->truck.valid, dt, physx_lines);
    log_lines(physx_lines);
  }

  if (g->config.switch_test) {
    switch_test();
    return;
  }

  const bool focused = fw::game_window_focused();

  // The lie key is accepted only in the cab while stationary.
  // If already lying, it remains accepted so the user can always get up.
  const bool lie_allowed =
      focused &&
      !g->paused &&
      !g->door.active() &&
      g->session.phase() == fw::Phase::Driving &&
      (g->lying || (g->truck.valid && std::fabs(g->truck.speed) <= fw::kMaxParkedSpeed));

  // Use the hook state too: it still sees the key when the hook swallows it.
  const auto lie_key_down = [](int key) {
    return fw::keyboard_hook_down(key) || fw::key_down(key);
  };

  const bool lie_pressed =
      g->lie_key.update(lie_allowed && fw::combo_down(g->config.key_lie, lie_key_down));

  // If G and the exit key are pressed together, G takes priority.
  bool toggle =
      g->toggle.update(focused && fw::combo_down(g->config.key_toggle, fw::key_down)) &&
      !g->door.active() &&
      !lie_pressed;

  if (toggle && g->session.phase() == fw::Phase::Driving && g->seatbelt_fastened) {
    toggle = false;
    g->seatbelt_notice = "Kapcsold ki a biztonsági övet a kiszálláshoz!";
    g->seatbelt_notice_time = 3.0;
  }

  if (lie_pressed) lie_toggle();

  if (toggle && g->session.phase() == fw::Phase::Driving) {
    std::vector<std::string> lines;
    if (!g->camera.resolve_cameras(lines)) log_lines(lines);
  }

  fw::SessionInput in;
  in.truck = g->truck;
  in.toggle_pressed = toggle;
  in.active_camera = g->camera.active_index();
  in.free_camera = g->camera.free_index();
  in.dt = g->paused && g->door.active() ? 0.0 : dt;
  in.walker_feet = g->walker.feet();
  const fw::SessionOutput out = g->session.update(in, g->config);

  switch (out.command) {
    case fw::Command::None:
      if (!out.reason.empty()) fw::log_info("not leaving the truck: " + out.reason);
      break;
    case fw::Command::RequestFreeCamera:
      if (g->config.door_animation) begin_door_exit();
      else begin_exit(out.reason);
      break;
    case fw::Command::StartWalk:
      if (g->door.active()) door_switched();
      else start_walk(out);
      break;
    case fw::Command::Walk:
      if (!g->door.active()) walk(dt, focused);
      break;
    case fw::Command::Return:
      if (g->config.door_animation && !g->door.active() && g->have_eye) begin_door_enter(out.reason, toggle);
      else return_to_truck(true, out.reason);
      break;
    case fw::Command::ReturnKeepCamera:
      return_to_truck(false, out.reason);
      break;
  }

  if (g->door.active()) door_frame(dt);
  hint_frame(focused);

  if (g->seatbelt_notice_time > 0.0) {
    g->seatbelt_notice_time = std::max(0.0, g->seatbelt_notice_time - std::max(0.0, dt));
    fw::hint_window_show(
        fw::key_name(g->config.key_seatbelt),
        g->seatbelt_notice
    );
  }
  if (g->camera_ready && !g->config.write_on_frame_start) write_eye();

  // While lying, swallow the lie key and the walking keys, but leave the mouse and other controls available.
  fw::keyboard_hook_block(
      g->camera_ready &&
      (g->session.phase() != fw::Phase::Driving || g->door.active() || g->lying));

  check_input(dt);
}

bool register_all(const scs_telemetry_init_params_v101_t* p, bool ats) {
  bool ok = true;
  ok &= p->register_for_event(SCS_TELEMETRY_EVENT_frame_start, on_frame_start, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_event(SCS_TELEMETRY_EVENT_frame_end, on_frame_end, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_event(SCS_TELEMETRY_EVENT_paused, on_paused, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_event(SCS_TELEMETRY_EVENT_started, on_started, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_event(SCS_TELEMETRY_EVENT_configuration, on_configuration, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_event(SCS_TELEMETRY_EVENT_gameplay, on_gameplay_event, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_world_placement, SCS_U32_NIL, SCS_VALUE_TYPE_dplacement,
                                SCS_TELEMETRY_CHANNEL_FLAG_none, on_placement, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_speed, SCS_U32_NIL, SCS_VALUE_TYPE_float,
                                SCS_TELEMETRY_CHANNEL_FLAG_none, on_speed, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_parking_brake, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                                SCS_TELEMETRY_CHANNEL_FLAG_none, on_parking_brake, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_engine_rpm, SCS_U32_NIL, SCS_VALUE_TYPE_float,
                                SCS_TELEMETRY_CHANNEL_FLAG_none, on_engine_rpm, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_engine_gear, SCS_U32_NIL, SCS_VALUE_TYPE_s32,
                                SCS_TELEMETRY_CHANNEL_FLAG_none, on_engine_gear, nullptr) == SCS_RESULT_ok;
  if (!ats) {
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_adblue, SCS_U32_NIL, SCS_VALUE_TYPE_float,
                                SCS_TELEMETRY_CHANNEL_FLAG_none, on_adblue, nullptr) == SCS_RESULT_ok;
  }
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_light_low_beam, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                                SCS_TELEMETRY_CHANNEL_FLAG_none, on_low_beam, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_light_high_beam, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                                SCS_TELEMETRY_CHANNEL_FLAG_none, on_high_beam, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_fuel, SCS_U32_NIL, SCS_VALUE_TYPE_float, SCS_TELEMETRY_CHANNEL_FLAG_none, on_fuel, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_fuel_warning, SCS_U32_NIL, SCS_VALUE_TYPE_bool, SCS_TELEMETRY_CHANNEL_FLAG_none, on_fuel_warning, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_fuel_average_consumption, SCS_U32_NIL, SCS_VALUE_TYPE_float, SCS_TELEMETRY_CHANNEL_FLAG_none, on_fuel_consumption, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_fuel_range, SCS_U32_NIL, SCS_VALUE_TYPE_float, SCS_TELEMETRY_CHANNEL_FLAG_none, on_fuel_range, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_odometer, SCS_U32_NIL, SCS_VALUE_TYPE_float, SCS_TELEMETRY_CHANNEL_FLAG_none, on_odometer, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_oil_temperature, SCS_U32_NIL, SCS_VALUE_TYPE_float, SCS_TELEMETRY_CHANNEL_FLAG_none, on_oil_temperature, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_water_temperature, SCS_U32_NIL, SCS_VALUE_TYPE_float, SCS_TELEMETRY_CHANNEL_FLAG_none, on_water_temperature, nullptr) == SCS_RESULT_ok;
  ok &= p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_water_temperature_warning, SCS_U32_NIL, SCS_VALUE_TYPE_bool, SCS_TELEMETRY_CHANNEL_FLAG_none, on_water_temperature_warning, nullptr) == SCS_RESULT_ok;
  return ok;
}

}  // namespace

extern "C" {

SCSAPI_RESULT scs_telemetry_init(const scs_u32_t version, const scs_telemetry_init_params_t* const params) {
  if (version != SCS_TELEMETRY_VERSION_1_01) return SCS_RESULT_unsupported;
  const auto* p = static_cast<const scs_telemetry_init_params_v101_t*>(params);
  fw::log_init(p->common.log);
  const bool ats = std::strcmp(p->common.game_id, SCS_GAME_ID_ATS) == 0;
  if (std::strcmp(p->common.game_id, SCS_GAME_ID_EUT2) != 0 && !ats) {
    fw::log_use_game(true);
    fw::log_warning(std::string("only Euro Truck Simulator 2 and American Truck Simulator are supported, not ") + p->common.game_id);
    fw::log_close();
    return SCS_RESULT_unsupported;
  }

  g_documents_folder = ats ? L"American Truck Simulator" : L"Euro Truck Simulator 2";
  g = new State();
  fw::log_open(log_path(), fallback_log_path());
  fw::log_info(fw::strf("loading %s (%s, telemetry game version %u.%u)", kVersion, p->common.game_name,
                        SCS_GET_MAJOR_VERSION(p->common.game_version), SCS_GET_MINOR_VERSION(p->common.game_version)));
  load_config();
  apply_game_log();
  load_recovery();
  QueryPerformanceFrequency(&g->frequency);
  QueryPerformanceCounter(&g->last_frame);

  std::vector<std::string> lines;
  const ULONGLONG search_start = GetTickCount64();
  g->camera_ready = g->camera.init(lines);
  lines.push_back(fw::strf("the search in the game executable took %llu ms", GetTickCount64() - search_start));
  log_lines(lines);

  if (g->camera_ready && g->camera.verified_build()) {
    std::vector<std::string> driver_lines;
    g->driver.init(driver_lines);
    log_lines(driver_lines);
  }

  if (g->camera_ready && g->config.collision_enabled) {
    std::vector<std::string> physx_lines;
    const ULONGLONG physx_start = GetTickCount64();
    g->physx.init(physx_lines);
    g->region_focus.init(physx_lines);
    physx_lines.push_back(fw::strf("physx: the search in the game executable took %llu ms", GetTickCount64() - physx_start));
    log_lines(physx_lines);
  }

  if (!g->camera_ready) fw::log_warning("walking is off: not everything was found in this game build (see the lines above)");

  if (!register_all(p, ats)) {
    fw::log_error("the telemetry callbacks could not be registered");
    delete g;
    g = nullptr;
    fw::log_close();
    return SCS_RESULT_generic_error;
  }

  if (vhbt::dashboard::start()) {
    g->dashboard_started = true;
    fw::log_info("VH-BT Digital Dashboard window started");
  } else {
    fw::log_warning("VH-BT Digital Dashboard window could not be started");
  }

  // Include G in the watched keys so it can be swallowed while the lying view is active.
  if (!fw::keyboard_hook_start({g->config.key_forward, g->config.key_back, g->config.key_left,
                                g->config.key_right, g->config.key_run, g->config.key_lie,
                                g->config.key_seatbelt, g->config.key_dashboard}))
    fw::log_warning("the keyboard hook could not be installed: walking and VH-BT command keys may reach the game");
  else
    fw::keyboard_hook_block_always({g->config.key_seatbelt, g->config.key_dashboard});

  if (g->camera_ready && !fw::fade_window_start())
    fw::log_warning("the blink overlay window could not be created: the door blink is skipped (the steps remain)");
  if (g->camera_ready && !fw::hint_window_start())
    fw::log_warning("the key hint window could not be created: no key hints");

  std::vector<std::string> input_lines;
  int patched = 0;
  if (g->config.directinput_filter) {
    patched = fw::directinput_filter_start(
        {g->config.key_forward, g->config.key_back, g->config.key_left, g->config.key_right,
         g->config.key_run, g->config.key_lie, g->config.key_seatbelt, g->config.key_dashboard},
        input_lines);
  } else {
    patched = fw::directinput_filter_start(
        {g->config.key_seatbelt, g->config.key_dashboard}, input_lines);
  }
  log_lines(input_lines);
  if (patched == 0)
    fw::log_warning("the DirectInput filter could not be installed: VH-BT command keys may reach the game");
  else
    fw::log_info(fw::strf("DirectInput keyboard filter installed (%d interface variant(s))", patched));

  fw::log_info("loaded");
  return SCS_RESULT_ok;
}

SCSAPI_VOID scs_telemetry_shutdown(void) {
  if (!g) return;

  if (g->dashboard_started) {
    vhbt::dashboard::stop();
    g->dashboard_started = false;
  }

  fw::settings_window_shutdown();
  for (const auto& line : fw::settings_window_take_log()) fw::log_info(line);

  // Restore the lying view even if the player is still in the cab when the plugin unloads.
  lie_restore();

  if (g->camera_ready && g->session.phase() != fw::Phase::Driving) {
    const auto settings = g->camera.saved_settings();
    return_to_truck(true, "the game is unloading the plugin");
    remember_for_recovery(settings);
  }

  fw::fade_window_set(0);
  fw::fade_window_stop();
  fw::hint_window_show("", "");
  fw::hint_window_stop();
  g->physx.stop();
  fw::directinput_filter_stop();
  fw::keyboard_hook_stop();
  fw::log_info("unloaded");
  fw::log_close();
  delete g;
  g = nullptr;
}

}  // extern "C"
