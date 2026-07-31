#include <timezone.h>

#include <cstring>

namespace {

constexpr std::size_t max_zone_name_length = 32;

bool to_epoch_seconds(const DS3231::Datetime& utc, atc_time_t* seconds) {
  AtcOffsetDateTime odt = {};
  odt.year = static_cast<std::int16_t>(utc.year);
  odt.month = static_cast<std::uint8_t>(utc.month);
  odt.day = static_cast<std::uint8_t>(utc.day);
  odt.hour = static_cast<std::uint8_t>(utc.hour);
  odt.minute = static_cast<std::uint8_t>(utc.minute);
  odt.second = static_cast<std::uint8_t>(utc.second);
  odt.offset_seconds = 0;

  *seconds = atc_offset_date_time_to_epoch_seconds(&odt);
  return *seconds != kAtcInvalidEpochSeconds;
}

int sunday_based_day_of_week(std::int16_t year, std::uint8_t month, std::uint8_t day) {
  return atc_plain_date_day_of_week(year, month, day) % 7 + 1;
}

}  // namespace

Timezone::Timezone()
: info(&kAtcZonedb2025ZoneAmerica_New_York) {
  atc_registrar_init(&registrar, kAtcZonedb2025ZoneAndLinkRegistry,
                     kAtcZonedb2025ZoneAndLinkRegistrySize);
  atc_processor_init(&processor);
  atc_processor_init_for_zone_info(&processor, info);
}

bool Timezone::setZone(std::string_view name) {
  if (name.size() > max_zone_name_length) {
    return false;
  }

  char buffer[max_zone_name_length + 1];
  std::memcpy(buffer, name.data(), name.size());
  buffer[name.size()] = '\0';

  const AtcZoneInfo* const found = atc_registrar_find_by_name(&registrar, buffer);
  if (found == nullptr) {
    return false;
  }

  info = found;
  atc_processor_init_for_zone_info(&processor, info);
  return true;
}

const char* Timezone::zoneName() const {
  return atc_zone_info_zone_name(info);
}

bool Timezone::localize(const DS3231::Datetime& utc, DS3231::Datetime* local) {
  atc_time_t seconds;
  if (!to_epoch_seconds(utc, &seconds)) {
    return false;
  }

  const AtcTimeZone zone = {info, &processor};
  AtcZonedDateTime zdt;
  atc_zoned_date_time_from_epoch_seconds(&zdt, seconds, &zone);
  if (atc_zoned_date_time_is_error(&zdt)) {
    return false;
  }

  local->year = zdt.year;
  local->month = zdt.month;
  local->day = zdt.day;
  local->day_of_week = sunday_based_day_of_week(zdt.year, zdt.month, zdt.day);
  local->hour = zdt.hour;
  local->minute = zdt.minute;
  local->second = zdt.second;
  return true;
}

bool Timezone::offsetAt(const DS3231::Datetime& utc, Offset* offset) {
  atc_time_t seconds;
  if (!to_epoch_seconds(utc, &seconds)) {
    return false;
  }

  const AtcTimeZone zone = {info, &processor};
  AtcZonedExtra extra;
  atc_zoned_extra_from_epoch_seconds(&extra, seconds, &zone);
  if (atc_zoned_extra_is_error(&extra)) {
    return false;
  }

  offset->seconds = extra.req_std_offset_seconds + extra.req_dst_offset_seconds;
  std::memcpy(offset->abbreviation, extra.abbrev, sizeof offset->abbreviation);
  return true;
}
