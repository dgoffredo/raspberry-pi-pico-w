// troubleshoot.cpp
//
// Standalone hardware diagnostic for the e-paper wiring. Replaces the normal
// `eink` firmware (see CMakeLists.txt) so it can drive the display pins
// directly without the event loop, the driver, or any coroutine machinery in
// the way -- nothing here can park on an await, which is exactly the failure
// this is meant to diagnose.
//
// The one thing to keep in mind while reading the output: the eInk Friend has
// no SPI read path (MISO never reaches the panel), so BUSY is the *only* signal
// that comes back. There is no chip ID, no status register, no temperature
// read. Every test below is either "what does BUSY do when I poke it" or "are
// the Pico's own pins wired to each other correctly".
//
// Second thing: BUSY rests with the Pico's internal pull-up, because the
// breakout stops driving it when ENABLE is low. So a disconnected or dead
// display reads BUSY = HIGH forever -- indistinguishable from "busy" unless you
// test whether anything is actually driving the pin. That is what `busy` does.

#include <hardware/gpio.h>
#include <hardware/spi.h>
#include <pico/stdlib.h>
#include <pico/time.h>
#include <tusb.h>

#include <cstdio>
#include <cstring>
#include <iterator>

namespace {

// Mirrors eink/peripherals.h. Transcribed rather than included so this
// diagnostic has no dependency on the driver headers and cannot fail to build
// for reasons unrelated to what it is testing.
constexpr unsigned kSck = 10;
constexpr unsigned kMosi = 11;
constexpr unsigned kCS = 6;
constexpr unsigned kDC = 7;
constexpr unsigned kReset = 8;
constexpr unsigned kBusy = 9;
constexpr unsigned kEnable = 12;
spi_inst_t* const kSpi = spi1;

// Spare GPIO used as the probe input by `map`. Free per peripherals.h; change
// it if you'd rather use another (2-5, 16, 17, 20, 21, 26-28 are also unused).
constexpr unsigned kProbe = 13;

struct PinInfo {
  unsigned gpio;
  const char* name;
  const char* role;
};

const PinInfo kPins[] = {
    {kCS, "CS", "output, idle HIGH (deasserted)"},
    {kDC, "DC", "output, HIGH = data, LOW = command"},
    {kReset, "RESET", "output, active LOW"},
    {kBusy, "BUSY", "input from panel, HIGH = busy"},
    {kSck, "SCK", "SPI1 clock"},
    {kMosi, "MOSI", "SPI1 data to panel"},
    {kEnable, "ENABLE", "output, HIGH = breakout regulator on"},
};

// ---------------------------------------------------------------- pin setup

// True once configurePins() has run. Boot no longer calls it -- see main() --
// so the tests that need the whole pin set have to ask for it themselves.
bool g_pins_configured = false;

// The minimal boot configuration for bench measurement: power the breakout and
// then keep out of the way. Nothing else is driven, and no test runs, so a
// meter on the regulated rail sees a quiet board.
//
// ENABLE ends up high whether or not its wire is connected -- the eInk Friend
// pulls EN up on its own, which is what powers the board when the pin is left
// floating. Driving it high and enabling the internal pull-up covers both the
// wired and the unwired case.
//
// RESET is active low, so high means "not held in reset". Worth asserting
// explicitly: a controller pinned in reset draws differently from one running.
void configurePowerOnly() {
  gpio_init(kEnable);
  gpio_pull_up(kEnable);
  gpio_put(kEnable, 1);
  gpio_set_dir(kEnable, GPIO_OUT);

  gpio_init(kReset);
  gpio_pull_up(kReset);
  gpio_put(kReset, 1);
  gpio_set_dir(kReset, GPIO_OUT);
}

// The resting configuration, matching what EPD::begin() leaves behind.
void configurePins() {
  g_pins_configured = true;
  spi_init(kSpi, 1000 * 1000);
  gpio_set_function(kSck, GPIO_FUNC_SPI);
  gpio_set_function(kMosi, GPIO_FUNC_SPI);

  gpio_init(kCS);
  gpio_put(kCS, 1);
  gpio_set_dir(kCS, GPIO_OUT);

  gpio_init(kDC);
  gpio_put(kDC, 1);
  gpio_set_dir(kDC, GPIO_OUT);

  gpio_init(kReset);
  gpio_put(kReset, 1);
  gpio_set_dir(kReset, GPIO_OUT);

  gpio_init(kBusy);
  gpio_set_dir(kBusy, GPIO_IN);
  gpio_pull_up(kBusy);

  gpio_init(kEnable);
  gpio_put(kEnable, 1);
  gpio_set_dir(kEnable, GPIO_OUT);
}

// Bring the full pin set up on first use. ENABLE and RESET keep the levels
// configurePowerOnly() gave them, so this does not disturb a measurement in
// progress; it only adds CS, DC, SCK, MOSI and BUSY.
void ensureConfigured() {
  if (!g_pins_configured) {
    std::printf("  (configuring the remaining display pins first)\n");
    configurePins();
  }
}

// ------------------------------------------------------------------- probes

enum class Drive { floating, driven_high, driven_low, indeterminate };

// Is anything actually driving `pin`? Toggle the internal pull and see whether
// the pin follows it. The panel drives BUSY push-pull, so it overrides a ~50k
// pull trivially; a pin nobody is driving just follows.
Drive probeDrive(unsigned pin) {
  const bool was_out = gpio_is_dir_out(pin);
  gpio_set_dir(pin, GPIO_IN);

  gpio_pull_up(pin);
  busy_wait_us(500);
  const bool up = gpio_get(pin);

  gpio_pull_down(pin);
  busy_wait_us(500);
  const bool down = gpio_get(pin);

  gpio_pull_up(pin);
  if (was_out) {
    gpio_set_dir(pin, GPIO_OUT);
  }

  if (up && !down) return Drive::floating;
  if (up && down) return Drive::driven_high;
  if (!up && !down) return Drive::driven_low;
  return Drive::indeterminate;
}

const char* describe(Drive d) {
  switch (d) {
    case Drive::floating: return "FLOATING (nothing driving it)";
    case Drive::driven_high: return "driven HIGH";
    case Drive::driven_low: return "driven LOW";
    default: break;
  }
  return "indeterminate (inverted response -- suspect a short)";
}

// Watch BUSY for `ms`, printing every level change. Returns the transition
// count. Uses busy_wait so nothing can suspend underneath us.
int traceBusy(unsigned ms) {
  const absolute_time_t start = get_absolute_time();
  bool last = gpio_get(kBusy);
  std::printf("      t=0ms BUSY=%d\n", int(last));

  int transitions = 0;
  for (;;) {
    const int64_t elapsed_ms = absolute_time_diff_us(start, get_absolute_time()) / 1000;
    if (elapsed_ms >= int64_t(ms)) {
      break;
    }
    const bool now = gpio_get(kBusy);
    if (now != last) {
      std::printf("      t=%lldms BUSY %d -> %d\n", (long long)elapsed_ms, int(last), int(now));
      last = now;
      ++transitions;
    }
    busy_wait_us(200);
  }

  std::printf("      t=%ums BUSY=%d (end), %d transition(s)\n", ms, int(gpio_get(kBusy)),
              transitions);
  return transitions;
}

void sendCommand(uint8_t command) {
  gpio_put(kDC, 0);  // command
  gpio_put(kCS, 0);
  spi_write_blocking(kSpi, &command, 1);
  gpio_put(kCS, 1);
  gpio_put(kDC, 1);
}

// -------------------------------------------------------------------- tests

void testPins() {
  std::printf("  pin map (from eink/peripherals.h)\n");
  for (const PinInfo& pin : kPins) {
    std::printf("    GPIO %-2u  %-7s %s\n", pin.gpio, pin.name, pin.role);
  }
  std::printf("    SPI1, 1 MHz. No MISO: the panel cannot talk back except via BUSY.\n");
}

void testState() {
  std::printf("  current output levels\n");
  std::printf("    pins: %s\n",
              g_pins_configured ? "fully configured" : "power-only (ENABLE and RESET, boot default)");
  std::printf("    ENABLE=%d  RESET=%d  CS=%d  DC=%d\n", gpio_get(kEnable), gpio_get(kReset),
              gpio_get(kCS), gpio_get(kDC));
  std::printf("    BUSY reads %d\n", gpio_get(kBusy));
  if (!gpio_get(kEnable)) {
    std::printf("    NOTE: ENABLE is LOW, so the breakout is unpowered and BUSY means nothing.\n");
  }
}

void testBusy() {
  std::printf("  is anything driving BUSY?\n");
  ensureConfigured();
  if (!gpio_get(kEnable)) {
    std::printf("    ENABLE is LOW; raising it first so the panel can drive the pin.\n");
    gpio_put(kEnable, 1);
    sleep_ms(50);
  }

  const Drive d = probeDrive(kBusy);
  std::printf("    BUSY is %s\n", describe(d));

  switch (d) {
    case Drive::floating:
      std::printf("    => The panel is NOT driving BUSY. Either the breakout has no power,\n");
      std::printf("       the BUSY wire is not connected, or the board is dead. Check for\n");
      std::printf("       3.3V at the breakout before suspecting anything else.\n");
      std::printf("       This is also what makes the normal firmware appear to hang: the\n");
      std::printf("       internal pull-up holds BUSY high and the falling edge never comes.\n");
      break;
    case Drive::driven_low:
      std::printf("    => The panel is alive and idle. Power, ground and the BUSY wire are\n");
      std::printf("       all good. Look at SCK / MOSI / CS / DC next -- try `swreset`.\n");
      break;
    case Drive::driven_high:
      std::printf("    => Something holds BUSY high. The panel is powered but stuck busy,\n");
      std::printf("       or BUSY is shorted to 3.3V. Try `reset`, then `shorts`.\n");
      break;
    default:
      std::printf("    => Nonsense reading. Run `shorts`.\n");
      break;
  }
}

void testReset() {
  std::printf("  hardware reset, watching BUSY\n");
  ensureConfigured();
  gpio_put(kEnable, 1);
  sleep_ms(10);

  gpio_put(kReset, 1);
  sleep_ms(10);
  gpio_put(kReset, 0);
  sleep_ms(10);
  gpio_put(kReset, 1);

  const int transitions = traceBusy(400);
  if (transitions == 0) {
    std::printf("    => BUSY never moved. The controller is not responding to RESET.\n");
    std::printf("       Suspect power, ground, the RESET wire, or the BUSY wire.\n");
  } else {
    std::printf("    => BUSY responded, so power, ground, RESET and BUSY are all wired\n");
    std::printf("       correctly and the controller is executing. Any remaining fault is\n");
    std::printf("       in SCK / MOSI / CS / DC -- run `swreset`.\n");
  }
}

void testSoftwareReset() {
  std::printf("  SPI software reset (0x12), watching BUSY\n");
  std::printf("    This is the end-to-end test: it exercises CS, DC, SCK and MOSI together.\n");
  ensureConfigured();
  gpio_put(kEnable, 1);
  sleep_ms(10);

  // Bring the controller up first, so it is in a state to accept the command.
  gpio_put(kReset, 1);
  sleep_ms(10);
  gpio_put(kReset, 0);
  sleep_ms(10);
  gpio_put(kReset, 1);
  sleep_ms(100);

  if (gpio_get(kBusy)) {
    std::printf("    BUSY is high before we start; waiting up to 1s for it to settle.\n");
    for (int i = 0; i < 1000 && gpio_get(kBusy); ++i) {
      sleep_ms(1);
    }
  }

  sendCommand(0x12);  // SSD1680_SW_RESET
  const int transitions = traceBusy(400);

  if (transitions == 0) {
    std::printf("    => The controller ignored the command. If `reset` DID produce a BUSY\n");
    std::printf("       pulse, the fault is specifically in SCK / MOSI / CS / DC -- one of\n");
    std::printf("       those four is on the wrong pin, loose, or shorted. Run `shorts`.\n");
  } else {
    std::printf("    => The panel accepted an SPI command and went busy. All seven signals\n");
    std::printf("       are wired correctly. The display hardware is fine; the problem is\n");
    std::printf("       in the firmware's init sequence or waveform, not the wiring.\n");
  }
}

void testShorts() {
  std::printf("  pin-to-pin short scan\n");
  ensureConfigured();
  std::printf("    Powering the breakout down first so it cannot fight the test.\n");
  gpio_put(kEnable, 0);
  sleep_ms(100);

  // Take the signal pins back to plain SIO input so we can drive them
  // individually. ENABLE is deliberately NOT re-initialized: gpio_init() would
  // reset it to a floating input, the breakout's own pull-up would bring the
  // regulator straight back up, and every reading below would then be taken
  // against live level shifters.
  for (const PinInfo& pin : kPins) {
    if (pin.gpio == kEnable) {
      continue;
    }
    gpio_set_function(pin.gpio, GPIO_FUNC_SIO);
    gpio_init(pin.gpio);
    gpio_set_dir(pin.gpio, GPIO_IN);
  }
  gpio_put(kEnable, 0);  // reassert, in case anything above disturbed it
  sleep_ms(50);

  int faults = 0;

  // A pin that will not follow its own pull is tied to something. Reported but
  // not counted as a fault: the breakout's level shifters and the panel's own
  // input structures can hold a line even unpowered, so this is a hint to read
  // alongside the short scan, not a verdict.
  for (const PinInfo& pin : kPins) {
    if (pin.gpio == kEnable) {
      continue;
    }
    const Drive d = probeDrive(pin.gpio);
    if (d != Drive::floating) {
      std::printf("    held: %s (GPIO %u) is %s (may just be the level shifter)\n", pin.name,
                  pin.gpio, describe(d));
    }
  }

  // Drive each pin in turn and see whether another pin follows it *both* ways.
  // Requiring agreement in both directions is what makes this trustworthy: a
  // line merely held high by a shifter follows the high test but fails the low
  // one, whereas a real short -- a piece of metal -- follows both.
  for (const PinInfo& driver : kPins) {
    if (driver.gpio == kEnable) {
      continue;
    }

    for (const PinInfo& other : kPins) {
      if (other.gpio != driver.gpio && other.gpio != kEnable) {
        gpio_set_dir(other.gpio, GPIO_IN);
        gpio_pull_down(other.gpio);
      }
    }
    gpio_put(driver.gpio, 1);
    gpio_set_dir(driver.gpio, GPIO_OUT);
    busy_wait_us(500);

    bool followed_high[std::size(kPins)] = {};
    for (std::size_t i = 0; i < std::size(kPins); ++i) {
      const PinInfo& other = kPins[i];
      followed_high[i] =
          other.gpio != driver.gpio && other.gpio != kEnable && gpio_get(other.gpio);
    }

    for (const PinInfo& other : kPins) {
      if (other.gpio != driver.gpio && other.gpio != kEnable) {
        gpio_pull_up(other.gpio);
      }
    }
    gpio_put(driver.gpio, 0);
    busy_wait_us(500);

    for (std::size_t i = 0; i < std::size(kPins); ++i) {
      const PinInfo& other = kPins[i];
      const bool followed_low =
          other.gpio != driver.gpio && other.gpio != kEnable && !gpio_get(other.gpio);
      if (followed_high[i] && followed_low) {
        std::printf("    SHORT: %s (GPIO %u) and %s (GPIO %u) are connected\n", driver.name,
                    driver.gpio, other.name, other.gpio);
        ++faults;
      }
    }

    gpio_set_dir(driver.gpio, GPIO_IN);
    gpio_pull_up(driver.gpio);
  }

  if (faults == 0) {
    std::printf("    => No shorts between the display GPIOs.\n");
    std::printf("       Note this cannot see a wire landing on the WRONG panel pin -- only\n");
    std::printf("       Pico pins touching each other.\n");
  } else {
    std::printf("    => %d short(s) above, confirmed in both directions. Fix those first.\n",
                faults);
  }

  configurePins();
  std::printf("    Pins restored to their normal configuration.\n");
}

// ------------------------------------------------------- permutation search

// Count BUSY-style transitions on an arbitrary pin, silently.
int countTransitions(unsigned pin, unsigned ms) {
  const absolute_time_t start = get_absolute_time();
  bool last = gpio_get(pin);
  int transitions = 0;
  while (absolute_time_diff_us(start, get_absolute_time()) / 1000 < int64_t(ms)) {
    const bool now = gpio_get(pin);
    if (now != last) {
      last = now;
      ++transitions;
    }
    busy_wait_us(200);
  }
  return transitions;
}

// Park every display pin high-impedance with no pull, so that only the pins a
// trial explicitly claims can influence anything. Leaving the real ENABLE
// floating is deliberate: the breakout's own pull-up will bring the regulator
// up, which is what makes the enable_pin == -1 pass worth trying first.
void floatAllPins() {
  for (const PinInfo& pin : kPins) {
    gpio_set_function(pin.gpio, GPIO_FUNC_SIO);
    gpio_init(pin.gpio);
    gpio_set_dir(pin.gpio, GPIO_IN);
    gpio_disable_pulls(pin.gpio);
  }
}

// One trial: assume `reset_pin` is RESET and `busy_pin` is BUSY (and, if given,
// that `enable_pin` is ENABLE). Pulse reset and see whether busy responds.
int trialReset(int enable_pin, unsigned reset_pin, unsigned busy_pin) {
  floatAllPins();

  gpio_pull_up(busy_pin);
  if (enable_pin >= 0) {
    gpio_put(unsigned(enable_pin), 1);
    gpio_set_dir(unsigned(enable_pin), GPIO_OUT);
  }
  sleep_ms(60);

  gpio_put(reset_pin, 1);
  gpio_set_dir(reset_pin, GPIO_OUT);
  sleep_ms(5);
  gpio_put(reset_pin, 0);
  sleep_ms(10);
  gpio_put(reset_pin, 1);

  return countTransitions(busy_pin, 300);
}

// Clock one byte out by hand, so the search isn't restricted to pins the SPI
// peripheral can reach. Mode 0, MSB first, DC low for a command.
void bitBangCommand(unsigned cs, unsigned dc, unsigned sck, unsigned mosi, uint8_t command) {
  gpio_put(dc, 0);
  gpio_put(cs, 0);
  busy_wait_us(2);
  for (int bit = 7; bit >= 0; --bit) {
    gpio_put(mosi, (command >> bit) & 1);
    busy_wait_us(2);
    gpio_put(sck, 1);
    busy_wait_us(2);
    gpio_put(sck, 0);
  }
  busy_wait_us(2);
  gpio_put(cs, 1);
  gpio_put(dc, 1);
}

void testSearch() {
  std::printf("  wiring permutation search\n");
  std::printf("    Assumes the wires are intact but land on different pins than\n");
  std::printf("    peripherals.h claims. Searches for an assignment that makes the panel\n");
  std::printf("    answer. Needs no physical access. Takes a couple of minutes.\n\n");
  stdio_flush();

  const std::size_t n = std::size(kPins);
  int found_reset = -1, found_busy = -1, found_enable = -1;

  // Phase 1: find RESET and BUSY. First with ENABLE left floating (the breakout
  // pull-up powers it), then driving each candidate explicitly.
  for (int pass = 0; pass < 2 && found_busy < 0; ++pass) {
    std::printf("    phase 1, pass %d: ENABLE %s\n", pass + 1,
                pass == 0 ? "left floating" : "driven explicitly");
    stdio_flush();

    for (std::size_t bi = 0; bi < n && found_busy < 0; ++bi) {
      for (std::size_t ri = 0; ri < n && found_busy < 0; ++ri) {
        if (ri == bi) {
          continue;
        }
        for (std::size_t ei = 0; ei < n; ++ei) {
          if (pass == 0 && ei != 0) {
            break;  // enable is not a variable on the first pass
          }
          if (pass == 1 && (ei == bi || ei == ri)) {
            continue;
          }
          const int enable = pass == 0 ? -1 : int(kPins[ei].gpio);

          if (trialReset(enable, kPins[ri].gpio, kPins[bi].gpio) == 0) {
            continue;
          }
          // Confirm: noise on a floating input can fake one transition.
          int confirmations = 0;
          for (int k = 0; k < 3; ++k) {
            if (trialReset(enable, kPins[ri].gpio, kPins[bi].gpio) > 0) {
              ++confirmations;
            }
          }
          if (confirmations < 3) {
            continue;
          }

          found_reset = int(kPins[ri].gpio);
          found_busy = int(kPins[bi].gpio);
          found_enable = enable;
          std::printf("    HIT: RESET=GPIO %d  BUSY=GPIO %d  ENABLE=%s\n", found_reset,
                      found_busy,
                      enable < 0 ? "floating (breakout pull-up)" : "see below");
          if (enable >= 0) {
            std::printf("         ENABLE=GPIO %d\n", enable);
          }
          stdio_flush();
          break;
        }
      }
    }
  }

  if (found_busy < 0) {
    floatAllPins();
    configurePins();
    std::printf("\n    => No assignment of RESET and BUSY produced a response.\n");
    std::printf("       That rules OUT a simple mislabelling: if every wire were intact and\n");
    std::printf("       merely on the wrong pin, one of these %u combinations would have\n",
                unsigned(n * (n - 1) * (n - 1)));
    std::printf("       answered. What's left is a severed wire, no power reaching the\n");
    std::printf("       breakout, or a dead board.\n");
    return;
  }

  // Phase 2: the four remaining pins are some permutation of CS, DC, SCK, MOSI.
  std::printf("\n    phase 2: identifying CS / DC / SCK / MOSI among the rest\n");
  stdio_flush();

  unsigned rest[8];
  std::size_t rest_count = 0;
  for (const PinInfo& pin : kPins) {
    if (int(pin.gpio) != found_reset && int(pin.gpio) != found_busy &&
        int(pin.gpio) != found_enable) {
      rest[rest_count++] = pin.gpio;
    }
  }

  bool solved = false;
  for (std::size_t a = 0; a < rest_count && !solved; ++a) {
    for (std::size_t b = 0; b < rest_count && !solved; ++b) {
      for (std::size_t c = 0; c < rest_count && !solved; ++c) {
        for (std::size_t d = 0; d < rest_count && !solved; ++d) {
          if (a == b || a == c || a == d || b == c || b == d || c == d) {
            continue;
          }
          const unsigned cs = rest[a], dc = rest[b], sck = rest[c], mosi = rest[d];

          // Bring the controller up using what phase 1 established.
          floatAllPins();
          gpio_pull_up(unsigned(found_busy));
          if (found_enable >= 0) {
            gpio_put(unsigned(found_enable), 1);
            gpio_set_dir(unsigned(found_enable), GPIO_OUT);
          }
          for (unsigned pin : {cs, dc, sck, mosi}) {
            gpio_put(pin, pin == cs || pin == dc);  // CS and DC idle high
            gpio_set_dir(pin, GPIO_OUT);
          }
          sleep_ms(60);
          gpio_put(unsigned(found_reset), 1);
          gpio_set_dir(unsigned(found_reset), GPIO_OUT);
          sleep_ms(5);
          gpio_put(unsigned(found_reset), 0);
          sleep_ms(10);
          gpio_put(unsigned(found_reset), 1);
          sleep_ms(150);

          bitBangCommand(cs, dc, sck, mosi, 0x12);  // SW_RESET
          if (countTransitions(unsigned(found_busy), 300) > 0) {
            std::printf("    HIT: CS=GPIO %u  DC=GPIO %u  SCK=GPIO %u  MOSI=GPIO %u\n", cs, dc,
                        sck, mosi);
            solved = true;
          }
        }
      }
    }
  }

  floatAllPins();
  configurePins();

  if (!solved) {
    std::printf("\n    => RESET and BUSY were found, so the panel is alive and those two\n");
    std::printf("       wires are good -- but no arrangement of the remaining four made it\n");
    std::printf("       accept a command. One of CS / DC / SCK / MOSI is severed.\n");
  } else {
    std::printf("\n    => Solved. Update peripherals.h with the assignment above.\n");
  }
}

// Every GPIO a display wire could plausibly have landed on. Excludes 0 and 1
// (the DS3231/SHT30 bus, left alone) and 23-25/29 (CYW43). A mislabelled header
// most often means the whole strip sits one row over, which puts signals on
// pins the narrow search never considers -- that is what this is for.
const unsigned kWideCandidates[] = {2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12,
                                    13, 14, 15, 16, 17, 20, 21, 22, 26, 27, 28};

void floatWide() {
  for (unsigned pin : kWideCandidates) {
    gpio_set_function(pin, GPIO_FUNC_SIO);
    gpio_init(pin);
    gpio_set_dir(pin, GPIO_IN);
    gpio_disable_pulls(pin);
  }
}

int trialResetWide(unsigned reset_pin, unsigned busy_pin) {
  floatWide();
  gpio_pull_up(busy_pin);
  sleep_ms(50);

  gpio_put(reset_pin, 1);
  gpio_set_dir(reset_pin, GPIO_OUT);
  sleep_ms(5);
  gpio_put(reset_pin, 0);
  sleep_ms(10);
  gpio_put(reset_pin, 1);

  return countTransitions(busy_pin, 250);
}

// Phase 1 only, across every candidate pin. ENABLE is left floating throughout:
// the breakout's own pull-up brings its regulator up, so enable does not need to
// be a search variable -- which is what keeps this to minutes instead of hours.
void testSearchWide() {
  const std::size_t n = std::size(kWideCandidates);
  std::printf("  wide search: RESET and BUSY across all %u usable GPIOs\n", unsigned(n));
  std::printf("    ENABLE left floating (breakout pull-up powers it).\n");
  std::printf("    %u combinations, roughly three minutes.\n\n", unsigned(n * (n - 1)));
  stdio_flush();

  int hits = 0;
  for (std::size_t bi = 0; bi < n; ++bi) {
    std::printf("    BUSY candidate GPIO %u ...\n", kWideCandidates[bi]);
    stdio_flush();

    for (std::size_t ri = 0; ri < n; ++ri) {
      if (ri == bi) {
        continue;
      }
      if (trialResetWide(kWideCandidates[ri], kWideCandidates[bi]) == 0) {
        continue;
      }
      int confirmations = 0;
      for (int k = 0; k < 3; ++k) {
        if (trialResetWide(kWideCandidates[ri], kWideCandidates[bi]) > 0) {
          ++confirmations;
        }
      }
      if (confirmations < 3) {
        continue;
      }

      const int shift = int(kWideCandidates[ri]) - int(kReset);
      std::printf("    HIT: RESET=GPIO %u  BUSY=GPIO %u", kWideCandidates[ri],
                  kWideCandidates[bi]);
      if (int(kWideCandidates[bi]) - int(kBusy) == shift) {
        std::printf("   <- consistent with the whole strip shifted by %+d", shift);
      }
      std::printf("\n");
      stdio_flush();
      ++hits;
    }
  }

  floatWide();
  configurePins();

  if (hits == 0) {
    std::printf("\n    => Nothing anywhere. No pin pulses another pin on this board, which\n");
    std::printf("       means no wire is carrying a reset to a live controller. Mislabelling\n");
    std::printf("       is now ruled out in every form. It is a broken connection, no power\n");
    std::printf("       at the breakout, or a dead board.\n");
  } else {
    std::printf("\n    => %d hit(s). If a shift was noted, apply the same offset to every\n", hits);
    std::printf("       pin in peripherals.h and retest with the normal firmware.\n");
  }
}

// Identify which display GPIO (if any) the probe wire is currently touching.
// Returns a bitmask over kPins. Confirms in both directions, so a line merely
// held by a level shifter doesn't register.
unsigned probeMatches() {
  unsigned mask = 0;
  for (std::size_t i = 0; i < std::size(kPins); ++i) {
    // Drive the candidate high, everything else low.
    for (const PinInfo& pin : kPins) {
      gpio_put(pin.gpio, pin.gpio == kPins[i].gpio);
      gpio_set_dir(pin.gpio, GPIO_OUT);
    }
    gpio_pull_down(kProbe);
    busy_wait_us(300);
    const bool high = gpio_get(kProbe);

    // And the inverse.
    for (const PinInfo& pin : kPins) {
      gpio_put(pin.gpio, pin.gpio != kPins[i].gpio);
    }
    gpio_pull_up(kProbe);
    busy_wait_us(300);
    const bool low = !gpio_get(kProbe);

    if (high && low) {
      mask |= 1u << i;
    }
  }
  return mask;
}

// Turn the Pico into a labelling continuity tester. Touch the probe wire to a
// header pin and it names the signal on the other end -- which answers
// "mislabelled header", "wrong wire soldered" and "broken wire" all at once,
// without needing to read a meter and cross-reference a pinout by hand.
void testMap() {
  std::printf("  header pin mapper\n");
  ensureConfigured();
  std::printf("    Connect a jumper from GPIO %u to the header pin you want to identify.\n",
              kProbe);
  std::printf("    Touch each header pin in turn; the name below is what it actually\n");
  std::printf("    reaches on the Pico. Press any key to stop.\n\n");

  gpio_put(kEnable, 0);  // keep the breakout out of it
  sleep_ms(50);

  for (const PinInfo& pin : kPins) {
    gpio_set_function(pin.gpio, GPIO_FUNC_SIO);
    gpio_init(pin.gpio);
    gpio_put(pin.gpio, 0);
    gpio_set_dir(pin.gpio, GPIO_OUT);
  }
  gpio_init(kProbe);
  gpio_set_dir(kProbe, GPIO_IN);
  gpio_pull_down(kProbe);

  unsigned last = 0xFFFFFFFF;
  for (;;) {
    if (getchar_timeout_us(0) != PICO_ERROR_TIMEOUT) {
      break;
    }

    const unsigned mask = probeMatches();
    if (mask != last) {
      if (mask == 0) {
        std::printf("    -- nothing connected (open, or probing a GND/3V3 pin)\n");
      } else {
        std::printf("    ->");
        for (std::size_t i = 0; i < std::size(kPins); ++i) {
          if (mask & (1u << i)) {
            std::printf(" %s (GPIO %u)", kPins[i].name, kPins[i].gpio);
          }
        }
        if (mask & (mask - 1)) {
          std::printf("   [multiple! these are shorted together]");
        }
        std::printf("\n");
      }
      stdio_flush();
      last = mask;
    }
    sleep_ms(100);
  }

  configurePins();
  std::printf("\n    Stopped. Pins restored.\n");
}

void testWatch() {
  std::printf("  watching BUSY for 5 seconds\n");
  ensureConfigured();
  traceBusy(5000);
}

void runAll() {
  std::printf("\n== pins ==\n");
  testPins();
  std::printf("\n== state ==\n");
  testState();
  std::printf("\n== busy ==\n");
  testBusy();
  std::printf("\n== reset ==\n");
  testReset();
  std::printf("\n== swreset ==\n");
  testSoftwareReset();
  std::printf("\nRun `shorts` if any of the above pointed at the wiring.\n");
}

// ---------------------------------------------------------------- interface

void printHelp() {
  std::printf(
      "  all      run pins, state, busy, reset and swreset in order\n"
      "  pins     print the pin map\n"
      "  state    print current pin levels\n"
      "  busy     is anything driving BUSY? (start here)\n"
      "  reset    pulse RESET and watch BUSY\n"
      "  swreset  send SPI soft reset and watch BUSY (tests CS/DC/SCK/MOSI)\n"
      "  shorts   scan for shorted or stuck pins (powers the breakout down)\n"
      "  map      identify which signal a header pin reaches, via a probe wire\n"
      "  search   brute-force the pin assignment; no physical access needed\n"
      "  wide     like search, but across every usable GPIO (catches a shifted header)\n"
      "  watch    sample BUSY for 5 seconds\n"
      "  on/off   drive ENABLE high or low\n"
      "  power    return to the boot state: powered and otherwise quiet\n"
      "  float    release every display pin, so nothing can back-feed the breakout\n"
      "  help     this list\n");
}

bool readLine(char* buffer, std::size_t capacity) {
  std::size_t filled = 0;
  for (;;) {
    const int c = getchar_timeout_us(1000);
    if (c == PICO_ERROR_TIMEOUT) {
      continue;
    }
    if (c == '\r' || c == '\n') {
      std::printf("\n");
      stdio_flush();
      buffer[filled] = '\0';
      return true;
    }
    if ((c == 0x08 || c == 0x7f) && filled > 0) {
      --filled;
      std::printf("\b \b");
      stdio_flush();
      continue;
    }
    if (c >= 0x20 && c < 0x7f && filled + 1 < capacity) {
      buffer[filled++] = char(c);
      std::putchar(c);
      stdio_flush();
    }
  }
}

void dispatch(const char* line) {
  if (line[0] == '\0') {
    return;
  }
  if (!std::strcmp(line, "all")) {
    runAll();
  } else if (!std::strcmp(line, "pins")) {
    testPins();
  } else if (!std::strcmp(line, "state")) {
    testState();
  } else if (!std::strcmp(line, "busy")) {
    testBusy();
  } else if (!std::strcmp(line, "reset")) {
    testReset();
  } else if (!std::strcmp(line, "swreset")) {
    testSoftwareReset();
  } else if (!std::strcmp(line, "shorts")) {
    testShorts();
  } else if (!std::strcmp(line, "wide")) {
    testSearchWide();
  } else if (!std::strcmp(line, "search")) {
    testSearch();
  } else if (!std::strcmp(line, "map")) {
    testMap();
  } else if (!std::strcmp(line, "watch")) {
    testWatch();
  } else if (!std::strcmp(line, "on")) {
    gpio_put(kEnable, 1);
    std::printf("  ENABLE high (breakout powered)\n");
  } else if (!std::strcmp(line, "off")) {
    gpio_put(kEnable, 0);
    std::printf("  ENABLE low (breakout unpowered)\n");
  } else if (!std::strcmp(line, "float")) {
    floatAllPins();
    g_pins_configured = false;
    std::printf("  every display pin is now input, no pull -- including RESET and ENABLE.\n");
    std::printf("  Nothing from the Pico can back-feed the breakout through an input clamp\n");
    std::printf("  diode, so a rail that still shows voltage is being driven by the board\n");
    std::printf("  itself. (The breakout's own EN pull-up still powers it.)\n");
  } else if (!std::strcmp(line, "power")) {
    configurePowerOnly();
    g_pins_configured = false;
    std::printf("  back to the boot state: ENABLE high, RESET deasserted, nothing else\n");
    std::printf("  driven. Note this does not un-configure pins a previous test set up;\n");
    std::printf("  power-cycle if you want a genuinely clean board.\n");
  } else if (!std::strcmp(line, "help")) {
    printHelp();
  } else {
    std::printf("  unrecognized; try \"help\"\n");
  }
}

}  // namespace

int main() {
  // Power the breakout before anything else, and in particular before waiting
  // on the terminal: the rail should come up on a bare USB charger, so the Pico
  // can sit powered on the bench with a meter on it and no host attached.
  configurePowerOnly();

  stdio_init_all();

  // Wait indefinitely for the terminal: this program exists to be watched, and
  // there is nothing useful to do before someone is looking.
  while (!tud_cdc_connected()) {
    sleep_ms(100);
  }
  sleep_ms(200);

  std::printf("\n\ne-paper wiring diagnostic\n");
  std::printf("=========================\n\n");
  std::printf("Boot state: ENABLE driven high AND pulled up, RESET deasserted, nothing else\n");
  std::printf("touched. No test runs on boot -- the board is powered and quiet so you can put\n");
  std::printf("a meter on the regulated rail. ENABLE is high whether or not its wire is\n");
  std::printf("connected, since the eInk Friend pulls EN up by itself.\n\n");
  std::printf("BUSY is the only signal the panel can send back -- there is no MISO on the\n");
  std::printf("eInk Friend. BUSY rests with the Pico's internal pull-up, so a disconnected\n");
  std::printf("or dead display reads HIGH forever, which is why the normal firmware appears\n");
  std::printf("to hang rather than to fail.\n");
  stdio_flush();

  std::printf("\nType `all` for the old boot sequence, `help` for individual tests.\n");
  for (;;) {
    std::printf("\ntroubleshoot> ");
    stdio_flush();
    char line[64];
    if (readLine(line, sizeof line)) {
      dispatch(line);
      stdio_flush();
    }
  }
}
