#include <settings.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include <hardware/flash.h>
#include <pico/flash.h>

namespace {

constexpr std::array<char, 4> magic_value = {'b', 'o', 'x', '\0'};
constexpr std::uint16_t current_version = 1;
constexpr unsigned enter_exit_timeout_ms = 1000;
// FLASH_PAGE_SIZE is 256 (bytes)
// FLASH_SECTOR_SIZE is 4096 (bytes)

struct alignas(FLASH_PAGE_SIZE) Record {
  std::array<char, 4> magic;
  std::uint16_t version;
  char temperature_unit;
  // Was padding, which `encode` has always zeroed, so a record written before
  // this field existed reads back as right-side up. No version bump needed.
  char upside_down;
  char font[64];
  char time_zone[64];
  // These four were the start of `wifi_ssid`, which nothing has ever filled in.
  // So, as with `upside_down`, older records are still valid and have zeros.
  char emphasis;
  char layout;
  char mono_chrome;
  char twenty_four_hour;
  char wifi_ssid[28];
  char wifi_password[64];
  std::uint32_t crc32;
};

static_assert(sizeof(Record) == FLASH_PAGE_SIZE);
constexpr int slots_per_sector = FLASH_SECTOR_SIZE / int(sizeof(Record));

std::uint32_t crc32_of(const void* data, std::size_t size) {
  const auto* const bytes = static_cast<const unsigned char*>(data);
  std::uint32_t crc = 0xffffffff;
  for (std::size_t i = 0; i < size; ++i) {
    crc ^= bytes[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
  }
  return ~crc;
}

bool erased(const Record& record) {
  return record.magic == std::array<char, 4>{0xff, 0xff, 0xff, 0xff};
}

bool valid(const Record& record) {
  return record.magic == magic_value && record.version <= current_version &&
         record.crc32 == crc32_of(&record, offsetof(Record, crc32));
}

void encode(const Settings& settings, Record* record) {
  std::memset(record, 0, sizeof *record);
  record->magic = magic_value;
  record->version = current_version;
  record->temperature_unit = settings.temperature_unit;
  record->upside_down = settings.upside_down;
  record->emphasis = settings.emphasis;
  record->layout = settings.layout;
  record->mono_chrome = settings.mono_chrome;
  record->twenty_four_hour = settings.twenty_four_hour;
  std::memcpy(record->font, settings.font, sizeof record->font);
  std::memcpy(record->time_zone, settings.time_zone, sizeof record->time_zone);
  std::memcpy(record->wifi_ssid, settings.wifi_ssid, sizeof record->wifi_ssid);
  std::memcpy(record->wifi_password, settings.wifi_password, sizeof record->wifi_password);
  record->crc32 = crc32_of(record, offsetof(Record, crc32));
}

void decode(const Record& record, Settings* settings) {
  std::memset(settings, 0, sizeof *settings);
  settings->temperature_unit = record.temperature_unit;
  settings->upside_down = record.upside_down;
  settings->emphasis = record.emphasis;
  settings->layout = record.layout;
  settings->mono_chrome = record.mono_chrome;
  settings->twenty_four_hour = record.twenty_four_hour;
  std::memcpy(settings->font, record.font, sizeof settings->font);
  std::memcpy(settings->time_zone, record.time_zone, sizeof settings->time_zone);
  std::memcpy(settings->wifi_ssid, record.wifi_ssid, sizeof settings->wifi_ssid);
  std::memcpy(settings->wifi_password, record.wifi_password, sizeof settings->wifi_password);

  settings->font[sizeof settings->font - 1] = '\0';
  settings->time_zone[sizeof settings->time_zone - 1] = '\0';
  settings->wifi_ssid[sizeof settings->wifi_ssid - 1] = '\0';
  settings->wifi_password[sizeof settings->wifi_password - 1] = '\0';
}

constexpr std::uint32_t sector_offset = PICO_FLASH_SIZE_BYTES - 2 * FLASH_SECTOR_SIZE;

static_assert(slots_per_sector * int(sizeof(Record)) == FLASH_SECTOR_SIZE);

const Record* slots() {
  return reinterpret_cast<const Record*>(XIP_BASE + sector_offset);
}

bool program(int slot, const Record& record) {
  struct ProgramRequest {
    int slot;
    const Record* record;
  };

  const auto critical_region = [](void* param) {
    const auto* const request = static_cast<const ProgramRequest*>(param);
    flash_range_program(sector_offset + request->slot * sizeof(Record),
                        reinterpret_cast<const std::uint8_t*>(request->record), sizeof(Record));
  };

  ProgramRequest request = {slot, &record};
  return flash_safe_execute(critical_region, &request, enter_exit_timeout_ms) == PICO_OK;
}

bool erase() {
  const auto critical_region = [](void*) {
    flash_range_erase(sector_offset, FLASH_SECTOR_SIZE);
  };

  return flash_safe_execute(critical_region, nullptr, enter_exit_timeout_ms) == PICO_OK;
}

}  // namespace

SettingsStore::SettingsStore()
: have_last_saved(false), current_slot(-1) {
  std::memset(&last_saved, 0, sizeof last_saved);
}

bool SettingsStore::load(Settings* settings) {
  std::memset(settings, 0, sizeof *settings);

  const Record* const sector = slots();
  int found = -1;
  bool dirty = false;
  for (int i = 0; i < slots_per_sector; ++i) {
    if (erased(sector[i])) {
      continue;
    }
    dirty = true;
    if (valid(sector[i])) {
      found = i;
    }
  }

  if (found < 0) {
    if (dirty) {
      erase();
    }
    current_slot = -1;
    return false;
  }

  decode(sector[found], settings);
  last_saved = *settings;
  have_last_saved = true;
  current_slot = found;
  return true;
}

bool SettingsStore::save(const Settings& settings) {
  if (have_last_saved && std::memcmp(&last_saved, &settings, sizeof settings) == 0) {
    return true;
  }

  const Record* const sector = slots();
  int next = 0;
  for (int i = 0; i < slots_per_sector; ++i) {
    if (!erased(sector[i])) {
      next = i + 1;
    }
  }

  if (next >= slots_per_sector) {
    if (!erase()) {
      return false;
    }
    next = 0;
  }

  Record record;
  encode(settings, &record);
  if (!program(next, record)) {
    return false;
  }

  last_saved = settings;
  have_last_saved = true;
  current_slot = next;
  return true;
}

bool SettingsStore::clear() {
  if (!erase()) {
    return false;
  }
  have_last_saved = false;
  current_slot = -1;
  return true;
}

int SettingsStore::slot() const {
  return current_slot;
}
