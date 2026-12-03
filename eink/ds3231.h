#pragma once

#include <hardware/i2c.h>

#include <cstddef>
#include <cstdint>

class DS3231 {
public:
  struct Datetime {
    int year;
    int month;
    int day;
    int day_of_week;
    int hour;  // 24-hour
    int minute;
    int second;
  };

  struct Options {
    i2c_inst_t* instance = i2c0;
    std::uint8_t address = 0x68;
    unsigned timeout_μs = 10 * 1000;
  };

  explicit DS3231(Options options);

  // Fire INT/SQW at the top of every minute, and clear any pending alarm.
  bool configurePerMinuteAlarm();

  // Fire INT/SQW whenever the seconds register reads `second`, and clear any
  // pending alarm. This is alarm 1 rather than alarm 2, because alarm 2 has no
  // seconds register.
  //
  // Note that this still fires only once per minute: the chip has no "every N
  // seconds" mode. A sub-minute cadence comes from moving the target on each
  // wake -- see `setAlarmSecond`.
  bool configureSecondsAlarm(int second);

  // Move the alarm-1 match to `second`, leaving the mask and enable bits as
  // `configureSecondsAlarm` left them. One register write, which is why the
  // move-the-target trick is nearly free: the alarm flag has to be cleared over
  // I2C on every wake anyway.
  bool setAlarmSecond(int second);

  // Stop either alarm from asserting INT/SQW, and release it. The clock keeps
  // time.
  bool disableAlarms();

  // Release INT/SQW so that it can assert again.
  bool clearAlarmFlags();

  bool readTime(Datetime* when);

  // Set the clock. `when->day_of_week` is ignored; it is derived from the date.
  bool setTime(const Datetime& when);

private:
  bool writeRegisters(std::uint8_t first, const std::uint8_t* values, std::size_t count);
  bool readRegisters(std::uint8_t first, std::uint8_t* values, std::size_t count);
  bool updateRegister(std::uint8_t address, std::uint8_t clear, std::uint8_t set);

  Options options;
};

// Seconds since 1970-01-01T00:00:00Z. `when` is interpreted as UTC, which is
// what this clock is kept in; `day_of_week` is ignored.
std::uint32_t unix_time(const DS3231::Datetime& when);
