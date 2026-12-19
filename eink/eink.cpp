#include <banner.h>
#include <button.h>
#include <display.h>
#include <ds3231.h>
#include <font_select.h>
#include <hybrid_test.h>
#include <peripherals.h>
#include <picoline.h>
#include <readout.h>
#include <settings.h>
#include <timezone.h>

#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <picoro/coroutine.h>
#include <picoro/drivers/sensirion/scd4x.h>
#include <picoro/drivers/sensirion/sht3x.h>
#include <picoro/event_loop.h>
#include <picoro/gpio.h>
#include <picoro/sleep.h>

#include <hardware/i2c.h>

#include <pico/async_context_poll.h>
#include <pico/bootrom.h>
// #include <pico/status_led.h>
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

// Whether the periodic sensor and clock lines go to the console.
//
// Only the routine ones. Errors and one-off announcements are not gated,
// because a console that has gone quiet on request should still say when
// something breaks.
//
// Not a setting -- it is not persisted. Its whole purpose is to hush the
// console while you are typing into it, and a box that came back from a reset
// silently would be worse than a noisy one.
bool sensor_log_enabled = true;

namespace {

void gather_settings(const Timezone& timezone, const Display& display, Settings* settings) {
  std::memset(settings, 0, sizeof *settings);
  settings->temperature_unit =
      display.temperature.unit == Display::Temperature::Unit::Celsius ? 'C' : 'F';
  settings->upside_down = display.upside_down;
  settings->emphasis = char('0' + int(display.emphasis));
  settings->layout = char('0' + int(display.layout));
  settings->mono_chrome = display.mono_chrome;
  settings->twenty_four_hour = display.time.format == Display::Time::Format::TwentyFourHour;
  std::snprintf(settings->font, sizeof settings->font, "%s", display.theme->name);
  std::snprintf(settings->time_zone, sizeof settings->time_zone, "%s", timezone.zoneName());
}

void apply_settings(const Settings& settings, Timezone& timezone, Display& display) {
  if (settings.temperature_unit == 'C') {
    display.temperature.unit = Display::Temperature::Unit::Celsius;
  } else if (settings.temperature_unit == 'F') {
    display.temperature.unit = Display::Temperature::Unit::Fahrenheit;
  }

  display.upside_down = settings.upside_down;
  display.mono_chrome = settings.mono_chrome;
  display.time.format = settings.twenty_four_hour ? Display::Time::Format::TwentyFourHour
                                                  : Display::Time::Format::TwelveHour;

  if (const int i = settings.emphasis - '0'; i >= 0 && i < int(kEmphasisCount)) {
    display.emphasis = Emphasis(i);
  }
  if (const int i = settings.layout - '0'; i >= 0 && i < int(kLayoutCount)) {
    display.layout = Layout(i);
  }

  if (settings.font[0]) {
    for (const Theme& theme : themes) {
      if (std::strcmp(theme.name, settings.font) == 0) {
        display.theme = &theme;
        break;
      }
    }
  }

  if (settings.time_zone[0]) {
    timezone.setZone(settings.time_zone);
  }
}

}  // namespace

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
  const std::size_t start = std::size_t(display.theme - themes);
  auto i = start;
  do {
    display.theme = themes + i;
    display.setCustomMessage(font_name_message);
    display.notifyOfUpdate();
    co_await picoro::sleep_for(ctx, std::chrono::seconds(3));
    i = (i + 1) % kThemeCount;
  } while (i != start);

  display.theme = themes + start;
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
    display.theme = themes + (std::size_t(display.theme - themes) + 1) % kThemeCount;
    console.printf("font: %s\n", display.theme->name);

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
    "show layout\n"
    "set layout <header|lines>  one big value, or three equal lines\n"
    "show chrome\n"
    "set chrome <mono|gray>  black and white with a quicker full refresh, or smoother\n"
    "                       text in the header\n"
    "show refresh time      how long the panel took for its last full refresh\n"
    "show gray flashes\n"
    "set gray flashes <1|2>  flashes in a grayscale full refresh; one is quicker, but\n"
    "                       may leave ghosts\n"
    "show emphasis\n"
    "set emphasis <co2|temperature|humidity|time>  which value is the big one\n"
    "cycle emphasis\n"
    "set unit <C|F>         same as pressing the temperature unit button\n"
    "show clock\n"
    "set clock <12|24>      12-hour or 24-hour time\n"
    "show hero inset\n"
    "set hero inset <n>     shrink the big value by n pixels at the top and at the bottom,\n"
    "                       0 to 20; a trial, and so not saved\n"
    "show sensor log\n"
    "set sensor log <on|off>  the routine per-reading lines; errors always print\n"
    "show rotation\n"
    "set rotation <0|180>   turn the picture 180 degrees to read the box upside down\n"
    "show partials\n"
    "set partials <n>       partial updates before a full refresh, 0 to 999\n"
    "show partial settle\n"
    "set partial settle <n>  frames spent crisping up text after a partial update, 0 to 30\n"
    "test hybrid [n]        n partial updates (default 100) over a grayscale picture\n"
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
  console.printf("clock         %s\n", settings.twenty_four_hour ? "24" : "12");
  console.printf("layout        %s\n", layout_name(display.layout));
  console.printf("chrome        %s\n", display.mono_chrome ? "mono" : "gray");
  console.printf("emphasis      %s\n", emphasis_name(display.emphasis));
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
    display.time.hour = std::uint8_t(local.hour);
    display.time.minute = std::uint8_t(local.minute);
    display.date = {.month = std::uint8_t(local.month),
                    .day = std::uint8_t(local.day),
                    .day_of_week = std::uint8_t(local.day_of_week)};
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
  constexpr std::string_view set_sensor_log = "set sensor log ";
  constexpr std::string_view set_layout = "set layout ";
  constexpr std::string_view set_emphasis = "set emphasis ";
  constexpr std::string_view set_partials = "set partials ";
  constexpr std::string_view set_settle = "set partial settle ";
  constexpr std::string_view set_hero = "set hero inset ";
  constexpr std::string_view set_gray_flashes = "set gray flashes ";
  using Panel = adafruit::ThinkInk_266_Grayscale4_MFGN;
  constexpr std::string_view test_hybrid = "test hybrid ";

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
    for (std::size_t i = 0; i < kThemeCount; ++i) {
      console.printf("%d %s %s\n", int(i), (themes + i == display.theme ? "(current)" : "         "), themes[i].name);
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
    if (i >= kThemeCount) {
      console.printf("Font number (%d) out of range. See \"show fonts\".\n", int(i));
      return;
    }
    display.theme = themes + i;
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  } else if (line == "show sensor log") {
    console.printf("%s\n", sensor_log_enabled ? "on" : "off");
  } else if (line.starts_with(set_sensor_log)) {
    const auto suffix = line.substr(set_sensor_log.size());
    if (suffix == "on") {
      sensor_log_enabled = true;
    } else if (suffix == "off") {
      sensor_log_enabled = false;
    } else {
      console.printf("expected on or off\n");
      return;
    }
    console.printf("%s\n", sensor_log_enabled ? "on" : "off");
  } else if (line == "show layout") {
    console.printf("%s\n", layout_name(display.layout));
  } else if (line.starts_with(set_layout)) {
    if (!parse_layout(line.substr(set_layout.size()), &display.layout)) {
      console.printf("expected header or lines\n");
      return;
    }
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  } else if (line == "show chrome") {
    console.printf("%s\n", display.mono_chrome ? "mono" : "gray");
  } else if (line == "set chrome mono" || line == "set chrome gray") {
    display.mono_chrome = line.ends_with("mono");
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  } else if (line == "show emphasis") {
    console.printf("%s\n", emphasis_name(display.emphasis));
  } else if (line == "cycle emphasis" || line.starts_with(set_emphasis)) {
    if (line == "cycle emphasis") {
      display.emphasis = Emphasis((int(display.emphasis) + 1) % int(kEmphasisCount));
      console.printf("%s\n", emphasis_name(display.emphasis));
    } else if (!parse_emphasis(line.substr(set_emphasis.size()), &display.emphasis)) {
      console.printf("expected co2, temperature, humidity, or time\n");
      return;
    }
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  } else if (line == "set unit C" || line == "set unit F") {
    display.temperature.unit = line.back() == 'C' ? Display::Temperature::Unit::Celsius
                                                  : Display::Temperature::Unit::Fahrenheit;
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  } else if (line == "show clock") {
    console.printf("%s\n",
                   display.time.format == Display::Time::Format::TwentyFourHour ? "24" : "12");
  } else if (line == "set clock 12" || line == "set clock 24") {
    display.time.format = line.ends_with("24") ? Display::Time::Format::TwentyFourHour
                                               : Display::Time::Format::TwelveHour;
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  } else if (line == "show hero inset") {
    console.printf("%d\n", hero_inset());
  } else if (line.starts_with(set_hero)) {
    std::ispanstream stream(line.substr(set_hero.size()));
    int pixels;
    if (!(stream >> pixels) || pixels < 0 || pixels > 20) {
      console.printf("expected a number of pixels from 0 to 20\n");
      return;
    }
    set_hero_inset(pixels);
    display.requestFullRefresh();
    display.notifyOfUpdate();
  } else if (line == "show partials") {
    console.printf("%d\n", partials_per_full());
  } else if (line.starts_with(set_partials)) {
    std::ispanstream stream(line.substr(set_partials.size()));
    int partials;
    if (!(stream >> partials) || partials < 0 || partials > 999) {
      console.printf("expected a count from 0 to 999\n");
      return;
    }
    set_partials_per_full(partials);
    console.printf("%d\n", partials_per_full());
  } else if (line == "show partial settle") {
    console.printf("%d\n", int(partial_settle()));
  } else if (line.starts_with(set_settle)) {
    std::ispanstream stream(line.substr(set_settle.size()));
    int frames;
    if (!(stream >> frames) || frames < 0 || frames > 30) {
      console.printf("expected a number of frames from 0 to 30\n");
      return;
    }
    set_partial_settle(std::uint8_t(frames));
    console.printf("%d\n", int(partial_settle()));
  } else if (line == "show refresh time") {
    console.printf("%d ms\n", Panel::last_update_ms);
  } else if (line == "show gray flashes") {
    console.printf("%d\n", Panel::grayFlashes());
  } else if (line.starts_with(set_gray_flashes)) {
    const auto suffix = line.substr(set_gray_flashes.size());
    if (suffix != "1" && suffix != "2") {
      console.printf("expected 1 or 2\n");
      return;
    }
    Panel::setGrayFlashes(suffix == "1" ? 1 : 2);
    display.requestFullRefresh();
    display.notifyOfUpdate();
  } else if (line == "test hybrid") {
    hybrid_test(ctx, console, display, 100).detach();
  } else if (line.starts_with(test_hybrid)) {
    std::ispanstream stream(line.substr(test_hybrid.size()));
    int partials;
    if (!(stream >> partials) || partials < 1 || partials > 999) {
      console.printf("expected a count from 1 to 999\n");
      return;
    }
    hybrid_test(ctx, console, display, partials).detach();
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
      if (sensor_log_enabled) {
        console.printf("ds3231: %04d-%02d-%02d %02d:%02d:%02d UTC\n", now.year, now.month,
                       now.day, now.hour, now.minute, now.second);
      }
      show_local_time(timezone, display, now);
    }

    co_await alarm;

    if (!clock.clearAlarmFlags()) {
      console.printf("ds3231: cannot acknowledge the alarm\n");
    }
  }
}

picoro::Coroutine<void> monitor_sensors(async_context_t* ctx, picoline::Console& console, Display& display) {
  picoro::sensirion::SCD4x scd41{ctx};
  scd41.device.instance = I2C_INSTANCE(peripherals.scd41_bus.i2c_index);

  picoro::sensirion::SHT3x sht30{ctx};
  sht30.device.instance = I2C_INSTANCE(peripherals.sht30_ds3231_bus.i2c_index);

  // The SCD4x datasheet asks for 1000 ms after power-up before any command.
  co_await picoro::sleep_for(ctx, std::chrono::milliseconds(1100));

  // A reflash doesn't power-cycle the SCD41, so it may still be measuring from
  // the previous run. While it is, it rejects everything but a handful of
  // commands, so stop first. An error here just means it wasn't measuring.
  co_await scd41.stop_periodic_measurement();

  {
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
        if (sensor_log_enabled) {
          console.printf("scd41: %hu ppm CO2, %.1f C, %.1f%% RH\n", co2_ppm,
                         temperature_m_deg_c / 1000.0, humidity_m_percent / 1000.0);
        }
        display.co2_ppm = co2_ppm;
        updated = true;
      }
    }

    float celsius = 0;
    float humidity_percent = 0;
    if (const int rc = co_await sht30.measure_single_shot_high_repeatability(&celsius,
                                                                             &humidity_percent)) {
      console.printf("sht30: cannot read measurement: error %d\n", rc);
    } else {
      if (sensor_log_enabled) {
        console.printf("sht30: %.1f C, %.1f%% RH\n", celsius, humidity_percent);
      }
      display.temperature.celsius = celsius;
      display.humidity_percent = std::uint8_t(std::lround(humidity_percent));
      updated = true;
    }

    if (updated) {
      display.notifyOfUpdate();
    }
  }
}

int main() {
  stdio_init_all();

  // The SCD41 is the slowest device on this bus: its datasheet caps SCL at
  // 100 kHz.
  init_i2c_bus(peripherals.scd41_bus);

  // The SHT30 and DS3132 share the other bus.
  init_i2c_bus(peripherals.sht30_ds3231_bus);

  // These are `static` to keep them off the 4 KB stack. It makes no difference
  // to anybody outside of `main`.
  static async_context_poll_t context = {};
  if (!async_context_poll_init_with_defaults(&context)) {
      std::printf("Failed to initialize async_context_poll_t\n");
      return 1;
  }
  static async_context_t *const ctx = &context.core;

  static Display display;
  static DS3231 clock({.instance = I2C_INSTANCE(peripherals.sht30_ds3231_bus.i2c_index)});
  static Timezone timezone;
  static SettingsStore store;
  static picoline::Console console(
      {.prompt = "eink> ",
       .on_command = [](picoline::Console& console, std::string_view line) {
         handle_command(ctx, console, clock, store, timezone, display, line);
       }});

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

  static adafruit::ThinkInk_266_Grayscale4_MFGN eink{ctx, peripherals.display};

  picoro::run_event_loop(ctx,
    display_server(ctx, console, eink, display),
    monitor_clock(ctx, console, clock, timezone, display),
    monitor_sensors(ctx, console, display),
    monitor_temperature_unit_button(ctx, console, store, timezone, display),
    monitor_font_button(ctx, console, store, timezone, display));
}
