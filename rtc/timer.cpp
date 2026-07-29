#include "picoline.h"

#include <pico/async_context_poll.h>
#include <pico/stdlib.h>
#include <pico/time.h>

#include <hardware/gpio.h>
#include <hardware/i2c.h>

#include <tusb.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace {

constexpr std::uint8_t device_address = 0x68;

constexpr uint sda_pin = 16;
constexpr uint scl_pin = 17;
constexpr uint alarm_pin = 15;

constexpr unsigned i2c_clock_hz = 400 * 1000;
constexpr uint i2c_timeout_us = 10 * 1000;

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

enum class AlarmMode { off, every_second, every_minute };

struct DateTime {
  int year;
  int month;
  int day;
  int day_of_week;
  int hour;
  int minute;
  int second;
};

bool write_registers(std::uint8_t first, const std::uint8_t *values,
                     std::size_t count) {
  std::uint8_t message[8];
  if (count + 1 > sizeof message) {
    return false;
  }
  message[0] = first;
  std::memcpy(message + 1, values, count);

  const int rc = i2c_write_timeout_us(i2c0, device_address, message, count + 1,
                                      false, i2c_timeout_us);
  return rc == static_cast<int>(count + 1);
}

bool read_registers(std::uint8_t first, std::uint8_t *values,
                    std::size_t count) {
  int rc = i2c_write_timeout_us(i2c0, device_address, &first, 1, true,
                                i2c_timeout_us);
  if (rc != 1) {
    return false;
  }

  rc = i2c_read_timeout_us(i2c0, device_address, values, count, false,
                           i2c_timeout_us);
  return rc == static_cast<int>(count);
}

bool update_register(std::uint8_t address, std::uint8_t clear,
                     std::uint8_t set) {
  std::uint8_t value;
  if (!read_registers(address, &value, 1)) {
    return false;
  }

  value = (value & ~clear) | set;
  return write_registers(address, &value, 1);
}

bool configure_alarm(AlarmMode mode) {
  const std::uint8_t masks[4] = {alarm_mask_bit, alarm_mask_bit, alarm_mask_bit,
                                 alarm_mask_bit};
  std::uint8_t control = control_intcn;

  if (mode == AlarmMode::every_second) {
    if (!write_registers(alarm1_seconds_register, masks, 4)) {
      return false;
    }
    control |= control_a1ie;
  } else if (mode == AlarmMode::every_minute) {
    if (!write_registers(alarm2_minutes_register, masks, 3)) {
      return false;
    }
    control |= control_a2ie;
  }

  if (!write_registers(control_register, &control, 1)) {
    return false;
  }

  return update_register(status_register, status_a1f | status_a2f, 0);
}

bool parse_alarm_mode(std::string_view setting, AlarmMode &mode) {
  if (setting == "off" || setting == "disable" || setting == "none") {
    mode = AlarmMode::off;
  } else if (setting == "every second") {
    mode = AlarmMode::every_second;
  } else if (setting == "every minute") {
    mode = AlarmMode::every_minute;
  } else {
    return false;
  }
  return true;
}

const char *describe_alarm_mode(AlarmMode mode) {
  switch (mode) {
  case AlarmMode::every_second:
    return "firing every second";
  case AlarmMode::every_minute:
    return "firing at the beginning of every minute";
  case AlarmMode::off:
    break;
  }
  return "disabled";
}

int from_bcd(std::uint8_t value) {
  return (value >> 4) * 10 + (value & 0x0f);
}

DateTime decode_time(const std::uint8_t (&raw)[7]) {
  DateTime when;
  when.second = from_bcd(raw[0] & 0x7f);
  when.minute = from_bcd(raw[1] & 0x7f);
  when.hour = from_bcd(raw[2] & 0x3f);
  when.day_of_week = raw[3] & 0x07;
  when.day = from_bcd(raw[4] & 0x3f);
  when.month = from_bcd(raw[5] & 0x1f);
  when.year = ((raw[5] & month_century) ? 1900 : 2000) + from_bcd(raw[6]);
  return when;
}

std::uint8_t to_bcd(int value) {
  return static_cast<std::uint8_t>(((value / 10) << 4) | (value % 10));
}

bool is_leap_year(int year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

int days_in_month(int year, int month) {
  static const int lengths[12] = {31, 28, 31, 30, 31, 30,
                                  31, 31, 30, 31, 30, 31};
  if (month == 2 && is_leap_year(year)) {
    return 29;
  }
  return lengths[month - 1];
}

int compute_day_of_week(int year, int month, int day) {
  static const int offsets[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  const int shifted = year - (month < 3 ? 1 : 0);
  const int sunday_based = (shifted + shifted / 4 - shifted / 100 +
                            shifted / 400 + offsets[month - 1] + day) %
                           7;
  return sunday_based + 1;
}

bool parse_number(std::string_view text, std::size_t offset, std::size_t width,
                  int &result) {
  int value = 0;
  for (std::size_t i = 0; i < width; ++i) {
    const char ch = text[offset + i];
    if (ch < '0' || ch > '9') {
      return false;
    }
    value = value * 10 + (ch - '0');
  }
  result = value;
  return true;
}

bool parse_datetime(std::string_view text, DateTime &when) {
  if (text.size() != 19 || text[4] != '-' || text[7] != '-' ||
      (text[10] != 'T' && text[10] != ' ') || text[13] != ':' ||
      text[16] != ':') {
    return false;
  }

  if (!parse_number(text, 0, 4, when.year) ||
      !parse_number(text, 5, 2, when.month) ||
      !parse_number(text, 8, 2, when.day) ||
      !parse_number(text, 11, 2, when.hour) ||
      !parse_number(text, 14, 2, when.minute) ||
      !parse_number(text, 17, 2, when.second)) {
    return false;
  }

  if (when.year < 1900 || when.year > 2099 || when.month < 1 ||
      when.month > 12 || when.day < 1 ||
      when.day > days_in_month(when.year, when.month) || when.hour > 23 ||
      when.minute > 59 || when.second > 59) {
    return false;
  }

  when.day_of_week = compute_day_of_week(when.year, when.month, when.day);
  return true;
}

bool set_time(const DateTime &when) {
  const bool nineteen_hundreds = when.year < 2000;
  const std::uint8_t month =
      to_bcd(when.month) | (nineteen_hundreds ? month_century : 0);

  const std::uint8_t values[7] = {
      to_bcd(when.second),
      to_bcd(when.minute),
      to_bcd(when.hour),
      static_cast<std::uint8_t>(when.day_of_week),
      to_bcd(when.day),
      month,
      to_bcd(when.year - (nineteen_hundreds ? 1900 : 2000))};

  if (!write_registers(seconds_register, values, sizeof values)) {
    return false;
  }

  return update_register(status_register, status_osf, 0);
}

async_context_t *main_context = nullptr;
async_when_pending_worker_t alarm_worker = {};

bool count_seconds = false;

void handle_command(std::string_view line);

picoline::Console console{"pico> ", handle_command};

void print_help() {
  std::printf(
      "help                          show this message\n"
      "start count                   print the time whenever the alarm fires\n"
      "stop count                    stop printing the time\n"
      "set datetime <when>           set the clock, e.g. 2026-07-29T02:12:37\n"
      "set alarm off|disable|none    disable the alarm\n"
      "set alarm every second        fire the alarm once per second\n"
      "set alarm every minute        fire the alarm at the start of every "
      "minute\n");
}

void handle_command(std::string_view line) {
  std::printf("command: \"%.*s\"\n", static_cast<int>(line.size()),
              line.data());
  constexpr std::string_view set_datetime = "set datetime ";
  constexpr std::string_view set_alarm = "set alarm ";

  if (line == "help" || line == "?") {
    print_help();
  } else if (line == "start count") {
    count_seconds = true;
  } else if (line == "stop count") {
    count_seconds = false;
  } else if (line.substr(0, set_datetime.size()) == set_datetime) {
    // note for future self:
    //
    //     $ setting() { date --iso=s | sed 's/[+-]..:..$//; s/^/set datetime /'; }
    //     $ cmd=$(setting); while true; do newcmd=$(setting); if [ "$newcmd" != "$cmd" ]; then echo "$newcmd"; break; fi; done >/dev/ttyACM0
    //
    DateTime when;
    if (!parse_datetime(line.substr(set_datetime.size()), when)) {
      std::printf("expected a datetime like 2026-07-29T02:12:37, "
                  "with a year from 1900 to 2099\n");
    } else if (!set_time(when)) {
      std::printf("unable to set the time\n");
    } else {
      std::printf("clock set\n");
    }
  } else if (line.substr(0, set_alarm.size()) == set_alarm) {
    AlarmMode mode;
    if (!parse_alarm_mode(line.substr(set_alarm.size()), mode)) {
      std::printf("expected \"off\", \"every second\" or \"every minute\"\n");
    } else if (!configure_alarm(mode)) {
      std::printf("unable to configure the alarm\n");
    } else {
      std::printf("alarm %s\n", describe_alarm_mode(mode));
    }
  } else {
    std::printf("unrecognized command; try \"help\"\n");
  }
}


void handle_alarm(async_context_t *context,
                  async_when_pending_worker_t *worker) {
  if (!update_register(status_register, status_a1f | status_a2f, 0)) {
    const auto guard = console.hide_prompt();
    std::printf("unable to acknowledge the alarm\n");
  }

  std::uint8_t raw[7];
  if (read_registers(seconds_register, raw, sizeof raw)) {
    if (count_seconds) {
      const DateTime now = decode_time(raw);
      const auto guard = console.hide_prompt();
      std::printf("%04d-%02d-%02d %02d:%02d:%02d (weekday %d)\n", now.year,
                  now.month, now.day, now.hour, now.minute, now.second,
                  now.day_of_week);
    }
  } else {
    const auto guard = console.hide_prompt();
    std::printf("unable to read the time\n");
  }

  if (!gpio_get(alarm_pin)) {
    async_context_set_work_pending(context, worker);
  }
}

void handle_alarm_irq(uint, std::uint32_t) {
  async_context_set_work_pending(main_context, &alarm_worker);
}

} // namespace

int main() {
  stdio_init_all();

  for (int i = 0; i < 4 && !tud_cdc_connected(); ++i) {
    sleep_ms(1000);
  }
  std::printf("Thanks for coming along.\n");

  i2c_init(i2c0, i2c_clock_hz);
  gpio_set_function(sda_pin, GPIO_FUNC_I2C);
  gpio_set_function(scl_pin, GPIO_FUNC_I2C);
  gpio_pull_up(sda_pin);
  gpio_pull_up(scl_pin);

  gpio_init(alarm_pin);
  gpio_set_dir(alarm_pin, GPIO_IN);
  gpio_pull_up(alarm_pin);

  async_context_poll_t context = {};
  if (!async_context_poll_init_with_defaults(&context)) {
    std::printf("unable to initialize the async context\n");
    return 1;
  }

  main_context = &context.core;
  alarm_worker.do_work = handle_alarm;

  if (!async_context_add_when_pending_worker(main_context, &alarm_worker)) {
    std::printf("unable to register the alarm worker\n");
    return 1;
  }

  if (!configure_alarm(AlarmMode::every_second)) {
    std::printf("unable to configure the alarm\n");
    return 1;
  }

  gpio_set_irq_enabled_with_callback(alarm_pin, GPIO_IRQ_EDGE_FALL, true,
                                     handle_alarm_irq);

  if (!console.begin(main_context)) {
    std::printf("unable to start the console\n");
    return 1;
  }

  if (!gpio_get(alarm_pin)) {
    async_context_set_work_pending(main_context, &alarm_worker);
  }

  for (;;) {
    async_context_poll(main_context);
    async_context_wait_for_work_ms(main_context, 1000);
  }
}
