#pragma once

#include <ds3231.h>

#include <acetimec.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

class Timezone {
public:
  struct Offset {
    std::int32_t seconds;
    char abbreviation[kAtcAbbrevSize];
  };

  Timezone();

  bool setZone(std::string_view name);
  const char* zoneName() const;

  bool localize(const DS3231::Datetime& utc, DS3231::Datetime* local);
  bool offsetAt(const DS3231::Datetime& utc, Offset* offset);

private:
  const AtcZoneInfo* info;
  AtcZoneRegistrar registrar;
  AtcZoneProcessor processor;
};
