
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace fw {

// Ctrl billentyű kombináció
inline constexpr int kKeyCtrl = 0x100;

struct Config {
  // [keys] - Windows billentyűkódok
  int key_toggle = 'F';  // F: ki- és beszállás
  int key_lie = 'G';     // G: lefekvés / felkelés
  int key_settings = 0;  // Beállításablak kikapcsolva
  int key_forward = 'W';
  int key_back = 'S';
  int key_left = 'A';
  int key_right = 'D';
  int key_run = 0x10;  // Shift
  int key_seatbelt = 'B';  // B: seat belt
  int key_dashboard = 0x79;  // F10: dashboard show/hide

  // [walker]
  double walk_speed = 1.4;
  double run_speed = 4.0;
  double eye_height = 1.7;
  bool head_bob = true;
  double head_bob_amplitude = 0.03;
  double exit_side_distance = 1.5;
  bool exit_face_door = true;
  double exit_face_angle = 22.0;
  double ground_offset = 0.0;
  bool door_animation = true;
  double door_step_time = 0.8;
  double door_fade_time = 0.25;
  double door_out = 0.7;
  double door_sill_below_head = 1.0;
  double door_min_free = 0.8;
  double enter_near_door = 3.0;
  bool hide_hud = true;
  bool key_hints = true;
  bool hide_driver = true;
  double max_distance = 150.0;
  double mouse_sensitivity = 0.25;

  // [collision]
  bool collision_enabled = true;
  double collision_radius = 0.40;
  double step_height = 0.45;
  double step_down_max = 0.6;
  double ground_follow_time = 0.12;

  // [light]

  // [debug]
  bool game_log = false;
  bool discovery_log = false;
  bool write_on_frame_start = false;
  bool directinput_filter = false;
  bool switch_test = false;
};

// Windows virtual key code from a name
int parse_key(std::string_view name);

// Key code name for the INI and UI
std::string key_name(int code);

// Reads settings from INI text
Config parse_config(std::string_view text, std::vector<std::string>& warnings);

}  // namespace fw
