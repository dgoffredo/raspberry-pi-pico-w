#include <banner.h>
#include <battery.h>
#include <image.h>
#include <images.h>
#include <photo_clock.h>
#include <button.h>
#include <display.h>
#include <ds3231.h>
#include <font_select.h>
#include <readout.h>
#include <peripherals.h>
#include <picoline.h>
#include <settings.h>
#include <timezone.h>
#include <vbat.h>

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
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <optional>
#include <spanstream>
#include <string_view>

// Whether the periodic sensor lines go to the console.
//
// Only the routine ones: every reading the sensor loop takes, once per DS3231
// alarm. Errors and one-off announcements are not gated, because a console
// that has gone quiet on request should still say when something breaks.
//
// Not a setting -- it is not persisted. Its whole purpose is to hush the
// console while you are typing into it, and a box that came back from a reset
// silently would be worse than a noisy one.
bool sensor_log_enabled = true;

battery::Monitor battery_monitor;

// A battery level to pretend was detected at the next reading taken on battery,
// for trying out the warning and the shutdown with a charged cell. It's set from
// the console, which is there only on USB, and so takes effect upon unplugging.
// Consumed when it does.
std::optional<battery::Level> simulated_battery_level;

// Set by the linker: the top of the heap's growth room. `sbrk(0)` is where it
// has grown to, so the gap between them is what is left.
extern "C" char __StackLimit;

namespace {

void gather_settings(const Timezone& timezone, const Display& display, Settings* settings) {
  std::memset(settings, 0, sizeof *settings);
  settings->temperature_unit =
      display.temperature.unit == Display::Temperature::Unit::Celsius ? 'C' : 'F';
  settings->upside_down = display.upside_down;
  settings->emphasis = char('0' + int(display.emphasis));
  std::snprintf(settings->font, sizeof settings->font, "%s",
                (display.theme ? display.theme : themes)->name);
  std::snprintf(settings->time_zone, sizeof settings->time_zone, "%s", timezone.zoneName());
}

void apply_settings(const Settings& settings, Timezone& timezone, Display& display) {
  if (settings.temperature_unit == 'C') {
    display.temperature.unit = Display::Temperature::Unit::Celsius;
  } else if (settings.temperature_unit == 'F') {
    display.temperature.unit = Display::Temperature::Unit::Fahrenheit;
  }

  display.upside_down = settings.upside_down;

  // Zero means a record written before this field existed; anything out of
  // range means a record from a build with a different set. Either way the
  // default stands.
  if (const int index = settings.emphasis - '0'; index >= 0 && index < int(kEmphasisCount)) {
    display.emphasis = Emphasis(index);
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

enum class PowerSource { usb, battery };

void init_vbus_sense() {
  gpio_set_function(peripherals.vbus_sense_gpio, GPIO_FUNC_SIO);
  gpio_set_dir(peripherals.vbus_sense_gpio, GPIO_IN);
  gpio_set_pulls(peripherals.vbus_sense_gpio, false, false); // pulled neither up nor down
}

PowerSource currentPowerSource() {
  return gpio_get(peripherals.vbus_sense_gpio) ? PowerSource::usb : PowerSource::battery;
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

// Parse a clock time like "2:05 AM" or "11:59 pm".
bool parse_clock_time(std::string_view text, Display::Time* out) {
  std::ispanstream stream(text);
  unsigned hour, minute;
  char colon;
  std::string meridiem;
  stream >> hour >> colon >> minute >> meridiem;
  if (!stream || colon != ':' || hour < 1 || hour > 12 || minute > 59) {
    return false;
  }
  for (char& c : meridiem) {
    c = char(std::toupper(static_cast<unsigned char>(c)));
  }
  if (meridiem != "AM" && meridiem != "PM") {
    return false;
  }
  out->hour12 = std::uint8_t(hour);
  out->minute = std::uint8_t(minute);
  out->meridiem = meridiem == "AM" ? Display::Time::Meridiem::AM
                                   : Display::Time::Meridiem::PM;
  return true;
}

// `display <picture> [h:mm XM]`: with no time, the whole screen; with one, only
// the time's box, committed as a differential update that leaves the grayscale
// picture beside it alone. The partial has to land on a screen the full draw
// already put there, since that is what the baseline describes.
void show_photo_clock(picoline::Console& console, Display& display, std::string_view argument,
                      const Image2Bit& image, Anchor anchor, ClockFaceFor face) {
  if (argument.find_first_not_of(' ') == std::string_view::npos) {
    display.setCustomMessage(photo_clock_message(display, image, anchor, face));
  } else if (Display::Time when; parse_clock_time(argument, &when)) {
    display.requestPartialUpdate(time_update(when, face));
  } else {
    console.printf("expected a time like \"2:05 AM\"\n");
    return;
  }
  display.notifyOfUpdate();
}

// The largest glyph, in PIXELS, that a theme will ask libschrift to rasterize.
// One raster cell per pixel is the biggest allocation this firmware makes, and
// the arena in schrift.c is sized against exactly this number -- so being able
// to print it, per theme, is what says whether the reservation still covers
// the design after a face or a size changes.
std::size_t largest_glyph_pixels(const Theme& theme) {
  SFT_Font* const numerals =
      sft_loadmem(theme.numerals->ttf.data(), theme.numerals->ttf.size());
  SFT_Font* const labels = theme.labels == theme.numerals
                               ? numerals
                               : sft_loadmem(theme.labels->ttf.data(), theme.labels->ttf.size());
  if (numerals == nullptr || labels == nullptr) {
    return 0;
  }

  // Every character a field can hold, at every size a field is set in.
  static const char* const glyphs = "0123456789:%.-ppmAPM°CF";

  std::size_t worst = 0;
  for (std::size_t e = 0; e < kEmphasisCount; ++e) {
    for (const auto unit :
         {Display::Temperature::Unit::Celsius, Display::Temperature::Unit::Fahrenheit}) {
      const ReadoutFit fit = readout_fit(numerals, labels, theme, Emphasis(e), unit);
      for (const double size : {fit.heroSize, fit.unitSize, fit.footerSize}) {
        SFT sft{};
        sft.font = numerals;
        sft.xScale = size;
        sft.yScale = size;
        sft.flags = SFT_DOWNWARD_Y;
        for (const char* p = glyphs; *p != '\0'; ++p) {
          SFT_Glyph gid;
          SFT_GMetrics gm{};
          if (sft_lookup(&sft, static_cast<unsigned char>(*p), &gid) < 0 || gid == 0 ||
              sft_gmetrics(&sft, gid, &gm) < 0) {
            continue;
          }
          worst = std::max(worst, std::size_t(gm.minWidth) * std::size_t(gm.minHeight));
        }
      }
    }
  }

  if (labels != numerals) {
    sft_freefont(labels);
  }
  sft_freefont(numerals);
  return worst;
}

std::size_t theme_index(const Display& display) {
  return display.theme ? std::size_t(display.theme - themes) : 0;
}

picoro::Coroutine<void> font_demo(async_context_t* ctx, Display& display) {
  const std::size_t start = theme_index(display);
  auto i = start;
  do {
    display.theme = themes + i;
    display.setCustomMessage(theme_name_message(themes[i]));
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
  Button button(
      {.ctx = ctx, .gpio_pin = peripherals.font_button_gpio, .battery = battery_monitor});
  for (;;) {
    co_await button;
    display.theme = themes + (theme_index(display) + 1) % kThemeCount;
    console.printf("theme: %s (%s numerals, %s labels)\n", display.theme->name,
                   display.theme->numerals->name, display.theme->labels->name);

    display.setCustomMessage(theme_name_message(*display.theme));
    display.notifyOfUpdate();
    commit_font(ctx, console, store, timezone, display, display.customMessageID()).detach();
  }
}

// The button that used to toggle C and F now cycles which measurement the
// readout is about. The unit moved to the console ("set unit C"), because
// `Button` reports one press per release and has no notion of a long one.
//
// A press changes the icon and the header, which are chrome, so it costs a
// full refresh -- several seconds. Hence the same shape as the theme button:
// show a modal immediately, and let a linger coalesce a burst of presses into
// one refresh rather than four.
picoro::Coroutine<void> monitor_emphasis_button(async_context_t* ctx, picoline::Console& console,
                                                SettingsStore& store, Timezone& timezone,
                                                Display& display) {
  Button button(
      {.ctx = ctx, .gpio_pin = peripherals.temperature_unit_button_gpio, .battery = battery_monitor});
  for (;;) {
    co_await button;
    display.emphasis = Emphasis((int(display.emphasis) + 1) % int(kEmphasisCount));
    console.printf("emphasis: %s\n", emphasis_name(display.emphasis));

    display.setCustomMessage(emphasis_name_message(display.emphasis));
    display.notifyOfUpdate();
    commit_font(ctx, console, store, timezone, display, display.customMessageID()).detach();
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

// CRC-16/CCITT-FALSE, over the bytes of one record and over all of them.
std::uint16_t crc16(const std::uint8_t* data, std::size_t size, std::uint16_t crc = 0xffff) {
  for (std::size_t i = 0; i < size; ++i) {
    crc ^= std::uint16_t(data[i]) << 8;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x8000) ? std::uint16_t((crc << 1) ^ 0x1021) : std::uint16_t(crc << 1);
    }
  }
  return crc;
}

// Print `count` records, newest last, as lines that a reader can pick out of
// whatever else lands on this console meanwhile -- the sensor coroutines keep
// printing throughout, and a full dump takes minutes. Every line carries its
// own index and CRC, so interleaved text can be dropped and gaps detected; the
// trailing CRC covers the lot.
template <typename At>
void dump_records(picoline::Console& console, const char* source, std::size_t total,
                  std::size_t count, At&& at) {
  if (count > total) {
    count = total;
  }
  const std::size_t first = total - count;

  const auto guard = console.hidePrompt();
  std::printf("bstat begin %s %u %u\n", source, unsigned(total), unsigned(first));

  std::uint16_t whole = 0xffff;
  for (std::size_t i = 0; i < count; ++i) {
    const vbat::Record& record = at(first + i);
    std::uint8_t bytes[sizeof(vbat::Record)];
    std::memcpy(bytes, &record, sizeof bytes);

    char hex[2 * sizeof bytes + 1];
    for (std::size_t b = 0; b < sizeof bytes; ++b) {
      static constexpr char digits[] = "0123456789abcdef";
      hex[2 * b] = digits[bytes[b] >> 4];
      hex[2 * b + 1] = digits[bytes[b] & 0xf];
    }
    hex[sizeof hex - 1] = '\0';

    whole = crc16(bytes, sizeof bytes, whole);
    std::printf("bstat %06u %s %04x\n", unsigned(i), hex,
                unsigned(crc16(bytes, sizeof bytes)));
  }

  std::printf("bstat end %u %04x\n", unsigned(count), unsigned(whole));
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
    "show emphasis\n"
    "set emphasis <co2|temperature|humidity|time>   which measurement is the big one\n"
    "cycle emphasis         what the front button does\n"
    "set unit <C|F>         temperature unit (the button that used to do this now cycles emphasis)\n"
    "show chrome\n"
    "set chrome <gray|mono>  draw the readout's icon and header in grayscale or not\n"
    "show date fit          per theme, how wide the longest possible date is\n"
    "show readout fit       per theme and emphasis, the hero size and whether anything spills\n"
    "show memory            free heap, and the largest block the readout will ask for\n"
    "show partials\n"
    "set partials <n>       differential updates before a flushing full refresh\n"
    "show sensor log\n"
    "set sensor log <on|off>  the routine per-reading lines; errors always print\n"
    "show rotation\n"
    "set rotation <0|180>   turn the picture 180 degrees to read the box upside down\n"
    "display banner         show \"Plug me in!\" alone on the screen\n"
    "display kermit         show Kermit, with the time reading up the column beside him\n"
    "display kermit <time>  partial-update just the time, e.g. \"display kermit 2:05 AM\"\n"
    "display ceiling cat    show Ceiling Cat, with the time across the band above him\n"
    "display ceiling cat <time>  partial-update just the time\n"
    "display awesome [<time>]  the Awesome Face, time up the column beside him\n"
    "display derposaurus [<time>]  likewise, with the dinosaur\n"
    "display calibration    a row ruler, for finding the panel's weak line\n"
    "show weak rows\n"
    "set weak row <n> [levels]  compensate a weak line (0 levels drops it), or \"off\"\n"
    "display blank          blank the screen to white\n"
    "display default        resume showing the sensor and clock readout\n"
    "bootsel\n"
    "bootselect             reboot into BOOTSEL mode for flashing\n"
    "show battery           the battery's level, and how many samples are stored where\n"
    "simulate battery <low|empty|off>  once unplugged, act as if the battery were so\n"
    "dump battery flash [n] print the last n records from flash, default all\n"
    "dump battery memory [n]  the same from the sliding window in memory\n"
    "clear battery flash    erase the whole battery statistics region, slowly\n"
    "clear battery memory   forget the sliding window\n");
}

void print_settings(picoline::Console& console, SettingsStore& store, Timezone& timezone,
                    Display& display) {
  Settings settings;
  gather_settings(timezone, display, &settings);
  console.printf("font          %s\n", settings.font);
  console.printf("time zone     %s\n", settings.time_zone);
  console.printf("unit          %c\n", settings.temperature_unit);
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
    display.time = to_12_hour(local);
    // The date too, for the clock's header. It changes once a day, at local
    // midnight, and it is chrome -- so the display server treats a change here
    // as a reason to redraw the whole screen rather than to partial-update it.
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
  // An optional record count after either dump command: how many of the most
  // recent to print. Absent means all of them.
  const auto trailing_count = [](std::string_view rest, std::size_t whole_thing) {
    while (!rest.empty() && rest.front() == ' ') {
      rest.remove_prefix(1);
    }
    if (rest.empty()) {
      return whole_thing;
    }
    std::size_t count = 0;
    for (const char digit : rest) {
      if (digit < '0' || digit > '9') {
        return whole_thing;
      }
      count = count * 10 + std::size_t(digit - '0');
    }
    return count;
  };

  if (line == "help" || line == "?") {
    print_help(console);
  } else if (line == "show battery") {
    const vbat::Record now = vbat::measure(0);
    console.printf("battery: now %.3f V reported%s\n",
                   double(battery::reported_volts(now.mean)),
                   battery::plausible(now) ? "" : " (implausible)");
    console.printf("battery: level %s, median %.3f V of %u/%u samples, %u rejected since boot\n",
                   battery::level_name(battery_monitor.level()),
                   double(battery_monitor.median_volts()), unsigned(battery_monitor.count()),
                   unsigned(battery::Monitor::window), battery_monitor.rejected());
    console.printf("battery: low below %.2f V, shutdown below %.2f V\n",
                   double(battery::low_volts), double(battery::empty_volts));
    console.printf("battery: simulation %s\n",
                   simulated_battery_level ? battery::level_name(*simulated_battery_level)
                                           : "off");
    console.printf("battery: %u records in flash of %u (%s), %u in memory of %u, %u dropped\n",
                   unsigned(vbat::flash_size()), unsigned(vbat::flash_capacity()),
                   vbat::flash_is_full() ? "full" : "room to grow",
                   unsigned(vbat::memory_size()), unsigned(vbat::memory_capacity()),
                   unsigned(vbat::memory_dropped()));
  } else if (line.starts_with("simulate battery ")) {
    const auto suffix = line.substr(std::strlen("simulate battery "));
    if (suffix == "low") {
      simulated_battery_level = battery::Level::low;
    } else if (suffix == "empty") {
      simulated_battery_level = battery::Level::empty;
    } else if (suffix == "off") {
      simulated_battery_level.reset();
    } else {
      console.printf("expected \"low\", \"empty\" or \"off\"\n");
      return;
    }
    console.printf("%s\n", simulated_battery_level ? "takes effect once, when next on battery"
                                                  : "off");
  } else if (line.starts_with("dump battery flash")) {
    dump_records(console, "flash", vbat::flash_size(),
                 trailing_count(line.substr(std::strlen("dump battery flash")), vbat::flash_size()),
                 [](std::size_t i) -> const vbat::Record& { return vbat::flash_at(i); });
  } else if (line.starts_with("dump battery memory")) {
    dump_records(console, "memory", vbat::memory_size(),
                 trailing_count(line.substr(std::strlen("dump battery memory")),
                                vbat::memory_size()),
                 [](std::size_t i) -> const vbat::Record& { return vbat::memory_at(i); });
  } else if (line == "clear battery flash") {
    console.printf("erasing 4 MiB; this takes a while\n");
    console.printf(vbat::flash_clear() ? "battery statistics erased\n"
                                       : "unable to erase the battery statistics\n");
  } else if (line == "clear battery memory") {
    vbat::memory_clear();
    console.printf("sliding window forgotten\n");
  } else if (line == "show settings") {
    print_settings(console, store, timezone, display);
  } else if (line == "clear settings") {
    console.printf(store.clear() ? "settings erased\n" : "unable to erase the settings\n");
  } else if (line == "show timezone") {
    print_timezone(console, clock, timezone);
  } else if (line.starts_with("set datetime ")) {
    DS3231::Datetime when = {};
    if (!parse_datetime(line.substr(std::strlen("set datetime ")), &when)) {
      console.printf("expected a datetime like 2026-07-29T02:12:37, "
                     "with a year from 1900 to 2099\n");
    } else if (!clock.setTime(when)) {
      console.printf("unable to set the time\n");
    } else {
      console.printf("clock set\n");
      show_local_time(timezone, display, when);
    }
  } else if (line.starts_with("set timezone ")) {
    if (!timezone.setZone(line.substr(std::strlen("set timezone ")))) {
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
  } else if (line.starts_with("display kermit")) {
    show_photo_clock(console, display, line.substr(std::strlen("display kermit")), kermit,
                     Anchor::bottom_left, right_column_clock_face);
  } else if (line == "show weak rows" || line == "show weak row") {
    bool any = false;
    for (const WeakRow& weak : weak_rows) {
      if (weak.row >= 0 && weak.lighten > 0) {
        console.printf("row %d lightened by %d\n", weak.row, weak.lighten);
        any = true;
      }
    }
    if (!any) {
      console.printf("none\n");
    }
  } else if (line.starts_with("set weak row")) {
    const auto suffix = line.substr(std::strlen("set weak row"));
    if (suffix.find("off") != std::string_view::npos) {
      for (WeakRow& weak : weak_rows) {
        weak = {};
      }
      console.printf("none\n");
      return;
    }
    std::ispanstream stream(suffix);
    int row, lighten = 1;
    stream >> row;
    if (!stream || row < 0) {
      console.printf("expected a row, e.g. \"set weak row 265 3\" or \"set weak row off\"\n");
      return;
    }
    stream >> lighten; // optional; one level if left out
    // Replace this row's entry if it has one, otherwise take a free slot.
    WeakRow* slot = nullptr;
    for (WeakRow& weak : weak_rows) {
      if (weak.row == row) { slot = &weak; break; }
      if (slot == nullptr && weak.row < 0) { slot = &weak; }
    }
    if (slot == nullptr) {
      console.printf("no room; \"set weak row off\" clears them\n");
      return;
    }
    *slot = {.row = row, .lighten = std::max(0, lighten)};
    if (slot->lighten == 0) {
      *slot = {}; // zero levels means "stop compensating this row"
    }
    console.printf("row %d lightened by %d\n", row, std::max(0, lighten));
  } else if (line == "display calibration") {
    display.setCustomMessage(image_message(calibration, Anchor::top_left));
    display.notifyOfUpdate();
  } else if (line.starts_with("display awesome")) {
    show_photo_clock(console, display, line.substr(std::strlen("display awesome")), awesome,
                     Anchor::top_left, right_column_clock_face);
  } else if (line.starts_with("display derposaurus")) {
    show_photo_clock(console, display, line.substr(std::strlen("display derposaurus")), derposaurus,
                     Anchor::top_left, right_column_clock_face);
  } else if (line.starts_with("display ceiling cat")) {
    show_photo_clock(console, display, line.substr(std::strlen("display ceiling cat")), ceiling_cat,
                     Anchor::top_left, ceiling_cat_clock_face);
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
      console.printf("%d %s %-12s  %s / %s\n", int(i),
                     themes + i == display.theme ? "(current)" : "         ", themes[i].name,
                     themes[i].numerals->name, themes[i].labels->name);
    }
  } else if (line.starts_with("set font ")) {
    const auto suffix = line.substr(std::strlen("set font "));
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
  } else if (line == "show emphasis") {
    console.printf("%s\n", emphasis_name(display.emphasis));
  } else if (line == "cycle emphasis") {
    display.emphasis = Emphasis((int(display.emphasis) + 1) % int(kEmphasisCount));
    console.printf("%s\n", emphasis_name(display.emphasis));
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  } else if (line.starts_with("set emphasis ")) {
    char wanted[16];
    const auto suffix = line.substr(std::strlen("set emphasis "));
    std::snprintf(wanted, sizeof wanted, "%.*s", int(suffix.size()), suffix.data());
    if (Emphasis parsed; parse_emphasis(wanted, &parsed)) {
      display.emphasis = parsed;
      console.printf("%s\n", emphasis_name(display.emphasis));
      display.notifyOfUpdate();
      save_settings(console, store, timezone, display);
    } else {
      console.printf("expected co2, temperature, humidity or time\n");
    }
  } else if (line.starts_with("set unit ")) {
    const auto suffix = line.substr(std::strlen("set unit "));
    if (suffix == "C" || suffix == "c") {
      display.temperature.unit = Display::Temperature::Unit::Celsius;
    } else if (suffix == "F" || suffix == "f") {
      display.temperature.unit = Display::Temperature::Unit::Fahrenheit;
    } else {
      console.printf("expected C or F\n");
      return;
    }
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  } else if (line == "show chrome") {
    console.printf("%s\n", chrome_grayscale() ? "grayscale" : "mono");
  } else if (line.starts_with("set chrome ")) {
    const auto suffix = line.substr(std::strlen("set chrome "));
    if (suffix == "gray" || suffix == "grayscale") {
      set_chrome_grayscale(true);
    } else if (suffix == "mono") {
      set_chrome_grayscale(false);
    } else {
      console.printf("expected gray or mono\n");
      return;
    }
    console.printf("%s\n", chrome_grayscale() ? "grayscale" : "mono");
    display.requestFullRefresh();
    display.notifyOfUpdate();
  } else if (line == "show partials") {
    console.printf("%d partial updates per full refresh\n", partials_per_full_setting());
  } else if (line.starts_with("set partials ")) {
    const auto suffix = line.substr(std::strlen("set partials "));
    std::ispanstream stream(suffix);
    int n = 0;
    stream >> n;
    if (!stream || n < 1 || n > 200) {
      console.printf("expected a count from 1 to 200\n");
      return;
    }
    set_partials_per_full(n);
    console.printf("%d partial updates per full refresh\n", partials_per_full_setting());
  } else if (line == "show sensor log") {
    console.printf("%s\n", sensor_log_enabled ? "on" : "off");
  } else if (line.starts_with("set sensor log ")) {
    const auto suffix = line.substr(std::strlen("set sensor log "));
    if (suffix == "on") {
      sensor_log_enabled = true;
    } else if (suffix == "off") {
      sensor_log_enabled = false;
    } else {
      console.printf("expected on or off\n");
      return;
    }
    console.printf("%s\n", sensor_log_enabled ? "on" : "off");
  } else if (line == "show memory") {
    // Worth having on the console because a failed allocation is not
    // recoverable here: PICO_MALLOC_PANIC turns it into "*** PANIC *** Out of
    // memory", so the only useful moment to notice a tight heap is before it
    // runs out. The largest single block the readout needs is libschrift's
    // per-glyph cell buffer, which is width x height x 8 bytes for the biggest
    // numeral a theme draws -- around 72 KiB.
    const char* const break_now = static_cast<const char*>(sbrk(0));
    const std::ptrdiff_t untouched = &__StackLimit - break_now;
    console.printf("heap untouched %ld bytes (%.1f KiB) -- the tail sbrk has not grown into;\n",
                   long(untouched), double(untouched) / 1024);
    console.printf("               freed blocks inside the arena are reusable and not counted\n");
    console.printf("raster arena   %d cells, %d bytes\n", int(schrift_arena_cells()),
                   int(schrift_arena_cells() * 8));
    console.printf("largest glyph, per theme, over every size and character it sets:\n");
    for (const Theme& theme : themes) {
      const std::size_t pixels = largest_glyph_pixels(theme);
      console.printf("  %-12s %6u px  %s\n", theme.name, unsigned(pixels),
                     pixels <= schrift_arena_cells() ? "fits the arena"
                                                     : "FALLS BACK TO THE HEAP");
    }
  } else if (line == "show readout fit") {
    // Every theme, every emphasis, against readings chosen to be awkward: the
    // narrowest and widest digits, both meridiems, both temperature units.
    // The rectangles come from a synthetic worst case, so nothing here should
    // spill outside one -- a field that does is one a differential update
    // leaves half-erased on the glass.
    static const SensorReading probes[] = {
        {.time = {1, 1, Display::Time::Meridiem::AM},
         .co2_ppm = 1,
         .temperature = {-40.0f, Display::Temperature::Unit::Celsius},
         .humidity_percent = 1,
         .date = {}},
        {.time = {12, 59, Display::Time::Meridiem::PM},
         .co2_ppm = 9999,
         .temperature = {60.0f, Display::Temperature::Unit::Fahrenheit},
         .humidity_percent = 99,
         .date = {}},
        {.time = {11, 11, Display::Time::Meridiem::AM},
         .co2_ppm = 1111,
         .temperature = {11.0f, Display::Temperature::Unit::Celsius},
         .humidity_percent = 11,
         .date = {}},
        {.time = {10, 47, Display::Time::Meridiem::PM},
         .co2_ppm = 415,
         .temperature = {22.2f, Display::Temperature::Unit::Fahrenheit},
         .humidity_percent = 48,
         .date = {}},
    };

    int spilled = 0;
    for (const Theme& theme : themes) {
      SFT_Font* const numerals =
          sft_loadmem(theme.numerals->ttf.data(), theme.numerals->ttf.size());
      SFT_Font* const labels =
          theme.labels == theme.numerals
              ? numerals
              : sft_loadmem(theme.labels->ttf.data(), theme.labels->ttf.size());
      if (numerals == nullptr || labels == nullptr) {
        console.printf("%-12s  cannot load\n", theme.name);
        continue;
      }

      for (std::size_t e = 0; e < kEmphasisCount; ++e) {
        const Emphasis emphasis = Emphasis(e);
        const ReadoutFit fit =
            readout_fit(numerals, labels, theme, emphasis, display.temperature.unit);
        int worst = 0;
        for (const SensorReading& probe : probes) {
          worst = std::max(worst, readout_overflow(numerals, labels, theme, emphasis, fit, probe));
        }
        spilled += worst > 0;
        console.printf("%-12s %-12s  hero %3dx%-3d  footer em %2d unit %2d  header em %2d  %s\n",
                       theme.name, emphasis_name(emphasis), fit.hero.width, fit.hero.height,
                       int(fit.footerSize), int(fit.footerUnitSize),
                       int(readout_header_size(labels, theme, emphasis, display.date)),
                       worst ? "SPILLS" : "ok");
      }

      if (labels != numerals) {
        sft_freefont(labels);
      }
      sft_freefont(numerals);
    }
    console.printf("%s\n", spilled ? "SOME FIELDS SPILL OUTSIDE THEIR RECTANGLE"
                                    : "every field stays inside its rectangle");
  } else if (line == "show date fit") {
    // The header sets the date at the same size as the other labels, so its
    // format has to be one whose worst case fits. This is what says whether a
    // newly added face has broken that.
    for (const Theme& theme : themes) {
      SFT_Font* const face =
          sft_loadmem(theme.labels->ttf.data(), theme.labels->ttf.size());
      if (face == nullptr) {
        console.printf("%-12s  cannot load %s\n", theme.name, theme.labels->name);
        continue;
      }
      const DateFitReport report = readout_widest_date(face, theme);
      console.printf("%-12s  cap %2d  %3d of %3d px  %s%s\n", theme.name, report.cap,
                     report.widest, report.available, report.example,
                     report.widest > report.available ? "   TOO WIDE" : "");
      sft_freefont(face);
    }
  } else if (line == "show rotation") {
    console.printf("%d\n", display.upside_down ? 180 : 0);
  } else if (line.starts_with("set rotation ")) {
    const auto suffix = line.substr(std::strlen("set rotation "));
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
  } else if (line == "dormant wakes") {
    console.printf("%llu\n", picoro::dormant_wakes);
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

void startAlarm(picoline::Console& console, DS3231& clock, PowerSource source) {
  DS3231::Datetime now;
  const int second = clock.readTime(&now) ? now.second : 0;
  if (!clock.configureSecondsAlarm(nextAlarmSecond(second, alarmPeriodSeconds(source)))) {
    console.printf("ds3231: cannot configure the alarm\n");
  }
}

// The battery is empty. Say so on the screen, turn off everything that can be
// turned off, and return once there is external power, with everything back on.
//
// Nothing here puts the chip to sleep. The event loop does that by itself
// whenever it's idle on battery, and with the alarm disabled the only thing
// left to wake it is VBUS (and, until the banner is drawn, the panel).
//
// `wake` is the caller's mux. Its alarm source is not rearmed here, so even if
// the alarm couldn't be disabled, it wakes us at most once.
picoro::Coroutine<void> shut_down(async_context_t* ctx, picoline::Console& console,
                                  const picoro::sensirion::SCD4x& scd41, DS3231& clock,
                                  Display& display, picoro::AwaitMux& wake) {
  console.printf("battery: empty; shutting down until there is external power\n");

  // First, so that it's drawn however the rest goes.
  display.setCustomMessage(banner_message);
  display.notifyOfUpdate();

  if (const int rc = co_await scd41.stop_periodic_measurement()) {
    console.printf("scd41: cannot stop measurement: error %d\n", rc);
  }
  if (const int rc = co_await scd41.power_down()) {
    console.printf("scd41: cannot power down: error %d\n", rc);
  }

  for (int attempt = 0; attempt < 3 && !clock.disableAlarms(); ++attempt) {
    console.printf("ds3231: cannot disable the alarms\n");
    co_await picoro::sleep_for(ctx, std::chrono::seconds(1));
  }

  while (currentPowerSource() != PowerSource::usb) {
    co_await wake;
  }

  console.printf("battery: external power is back; resuming\n");
  battery_monitor.reset();
  display.low_battery = false;
  display.clearCustomMessage();
  display.notifyOfUpdate();

  co_await scd41.wake_up();
  co_await picoro::sleep_for(ctx, std::chrono::milliseconds(20));
  co_await startMeasuring(console, scd41, PowerSource::usb);
  startAlarm(console, clock, PowerSource::usb);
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

  // Nor does a reset power-cycle it, and it might have been powered down by
  // `shut_down`, in which case it ignores everything but this. The datasheet
  // allows it 30 ms, of which the driver waits 20. Harmless if it's awake.
  co_await scd41.wake_up();
  co_await picoro::sleep_for(ctx, std::chrono::milliseconds(20));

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
  startAlarm(console, clock, source);

  gpio_set_function(peripherals.ds3231_alarm_gpio, GPIO_FUNC_SIO);
  gpio_set_dir(peripherals.ds3231_alarm_gpio, GPIO_IN);
  gpio_pull_up(peripherals.ds3231_alarm_gpio);

  enum { alarm_bit = 0, vbus_bit = 1 };
  picoro::AwaitMux alarm_or_vbus_edge(ctx);
  // INT/SQW is open drain: it goes low when the alarm fires and stays low until
  // the flags are cleared over I2C. A level trigger is the honest reading of
  // that, and it fires the moment it is armed if the pin is already low, so an
  // alarm asserted before anybody was waiting -- during a reflash, say -- is
  // not lost.
  picoro::GPIOAwaitSource on_alarm(alarm_or_vbus_edge, alarm_bit,
                                   peripherals.ds3231_alarm_gpio, GPIO_IRQ_LEVEL_LOW);
  picoro::GPIOAwaitSource on_vbus(alarm_or_vbus_edge, vbus_bit, peripherals.vbus_sense_gpio,
                                  GPIO_IRQ_EDGE_FALL | GPIO_IRQ_EDGE_RISE);

  for (;;) {
    // colored_status_led_set_on_with_color(
    //     PICO_COLORED_STATUS_LED_COLOR_FROM_RGB(0x01, 0x00, 0x01));
    DS3231::Datetime now;
    const bool time_is_good = clock.readTime(&now);
    if (!time_is_good) {
      console.printf("ds3231: cannot read the time\n");
    } else {
      if (sensor_log_enabled) {
        console.printf("ds3231: %04d-%02d-%02d %02d:%02d:%02d UTC\n", now.year, now.month,
                       now.day, now.hour, now.minute, now.second);
      }
      show_local_time(timezone, display, now);
    }

    // On the tick, on battery, and only then: a periodic timer of its own would
    // keep the event loop from ever being idle, and there is nothing to learn
    // about a discharge curve while the thing is plugged in.
    //
    // Only the log needs the time, so a dead clock doesn't disable the warning
    // and the shutdown.
    if (currentPowerSource() == PowerSource::battery) {
      const vbat::Record record = vbat::measure(time_is_good ? unix_time(now) : 0);
      battery_monitor.add(record);
      if (simulated_battery_level) {
        battery_monitor.force(*simulated_battery_level);
        simulated_battery_level.reset();
      }

      if (battery_monitor.level() == battery::Level::empty) {
        co_await shut_down(ctx, console, scd41, clock, display, alarm_or_vbus_edge);
        source = PowerSource::usb;
        on_alarm.rearm();
        continue;
      }

      if (time_is_good && !vbat::append(record)) {
        console.printf("battery: cannot write the statistics to flash\n");
      }
    } else {
      battery_monitor.reset();
    }

    if (const bool low = battery_monitor.level() == battery::Level::low;
        low != display.low_battery) {
      console.printf("battery: %s\n", low ? "low" : "no longer low");
      display.low_battery = low;
      display.notifyOfUpdate();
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
    if (const int rc = co_await sht45.measure(&celsius, &humidity_percent)) {
      console.printf("sht45: cannot read measurement: error %d\n", rc);
    } else {
      if (sensor_log_enabled) {
        console.printf("sht45: %.1f C, %.1f%% RH\n", celsius, humidity_percent);
      }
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
      // INT/SQW is therefore still low, and re-arming the level below will
      // fire immediately. That retry is what we want -- the alternative is a
      // clock that has stopped -- but it needs pacing, or it runs as fast as
      // I2C allows.
      co_await picoro::sleep_for(ctx, std::chrono::seconds(1));
    }

    // colored_status_led_set_state(false);

    // The interrupt handler masked the level when it fired, since a level
    // cannot be acknowledged. Now that the alarm has been dealt with, put it
    // back.
    on_alarm.rearm();
    const std::uint32_t woke_by = co_await alarm_or_vbus_edge;
    if (woke_by & (1u << vbus_bit)) {
      console.printf("power: VBUS changed\n");
    }
  }
}

picoro::Coroutine<void> monitor_power(async_context_t* ctx, picoline::Console& console) {
  const unsigned red_led_pin = 13;
  gpio_set_function(red_led_pin, GPIO_FUNC_SIO);
  gpio_set_dir(red_led_pin, GPIO_OUT);
  // No initial state: the loop below runs its body before it first suspends,
  // and that sets the LED from the power source.

  picoro::AwaitMux vbus_edge(ctx);
  picoro::GPIOAwaitSource on_vbus(vbus_edge, 0, peripherals.vbus_sense_gpio,
                                  GPIO_IRQ_EDGE_FALL | GPIO_IRQ_EDGE_RISE);

  for (;; co_await vbus_edge) {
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

    const vbat::Record sample = vbat::measure(0);
    const float volts = battery::reported_volts(sample.mean);
    if (sensor_log_enabled) {
      console.printf("battery: %.3f V (mean code %.2f, sd %.2f, min %hu, max %hu)\n",
                     double(volts), double(sample.mean), double(sample.stddev), sample.min,
                     sample.max);
    }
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
  init_vbus_sense();
  if (!vbat::init()) {
    std::printf("the program image overlaps the battery statistics region; not logging\n");
  }

  // Claims a PIO state machine for the NeoPixel and powers it up. `display.cpp`
  // flashes it while the panel is being driven.
  // if (!status_led_init()) {
  //     std::printf("Failed to initialize the status LEDs\n");
  // }

  // Powering the NeoPixel down, since `status_led_init()` above -- which is
  // what used to drive its gate high -- is commented out for power
  // measurements. Two reasons this is not just an omission:
  //
  //   - Showing black is not the same as being off. The WS2812's controller
  //     draws its quiescent current, on the order of a milliamp, whenever it
  //     has power, and that is the same order as the whole dormant budget.
  //   - `status_led_deinit()` does drive the gate low, but then calls
  //     `gpio_deinit()`, which leaves it floating. For a gate, floating is
  //     undefined rather than off, so drive it and keep driving it.
  //
  // With the PIO never claimed, `colored_status_led_*` are no-ops, so the calls
  // in `display.cpp` are harmless if they come back before this does.
  gpio_init(PICO_DEFAULT_WS2812_POWER_PIN);
  gpio_put(PICO_DEFAULT_WS2812_POWER_PIN, false);
  gpio_set_dir(PICO_DEFAULT_WS2812_POWER_PIN, GPIO_OUT);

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

  // Not the wake pins: those are the ones with GPIO subscribers, and the event
  // loop already knows them.
  static const unsigned keep_alive_gpios[] = {
      peripherals.sht45_ds3231_scd41_bus.sda_gpio,
      peripherals.sht45_ds3231_scd41_bus.scl_gpio,
      peripherals.display.sck_gpio,
      peripherals.display.mosi_gpio,
      peripherals.display.chip_select_gpio,
      peripherals.display.data_command_gpio,
      peripherals.display.reset_gpio,
      peripherals.display.busy_gpio,
      peripherals.vbat_sense_gpio,
      PICO_DEFAULT_LED_PIN,
      PICO_DEFAULT_WS2812_PIN,
      PICO_DEFAULT_WS2812_POWER_PIN,
  };

  picoro::run_event_loop(ctx,
    picoro::EventLoopOptions{
      .keep_alive_gpios = keep_alive_gpios,
      .dormant_state_permitted = [] { return currentPowerSource() == PowerSource::battery; },
    }
    , display_server(console, eink, display)
    , monitor_sensors_and_clock(ctx, console, realtime_clock, timezone, display)
    , monitor_emphasis_button(ctx, console, store, timezone, display)
    , monitor_power(ctx, console)
    , monitor_font_button(ctx, console, store, timezone, display)
    );
}
