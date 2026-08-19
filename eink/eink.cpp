#include <banner.h>
#include <button.h>
#include <display.h>
#include <ds3231.h>
#include <font_select.h>
#include <peripherals.h>
#include <picoline.h>
#include <settings.h>
#include <timezone.h>

#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>
#include <adafruit/panels/ThinkInk_420_Grayscale4_MFGN.h>

#include <picoro/coroutine.h>
#include <picoro/drivers/sensirion/scd4x.h>
// #include <picoro/drivers/sensirion/sht3x.h>
#include <picoro/drivers/sensirion/sht4x.h>
#include <picoro/event_loop.h>
#include <picoro/gpio.h>
#include <picoro/sleep.h>

#include <hardware/adc.h>
#include <hardware/i2c.h>

#include <pico/async_context_poll.h>
#include <pico/bootrom.h>
// #include <pico/cyw43_arch.h>
#include <pico/status_led.h>
#include <pico/stdlib.h>
#include <pico/time.h>

#include <tusb.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <spanstream>
#include <string_view>

namespace {

void gather_settings(const Timezone& timezone, const Display& display, Settings* settings) {
  std::memset(settings, 0, sizeof *settings);
  settings->temperature_unit =
      display.temperature.unit == Display::Temperature::Unit::Celsius ? 'C' : 'F';
  settings->upside_down = display.upside_down;
  std::snprintf(settings->font, sizeof settings->font, "%s",
                (display.font ? display.font : fonts)->name);
  std::snprintf(settings->time_zone, sizeof settings->time_zone, "%s", timezone.zoneName());
}

void apply_settings(const Settings& settings, Timezone& timezone, Display& display) {
  if (settings.temperature_unit == 'C') {
    display.temperature.unit = Display::Temperature::Unit::Celsius;
  } else if (settings.temperature_unit == 'F') {
    display.temperature.unit = Display::Temperature::Unit::Fahrenheit;
  }

  display.upside_down = settings.upside_down;

  if (settings.font[0]) {
    for (const FontInfo& font : fonts) {
      if (std::strcmp(font.name, settings.font) == 0) {
        display.font = &font;
        break;
      }
    }
  }

  if (settings.time_zone[0]) {
    timezone.setZone(settings.time_zone);
  }
}

}  // namespace

enum class PowerSource { usb, battery };

PowerSource currentPowerSource() {
  // one-time initialization of the pin, then just return whether the pin is high or low
  const static unsigned vbus_sense_gpio = []() {
    const unsigned gpio = peripherals.vbus_sense_gpio;
    gpio_set_function(gpio, GPIO_FUNC_SIO);
    gpio_set_dir(gpio, GPIO_IN);
    gpio_set_pulls(gpio, false, false); // pulled neither up nor down
    return gpio;
  }();

  return gpio_get(vbus_sense_gpio) ? PowerSource::usb : PowerSource::battery;
}

void save_settings(picoline::Console& console, SettingsStore& store, const Timezone& timezone,
                   const Display& display) {
  Settings settings;
  gather_settings(timezone, display, &settings);
  console.printf("Saving settings...\n");
  if (!store.save(settings)) {
    console.printf("settings: unable to save\n");
  } else {
    console.printf("Settings saved.\n");
  }
}

picoro::Coroutine<void> font_demo(async_context_t* ctx, Display& display) {
  const std::size_t start = display.font ? std::size_t(display.font - fonts) : 0;
  auto i = start;
  do {
    display.font = fonts + i;
    display.setCustomMessage(font_name_message);
    display.notifyOfUpdate();
    co_await picoro::sleep_for(ctx, std::chrono::seconds(3));
    i = (i + 1) % std::size(fonts);
  } while (i != start);

  display.font = fonts + start;
  display.clearCustomMessage();
  display.notifyOfUpdate();
}

// How long to give the display server to finish before rebooting regardless.
// A full refresh takes a few seconds; this is comfortably longer.
constexpr auto bootsel_deadline = std::chrono::seconds(10);

// Say goodbye and reboot into the bootloader's USB mass storage mode. Never
// returns.
picoro::Coroutine<void> reboot_to_bootsel(async_context_t* ctx, picoline::Console& console,
                                          const char* reason) {
  console.printf("%s; entering BOOTSEL\n", reason);

  // Let the message reach the host before USB goes away.
  stdio_flush();
  co_await picoro::sleep_for(ctx, std::chrono::milliseconds(100));

  // A zero activity-LED mask keeps us off the RP2350 A2 errata workaround, and
  // the board's LED is on the CYW43 anyway, not on a GPIO.
  reset_usb_boot(0, 0);
}

// Wait for the display server to finish whatever it is doing, then reboot.
// Every panel operation ends by putting the panel into deep sleep, so once the
// server is idle the panel is already asleep -- there is nothing for us to send
// it, and no way to send it anything anyway without racing the server for the
// SPI bus.
picoro::Coroutine<void> enter_bootsel(async_context_t* ctx, picoline::Console& console,
                                      Display& display) {
  co_await display.waitForPanelIdle();
  co_await reboot_to_bootsel(ctx, console, "display is idle");
}

// Backstop for `enter_bootsel`. `SSD1680::busy_wait()` waits on a BUSY falling
// edge with no timeout, so a panel that never releases BUSY leaves the display
// server -- and anything waiting for it to go idle -- stuck forever. That is
// exactly when BOOTSEL is most wanted, so reboot on a deadline no matter what.
//
// The two coroutines need no coordination: `reset_usb_boot` never returns, so
// whichever arrives first simply ends the program, and the loser is a suspended
// frame nobody will resume.
picoro::Coroutine<void> bootsel_watchdog(async_context_t* ctx, picoline::Console& console) {
  co_await picoro::sleep_for(ctx, bootsel_deadline);
  co_await reboot_to_bootsel(ctx, console, "display never went idle");
}

picoro::Coroutine<void> monitor_font_button(async_context_t* ctx, picoline::Console& console,
                                            SettingsStore& store, Timezone& timezone,
                                            Display& display) {
  Button button({.ctx = ctx, .gpio_pin = peripherals.font_button_gpio});
  for (;;) {
    co_await button;
    const std::size_t current = display.font ? std::size_t(display.font - fonts) : 0;
    display.font = fonts + (current + 1) % std::size(fonts);
    console.printf("font: %s (%d bytes)\n", display.font->name, int(display.font->ttf.size()));

    display.setCustomMessage(font_name_message);
    display.notifyOfUpdate();
    commit_font(ctx, console, store, timezone, display, display.customMessageID()).detach();
  }
}

picoro::Coroutine<void> monitor_temperature_unit_button(async_context_t* ctx,
                                                        picoline::Console& console,
                                                        SettingsStore& store, Timezone& timezone,
                                                        Display& display) {
  Button button({.ctx = ctx, .gpio_pin = peripherals.temperature_unit_button_gpio});
  for (;;) {
    co_await button;
    console.printf("You pressed the button.\n");
    if (display.temperature.unit == Display::Temperature::Unit::Celsius) {
      display.temperature.unit = Display::Temperature::Unit::Fahrenheit;
    } else {
      display.temperature.unit = Display::Temperature::Unit::Celsius;
    }
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  }
}

namespace {

Display::Time to_12_hour(const DS3231::Datetime& when) {
  Display::Time result;
  result.minute = std::uint8_t(when.minute);
  result.meridiem = when.hour < 12 ? Display::Time::Meridiem::AM : Display::Time::Meridiem::PM;
  const int hour12 = when.hour % 12;
  result.hour12 = std::uint8_t(hour12 == 0 ? 12 : hour12);
  return result;
}

bool is_leap_year(int year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

int days_in_month(int year, int month) {
  constexpr int lengths[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month == 2 && is_leap_year(year)) {
    return 29;
  }
  return lengths[month - 1];
}

bool parse_number(std::string_view text, std::size_t offset, std::size_t width, int* result) {
  int value = 0;
  for (std::size_t i = 0; i < width; ++i) {
    const char ch = text[offset + i];
    if (ch < '0' || ch > '9') {
      return false;
    }
    value = value * 10 + (ch - '0');
  }
  *result = value;
  return true;
}

bool parse_datetime(std::string_view text, DS3231::Datetime* when) {
  if (text.size() != 19 || text[4] != '-' || text[7] != '-' ||
      (text[10] != 'T' && text[10] != ' ') || text[13] != ':' || text[16] != ':') {
    return false;
  }

  if (!parse_number(text, 0, 4, &when->year) || !parse_number(text, 5, 2, &when->month) ||
      !parse_number(text, 8, 2, &when->day) || !parse_number(text, 11, 2, &when->hour) ||
      !parse_number(text, 14, 2, &when->minute) || !parse_number(text, 17, 2, &when->second)) {
    return false;
  }

  return when->year >= 1900 && when->year <= 2099 && when->month >= 1 && when->month <= 12 &&
         when->day >= 1 && when->day <= days_in_month(when->year, when->month) &&
         when->hour <= 23 && when->minute <= 59 && when->second <= 59;
}

void print_help(picoline::Console& console) {
  console.printf(
    "help                   show this message\n"
    "show settings          show the settings and where they are stored\n"
    "show timezone          show the configured time zone\n"
    "set datetime <when>    set the clock in UTC, e.g. 2026-07-29T02:12:37\n"
    "set timezone <name>    set the time zone, e.g. America/New_York\n"
    "clear settings         erase the settings sector\n"
    "font demo              render each font's name in that font on the eink display\n"
    "show font\n"
    "show fonts             list the supported fonts by number\n"
    "set font <number>      set the current font by number\n"
    "show rotation\n"
    "set rotation <0|180>   turn the picture 180 degrees to read the box upside down\n"
    "display banner         show \"Plug me in!\" alone on the screen\n"
    "display blank          blank the screen to white\n"
    "display default        resume showing the sensor and clock readout\n"
    "bootsel\n"
    "bootselect             reboot into BOOTSEL mode for flashing\n");
}

void print_settings(picoline::Console& console, SettingsStore& store, Timezone& timezone,
                    Display& display) {
  Settings settings;
  gather_settings(timezone, display, &settings);
  console.printf("font          %s\n", settings.font);
  console.printf("time zone     %s\n", settings.time_zone);
  console.printf("unit          %c\n", settings.temperature_unit);
  console.printf("rotation      %d\n", settings.upside_down ? 180 : 0);
  if (store.slot() < 0) {
    console.printf("stored in     nothing stored yet\n");
  } else {
    console.printf("stored in     slot %d\n", store.slot());
  }
}

void show_local_time(Timezone& timezone, Display& display, const DS3231::Datetime& utc) {
  DS3231::Datetime local;
  if (timezone.localize(utc, &local)) {
    display.time = to_12_hour(local);
    display.notifyOfUpdate();
  }
}

void print_timezone(picoline::Console& console, DS3231& clock, Timezone& timezone) {
  DS3231::Datetime utc;
  Timezone::Offset offset;
  if (!clock.readTime(&utc) || !timezone.offsetAt(utc, &offset)) {
    console.printf("%s\n", timezone.zoneName());
    return;
  }

  const int minutes = offset.seconds / 60;
  console.printf("%s (%s, UTC%+03d:%02d)\n", timezone.zoneName(), offset.abbreviation,
                 minutes / 60, std::abs(minutes % 60));
}

void handle_command(async_context_t* ctx, picoline::Console& console, DS3231& clock, SettingsStore& store,
                    Timezone& timezone, Display& display, std::string_view line) {
  constexpr std::string_view set_datetime = "set datetime ";
  constexpr std::string_view set_timezone = "set timezone ";
  constexpr std::string_view set_font = "set font ";
  constexpr std::string_view set_rotation = "set rotation ";

  if (line == "help" || line == "?") {
    print_help(console);
  } else if (line == "show settings") {
    print_settings(console, store, timezone, display);
  } else if (line == "clear settings") {
    console.printf(store.clear() ? "settings erased\n" : "unable to erase the settings\n");
  } else if (line == "show timezone") {
    print_timezone(console, clock, timezone);
  } else if (line.starts_with(set_datetime)) {
    DS3231::Datetime when = {};
    if (!parse_datetime(line.substr(set_datetime.size()), &when)) {
      console.printf("expected a datetime like 2026-07-29T02:12:37, "
                     "with a year from 1900 to 2099\n");
    } else if (!clock.setTime(when)) {
      console.printf("unable to set the time\n");
    } else {
      console.printf("clock set\n");
      show_local_time(timezone, display, when);
    }
  } else if (line.starts_with(set_timezone)) {
    if (!timezone.setZone(line.substr(set_timezone.size()))) {
      console.printf("unrecognized time zone; expected an IANA name "
                     "like America/New_York\n");
    } else {
      print_timezone(console, clock, timezone);
      DS3231::Datetime utc;
      if (clock.readTime(&utc)) {
        show_local_time(timezone, display, utc);
      }
      save_settings(console, store, timezone, display);
    }
  } else if (line == "show counts") {
    double upper_bound = 1.0;
    for (unsigned bucket = 0; bucket < std::size(picoro::counts); ++bucket, upper_bound *= 2.5) {
      console.printf("%f %lld\n", upper_bound, picoro::counts[bucket]);
    }
  } else if (line == "display banner") {
    display.setCustomMessage(banner_message);
    display.notifyOfUpdate();
  } else if (line == "display blank") {
    display.setCustomMessage(blank_message);
    display.notifyOfUpdate();
  } else if (line == "display default") {
    display.clearCustomMessage();
    display.notifyOfUpdate();
  } else if (line == "bootsel" || line == "bootselect") {
    enter_bootsel(ctx, console, display).detach();
    bootsel_watchdog(ctx, console).detach();
  } else if (line == "font demo") {
    font_demo(ctx, display).detach();
  } else if (line == "show font" || line == "show fonts") {
    for (std::size_t i = 0; i < std::size(fonts); ++i) {
      console.printf("%d %s %s\n", int(i), (fonts + i == display.font ? "(current)" : "         "), fonts[i].name);
    }
  } else if (line.starts_with(set_font)) {
    const auto suffix = line.substr(set_font.size());
    std::ispanstream stream(suffix);
    std::size_t i;
    stream >> i;
    if (!stream) {
      console.printf("Invalid font number: %.*s\n", int(suffix.size()), suffix.data());
      return;
    }
    if (i >= std::size(fonts)) {
      console.printf("Font number (%d) out of range. See \"show fonts\".\n", int(i));
      return;
    }
    display.font = fonts + i;
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  } else if (line == "show rotation") {
    console.printf("%d\n", display.upside_down ? 180 : 0);
  } else if (line.starts_with(set_rotation)) {
    const auto suffix = line.substr(set_rotation.size());
    if (suffix == "0") {
      display.upside_down = false;
    } else if (suffix == "180") {
      display.upside_down = true;
    } else {
      // 90 and 270 would swap the panel's width and height, which the readout
      // layout is not written for.
      console.printf("expected a rotation of 0 or 180 degrees\n");
      return;
    }
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  } else {
    console.printf("unrecognized command; try \"help\"\n");
  }
}

void init_i2c_bus(const Peripherals::I2CBus& bus) {
  i2c_init(I2C_INSTANCE(bus.i2c_index), bus.baud_rate_hz);
  gpio_set_function(bus.sda_gpio, GPIO_FUNC_I2C);
  gpio_set_function(bus.scl_gpio, GPIO_FUNC_I2C);
  gpio_pull_up(bus.sda_gpio);
  gpio_pull_up(bus.scl_gpio);
}

}  // namespace

picoro::Coroutine<void> monitor_clock(async_context_t* ctx, picoline::Console& console,
                                      DS3231& clock, Timezone& timezone, Display& display) {
  // Do this before subscribing to the pin, so that a stale alarm flag isn't
  // holding INT/SQW low when the edge interrupt is armed.
  if (!clock.configurePerMinuteAlarm()) {
    console.printf("ds3231: cannot configure the per-minute alarm\n");
  }

  Alarm alarm({.ctx = ctx, .gpio_pin = peripherals.ds3231_alarm_gpio});

  for (;;) {
    DS3231::Datetime now;
    if (!clock.readTime(&now)) {
      console.printf("ds3231: cannot read the time\n");
    } else {
      console.printf("ds3231: %04d-%02d-%02d %02d:%02d:%02d UTC\n", now.year, now.month, now.day,
                  now.hour, now.minute, now.second);
      show_local_time(timezone, display, now);
    }

    co_await alarm;

    if (!clock.clearAlarmFlags()) {
      console.printf("ds3231: cannot acknowledge the alarm\n");
    }
  }
}

namespace {

// The wake cadence, and with it the SCD41's measurement mode. The two are
// chosen together because the sensor's own intervals happen to match: normal
// periodic measurement produces a reading every 5 s, low power every 30 s, so
// each cadence is exactly fast enough to have something new to show.
constexpr int usb_period_seconds = 5;
constexpr int battery_period_seconds = 30;

// The DS3231 has no "every N seconds" alarm -- the finest repeating one it has
// matches the seconds register, so it fires once per minute. The sub-minute
// cadence comes from moving the target on every wake, which is uniform and
// drift-free exactly when the period divides 60.
static_assert(60 % usb_period_seconds == 0);
static_assert(60 % battery_period_seconds == 0);

int alarmPeriodSeconds(PowerSource source) {
  return source == PowerSource::usb ? usb_period_seconds : battery_period_seconds;
}

// The next second-of-the-minute to wake at, given that it is now `second`.
//
// The result is always a multiple of `period`, so that if it divides 60 we're guaranteed to wake up
// at least when the minute changes.
//
// In practice `period` is either 5 or 30.
int nextAlarmSecond(int second, int period) {
  return ((second / period + 1) * period) % 60;
}

// Begin measuring in whichever mode suits `source`. Returns false having
// already complained to the console.
picoro::Coroutine<bool> startMeasuring(picoline::Console& console,
                                       const picoro::sensirion::SCD4x& scd41,
                                       PowerSource source) {
  int rc;
  if (source == PowerSource::usb) {
    rc = co_await scd41.start_periodic_measurement();
  } else {
    rc = co_await scd41.start_low_power_periodic_measurement();
  }

  if (rc) {
    console.printf("scd41: cannot start %s measurement: error %d\n",
                   source == PowerSource::usb ? "periodic" : "low power periodic", rc);
    co_return false;
  }
  co_return true;
}

}  // namespace

picoro::Coroutine<void> monitor_sensors_and_clock(async_context_t* ctx, picoline::Console& console,
                                                  DS3231& clock, Timezone& timezone,
                                                  Display& display) {
  picoro::sensirion::SCD4x scd41{ctx};
  scd41.device.instance = I2C_INSTANCE(peripherals.sht45_ds3231_scd41_bus.i2c_index);

  picoro::sensirion::SHT4x sht45{ctx};
  sht45.device.instance = I2C_INSTANCE(peripherals.sht45_ds3231_scd41_bus.i2c_index);

  {
    std::uint32_t serial;
    if (const int rc = co_await sht45.read_serial_number(&serial)) {
      console.printf("sht45: cannot read serial number: error %d\n", rc);
    } else {
      console.printf("sht45: serial number 0x%x\n", int(serial));
    }
  }

  // The SCD4x datasheet asks for 1000 ms after power-up before any command.
  co_await picoro::sleep_for(ctx, std::chrono::milliseconds(1100));

  // A reflash doesn't power-cycle the SCD41, so it may still be measuring from
  // the previous run. While it is, it rejects everything but a handful of
  // commands, so stop first. An error here just means it wasn't measuring.
  co_await scd41.stop_periodic_measurement();

  {
    co_await picoro::sleep_for(ctx, std::chrono::milliseconds(10)); // maybe it helps
    std::uint16_t serial0 = 0, serial1 = 0, serial2 = 0;
    if (const int rc = co_await scd41.get_serial_number(&serial0, &serial1, &serial2)) {
      console.printf("scd41: cannot read serial number: error %d\n", rc);
    } else {
      console.printf("scd41: serial number %04x%04x%04x\n", serial0, serial1, serial2);
    }
  }

  PowerSource source = currentPowerSource();
  co_await startMeasuring(console, scd41, source);

  // Arm the alarm before subscribing to the pin, so that a stale alarm flag
  // isn't holding INT/SQW low when the edge interrupt is armed.
  {
    DS3231::Datetime now;
    const int second = clock.readTime(&now) ? now.second : 0;
    if (!clock.configureSecondsAlarm(nextAlarmSecond(second, alarmPeriodSeconds(source)))) {
      console.printf("ds3231: cannot configure the alarm\n");
    }
  }

  Alarm alarm({.ctx = ctx, .gpio_pin = peripherals.ds3231_alarm_gpio});

  for (;;) {
    colored_status_led_set_on_with_color(
        PICO_COLORED_STATUS_LED_COLOR_FROM_RGB(0x01, 0x00, 0x01));
    DS3231::Datetime now;
    if (!clock.readTime(&now)) {
      console.printf("ds3231: cannot read the time\n");
    } else {
      console.printf("ds3231: %04d-%02d-%02d %02d:%02d:%02d UTC\n", now.year, now.month, now.day,
                     now.hour, now.minute, now.second);
      show_local_time(timezone, display, now);
    }

    bool updated = false;

    bool ready = false;
    if (const int rc = co_await scd41.get_data_ready_flag(&ready)) {
      console.printf("scd41: cannot query data-ready: error %d\n", rc);
    } else if (ready) {
      std::uint16_t co2_ppm = 0;
      std::int32_t temperature_m_deg_c = 0;
      std::int32_t humidity_m_percent = 0;
      if (const int rc = co_await scd41.read_measurement(&co2_ppm, &temperature_m_deg_c,
                                                         &humidity_m_percent)) {
        console.printf("scd41: cannot read measurement: error %d\n", rc);
      } else {
        console.printf("scd41: %hu ppm CO2, %.1f C, %.1f%% RH\n", co2_ppm,
                       temperature_m_deg_c / 1000.0, humidity_m_percent / 1000.0);
        display.co2_ppm = co2_ppm;
        updated = true;
      }
    }

    float celsius = 0;
    float humidity_percent = 0;
    if (const int rc = co_await sht45.measure(&celsius, &humidity_percent)) {
      console.printf("sht45: cannot read measurement: error %d\n", rc);
    } else {
      console.printf("sht45: %.1f C, %.1f%% RH\n", celsius, humidity_percent);
      display.temperature.celsius = celsius;
      display.humidity_percent = std::uint8_t(std::lround(humidity_percent));
      updated = true;
    }

    if (updated) {
      display.notifyOfUpdate();
    }

    if (const PowerSource latest = currentPowerSource(); latest != source) {
      source = latest;
      console.printf("power: now on %s\n", source == PowerSource::usb ? "USB" : "battery");
      // stop_periodic_measurement() already waits out the sensor's 500 ms
      // command time, so the start below is safe to issue immediately.
      co_await scd41.stop_periodic_measurement();
      co_await startMeasuring(console, scd41, source);
    }

    // Read the time again rather than reusing `now`: everything above takes
    // time -- the SCD41's stop/start alone is over half a second -- and the
    // target has to be computed from the moment the write happens, or it can be
    // armed for a second that has already gone by.
    DS3231::Datetime armed_at;
    if (!clock.readTime(&armed_at)) {
      console.printf("ds3231: cannot read the time\n");
    } else if (!clock.setAlarmSecond(
                   nextAlarmSecond(armed_at.second, alarmPeriodSeconds(source)))) {
      console.printf("ds3231: cannot set the alarm\n");
    }

    // Release INT/SQW only once the new target is in place, so that clearing
    // the flag cannot immediately re-trigger on the second we just served.
    if (!clock.clearAlarmFlags()) {
      console.printf("ds3231: cannot acknowledge the alarm\n");
    }

    colored_status_led_set_state(false);
    co_await alarm;
  }
}

picoro::Coroutine<void> monitor_sensors(async_context_t* ctx, picoline::Console& console, Display& display) {
  picoro::sensirion::SCD4x scd41{ctx};
  scd41.device.instance = I2C_INSTANCE(peripherals.sht45_ds3231_scd41_bus.i2c_index);

  picoro::sensirion::SHT4x sht45{ctx};
  sht45.device.instance = I2C_INSTANCE(peripherals.sht45_ds3231_scd41_bus.i2c_index);

  {
    std::uint32_t serial;
    if (const int rc = co_await sht45.read_serial_number(&serial)) {
      console.printf("sht45: cannot read serial number: error %d\n", rc);
    } else {
      console.printf("sht45: serial number 0x%x\n", int(serial));
    }
  }

  // The SCD4x datasheet asks for 1000 ms after power-up before any command.
  co_await picoro::sleep_for(ctx, std::chrono::milliseconds(1100));

  // A reflash doesn't power-cycle the SCD41, so it may still be measuring from
  // the previous run. While it is, it rejects everything but a handful of
  // commands, so stop first. An error here just means it wasn't measuring.
  co_await scd41.stop_periodic_measurement();

  {
    co_await picoro::sleep_for(ctx, std::chrono::milliseconds(10)); // maybe it helps
    std::uint16_t serial0 = 0, serial1 = 0, serial2 = 0;
    if (const int rc = co_await scd41.get_serial_number(&serial0, &serial1, &serial2)) {
      console.printf("scd41: cannot read serial number: error %d\n", rc);
    } else {
      console.printf("scd41: serial number %04x%04x%04x\n", serial0, serial1, serial2);
    }
  }

  if (const int rc = co_await scd41.start_periodic_measurement()) {
    console.printf("scd41: cannot start periodic measurement: error %d\n", rc);
    co_return;
  }

  for (;;) {
    co_await picoro::sleep_for(ctx, std::chrono::seconds(5));

    bool updated = false;

    bool ready = false;
    if (const int rc = co_await scd41.get_data_ready_flag(&ready)) {
      console.printf("scd41: cannot query data-ready: error %d\n", rc);
    } else if (ready) {
      std::uint16_t co2_ppm = 0;
      std::int32_t temperature_m_deg_c = 0;
      std::int32_t humidity_m_percent = 0;
      if (const int rc = co_await scd41.read_measurement(&co2_ppm, &temperature_m_deg_c,
                                                          &humidity_m_percent)) {
        console.printf("scd41: cannot read measurement: error %d\n", rc);
      } else {
        console.printf("scd41: %hu ppm CO2, %.1f C, %.1f%% RH\n", co2_ppm,
                    temperature_m_deg_c / 1000.0, humidity_m_percent / 1000.0);
        display.co2_ppm = co2_ppm;
        updated = true;
      }
    }

    float celsius = 0;
    float humidity_percent = 0;
    if (const int rc = co_await sht45.measure(&celsius, &humidity_percent)) {
      console.printf("sht45: cannot read measurement: error %d\n", rc);
    } else {
      console.printf("sht45: %.1f C, %.1f%% RH\n", celsius, humidity_percent);
      display.temperature.celsius = celsius;
      display.humidity_percent = std::uint8_t(std::lround(humidity_percent));
      updated = true;
    }

    if (updated) {
      display.notifyOfUpdate();
    }
  }
}

picoro::Coroutine<void> monitor_power(async_context_t* ctx, picoline::Console& console) {
  const unsigned red_led_pin = 13;
  gpio_set_function(red_led_pin, GPIO_FUNC_SIO);
  gpio_set_dir(red_led_pin, GPIO_OUT);
  gpio_put(red_led_pin, 1);   // LED on

  const unsigned bat_sense_gpio = peripherals.vbat_sense_gpio;
  adc_init();
  adc_gpio_init(bat_sense_gpio);
  adc_select_input(2);

  for (;; co_await picoro::sleep_for(ctx, std::chrono::seconds(2))) {
    if (currentPowerSource() == PowerSource::usb) {
      console.printf("USB is connected\n");
      // colored_status_led_set_state(false);
      gpio_put(red_led_pin, 1);
    } else {
      console.printf("USB is disconnected\n");
      // colored_status_led_set_on_with_color(
      //     PICO_COLORED_STATUS_LED_COLOR_FROM_RGB(0x01, 0x00, 0x01));
      gpio_put(red_led_pin, 0);
    }

    // 12-bit conversion, assume max value == ADC_VREF == 3.3 V
    const float conversion_factor = 3.3f / (1 << 12);
    const uint16_t result = adc_read();
    console.printf("Raw value: 0x%03x, voltage: %f V, compensating for divider: %f V\n", result, result * conversion_factor, result * conversion_factor * 2);
  }
}

int main() {
  stdio_init_all();

  // We were running out of stack space on the RP2040 (RP2350 has more room).
  // Rather than getting a larger stack, just make these `static`.
  // It makes no difference to anybody outside of `main()`.
  static async_context_poll_t context = {};
  static async_context_t *const ctx = &context.core;
  static Display display;
  static DS3231 realtime_clock({.instance = I2C_INSTANCE(peripherals.sht45_ds3231_scd41_bus.i2c_index)});
  static Timezone timezone;
  static SettingsStore store;
  static picoline::Console console(
    {.prompt = "eink> ",
     .on_command = [](picoline::Console& console, std::string_view line) {
       handle_command(ctx, console, realtime_clock, store, timezone, display, line);
     }});
  // static adafruit::ThinkInk_266_Grayscale4_MFGN eink{ctx, peripherals.display};
  static adafruit::ThinkInk_420_Grayscale4_MFGN eink{ctx, peripherals.display};

  init_i2c_bus(peripherals.sht45_ds3231_scd41_bus);

  // Claims a PIO state machine for the NeoPixel and powers it up. `display.cpp`
  // flashes it while the panel is being driven.
  if (!status_led_init()) {
      std::printf("Failed to initialize the status LEDs\n");
  }

  if (!async_context_poll_init_with_defaults(&context)) {
      std::printf("Failed to initialize async_context_poll_t\n");
      return 1;
  }

  {
    Settings settings;
    if (store.load(&settings)) {
      apply_settings(settings, timezone, display);
    }
  }

  // bool success = status_led_init();
  // console.printf("status_led_init result: %d\n", int(success));

  // Wait for the host to attach to the USB terminal (i.e. ttyACM0).
  // Give up after 4 seconds.
  for (int i = 0; i < 4 && !tud_cdc_connected(); ++i) {
    // status_led_set_state(true);
    sleep_ms(500);
    // status_led_set_state(false);
    sleep_ms(500);
  }
  if (tud_cdc_connected()) {
    console.printf("Thanks for coming along.\n");
  }

  if (!console.begin(ctx)) {
      console.printf("failed to start the console\n");
      return 3;
  }

  // Do some WiFi chip setup here, just so that we can use the LED.
  /* TODO
  cyw43_arch_set_async_context(ctx);
  // 🇺🇸 🦅
  if (cyw43_arch_init_with_country(CYW43_COUNTRY_USA)) {
      console.printf("failed to initialize WiFi\n");
      return 2;
  }
  */

  picoro::run_event_loop(ctx,
    display_server(console, eink, display),
    // monitor_clock(ctx, console, realtime_clock, timezone, display),
    // monitor_sensors(ctx, console, display),
    monitor_sensors_and_clock(ctx, console, realtime_clock, timezone, display),
    monitor_temperature_unit_button(ctx, console, store, timezone, display),
    monitor_power(ctx, console),
    monitor_font_button(ctx, console, store, timezone, display));
}
