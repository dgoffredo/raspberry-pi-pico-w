#pragma once

namespace picoline {
class Console;
}  // namespace picoline

class Display;
class SettingsStore;
class Timezone;

struct Settings {
  char font[64];
  char time_zone[64];
  char wifi_ssid[28];
  char wifi_password[64];
  char temperature_unit;
  bool upside_down;
  // '0' plus the value of the `Emphasis` or `Layout`, or zero if never saved.
  char emphasis;
  char layout;
  bool mono_chrome;
  bool twenty_four_hour;
};

class SettingsStore {
public:
  SettingsStore();

  bool load(Settings* settings);
  bool save(const Settings& settings);
  bool clear();

  int slot() const;

private:
  Settings last_saved;
  bool have_last_saved;
  int current_slot;
};

// Defined in eink.cpp, where the full types are available.
void save_settings(picoline::Console& console, SettingsStore& store, const Timezone& timezone,
                   const Display& display);
