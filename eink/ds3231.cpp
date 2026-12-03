#include <ds3231.h>

#include <cstring>
#include <utility>

namespace {

constexpr std::uint8_t seconds_register = 0x00;
constexpr std::uint8_t alarm1_seconds_register = 0x07;
constexpr std::uint8_t alarm2_minutes_register = 0x0b;
constexpr std::uint8_t control_register = 0x0e;
constexpr std::uint8_t status_register = 0x0f;

constexpr std::uint8_t alarm_mask_bit = 0x80;
constexpr std::uint8_t control_intcn = 0x04;
constexpr std::uint8_t control_a1ie = 0x01;
constexpr std::uint8_t control_a2ie = 0x02;
constexpr std::uint8_t status_a1f = 0x01;
constexpr std::uint8_t status_a2f = 0x02;
constexpr std::uint8_t status_osf = 0x80;
constexpr std::uint8_t month_century = 0x80;

// Convert the binary coded decimal (bcd) value to an integer.
// With the most significant bit to the left, the format is:
//
//     H0 H1 H2 H3 L0 L1 L2 L3
//
// where the four H bits are the 10's place decimal digit and the four L bits are the 1's place
// decimal digit. For example:
//
//     0 1 1 0 0 0 1 1
//
// is 63, because 0b0110 is 6 and 0b0011 is 3. Neither nibble will ever exceed 9.
//
int from_bcd(std::uint8_t value) {
  return (value >> 4) * 10 + (value & 0x0f);
}

std::uint8_t to_bcd(int value) {
  return static_cast<std::uint8_t>(((value / 10) << 4) | (value % 10));
}

int day_of_week(int year, int month, int day) {
  constexpr int offsets[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  const int shifted = year - (month < 3 ? 1 : 0);
  const int sunday_based =
      (shifted + shifted / 4 - shifted / 100 + shifted / 400 + offsets[month - 1] + day) % 7;
  return sunday_based + 1;
}

}  // namespace

std::uint32_t unix_time(const DS3231::Datetime& when) {
  // Howard Hinnant's days_from_civil, with the epoch shifted from 0000-03-01 to
  // 1970-01-01. Correct for any proleptic Gregorian date; this clock only does
  // 1900 to 2099.
  int year = when.year;
  const unsigned month = static_cast<unsigned>(when.month);
  const unsigned day = static_cast<unsigned>(when.day);
  year -= month <= 2;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const unsigned year_of_era = static_cast<unsigned>(year - era * 400);
  const unsigned day_of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const unsigned day_of_era =
      year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
  const std::int32_t days = era * 146097 + static_cast<int>(day_of_era) - 719468;

  return static_cast<std::uint32_t>(days * 86400 + when.hour * 3600 + when.minute * 60 +
                                    when.second);
}

DS3231::DS3231(Options options)
: options(options) {
}

bool DS3231::writeRegisters(std::uint8_t first, const std::uint8_t* values, std::size_t count) {
  std::uint8_t message[8];
  if (count + 1 > sizeof message) {
    return false;
  }
  message[0] = first;
  std::memcpy(message + 1, values, count);

  const int rc = i2c_write_timeout_us(options.instance, options.address, message, count + 1,
                                      false, options.timeout_μs);
  return rc == static_cast<int>(count + 1);
}

bool DS3231::readRegisters(std::uint8_t first, std::uint8_t* values, std::size_t count) {
  int rc = i2c_write_timeout_us(options.instance, options.address, &first, 1, true,
                                options.timeout_μs);
  if (rc != 1) {
    return false;
  }

  rc = i2c_read_timeout_us(options.instance, options.address, values, count, false,
                           options.timeout_μs);
  return rc == static_cast<int>(count);
}

bool DS3231::updateRegister(std::uint8_t address, std::uint8_t clear, std::uint8_t set) {
  std::uint8_t value;
  if (!readRegisters(address, &value, 1)) {
    return false;
  }

  value = (value & ~clear) | set;
  return writeRegisters(address, &value, 1);
}

bool DS3231::configurePerMinuteAlarm() {
  // All four mask bits set makes alarm 2 match once per minute, when the
  // seconds roll over to zero.
  const std::uint8_t masks[3] = {alarm_mask_bit, alarm_mask_bit, alarm_mask_bit};
  if (!writeRegisters(alarm2_minutes_register, masks, sizeof masks)) {
    return false;
  }

  const std::uint8_t control = control_intcn | control_a2ie;
  if (!writeRegisters(control_register, &control, 1)) {
    return false;
  }

  return clearAlarmFlags();
}

bool DS3231::configureSecondsAlarm(int second) {
  // A1M1 clear with A1M2, A1M3 and A1M4 set is "match when the seconds match",
  // the finest repeating alarm the chip offers. The registers are seconds,
  // minutes, hours, day/date; only the first carries a value.
  //
  // `to_bcd` of anything under 60 leaves the high bit clear, which is what
  // makes A1M1 zero.
  const std::uint8_t registers[4] = {to_bcd(second), alarm_mask_bit, alarm_mask_bit,
                                     alarm_mask_bit};
  if (!writeRegisters(alarm1_seconds_register, registers, sizeof registers)) {
    return false;
  }

  const std::uint8_t control = control_intcn | control_a1ie;
  if (!writeRegisters(control_register, &control, 1)) {
    return false;
  }

  return clearAlarmFlags();
}

bool DS3231::setAlarmSecond(int second) {
  const std::uint8_t value = to_bcd(second);
  return writeRegisters(alarm1_seconds_register, &value, 1);
}

bool DS3231::disableAlarms() {
  const std::uint8_t control = control_intcn;
  if (!writeRegisters(control_register, &control, 1)) {
    return false;
  }

  return clearAlarmFlags();
}

bool DS3231::clearAlarmFlags() {
  return updateRegister(status_register, status_a1f | status_a2f, 0);
}

bool DS3231::readTime(Datetime* when) {
  std::uint8_t raw[7];
  if (!readRegisters(seconds_register, raw, sizeof raw)) {
    return false;
  }

  when->second = from_bcd(raw[0] & 0x7f);
  when->minute = from_bcd(raw[1] & 0x7f);
  when->hour = from_bcd(raw[2] & 0x3f);
  when->day_of_week = raw[3] & 0x07;
  when->day = from_bcd(raw[4] & 0x3f);
  when->month = from_bcd(raw[5] & 0x1f);
  when->year = ((raw[5] & month_century) ? 1900 : 2000) + from_bcd(raw[6]);
  return true;
}

bool DS3231::setTime(const Datetime& when) {
  const bool nineteen_hundreds = when.year < 2000;

  const std::uint8_t values[7] = {
      to_bcd(when.second),
      to_bcd(when.minute),
      to_bcd(when.hour),
      static_cast<std::uint8_t>(day_of_week(when.year, when.month, when.day)),
      to_bcd(when.day),
      static_cast<std::uint8_t>(to_bcd(when.month) |
                                (nineteen_hundreds ? month_century : 0)),
      to_bcd(when.year - (nineteen_hundreds ? 1900 : 2000))};

  if (!writeRegisters(seconds_register, values, sizeof values)) {
    return false;
  }

  return updateRegister(status_register, status_osf, 0);
}
