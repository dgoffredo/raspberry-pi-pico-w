#pragma once

#include <picoro/gpio.h>

#include <hardware/i2c.h>

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <span>

// A latching awaitable for the DS3231's open-drain INT/SQW pin, which goes low
// when the alarm fires and stays low until the alarm flags are cleared over
// I2C. `await_ready()` reports the pin's level as well as the latch, so an
// alarm that was already asserted before anybody started waiting -- during a
// reflash, say -- is not lost to the edge-triggered interrupt.
class Alarm : public picoro::GPIOSubscriber {
public:
  struct Options {
    async_context_t* ctx;
    unsigned gpio_pin;
  };

  explicit Alarm(Options options);

  Result handle_events(std::span<const picoro::GPIOEvent> events) override;

  bool await_ready();
  void await_suspend(std::coroutine_handle<>);
  void await_resume();

private:
  unsigned gpio;
  bool pending;
  std::coroutine_handle<> continuation;
};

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
