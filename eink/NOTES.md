# Shorts
Run `shorts` if any of the above pointed at the wiring.

Type `help` for individual tests.

troubleshoot> shorts
  pin-to-pin short scan
    Powering the breakout down first so it cannot fight the test.
    STUCK: CS (GPIO 6) is driven HIGH with the breakout unpowered
    STUCK: DC (GPIO 7) is driven HIGH with the breakout unpowered
    STUCK: RESET (GPIO 8) is driven HIGH with the breakout unpowered
    STUCK: BUSY (GPIO 9) is driven HIGH with the breakout unpowered
    STUCK: SCK (GPIO 10) is driven HIGH with the breakout unpowered
    STUCK: MOSI (GPIO 11) is driven HIGH with the breakout unpowered
    STUCK: ENABLE (GPIO 12) is driven HIGH with the breakout unpowered
    SHORT: CS (GPIO 6) and DC (GPIO 7) are connected
    SHORT: CS (GPIO 6) and RESET (GPIO 8) are connected
    SHORT: CS (GPIO 6) and BUSY (GPIO 9) are connected
    SHORT: CS (GPIO 6) and SCK (GPIO 10) are connected
    SHORT: CS (GPIO 6) and MOSI (GPIO 11) are connected
    SHORT: CS (GPIO 6) and ENABLE (GPIO 12) are connected
    SHORT: DC (GPIO 7) and CS (GPIO 6) are connected
    SHORT: DC (GPIO 7) and RESET (GPIO 8) are connected
    SHORT: DC (GPIO 7) and BUSY (GPIO 9) are connected
    SHORT: DC (GPIO 7) and SCK (GPIO 10) are connected
    SHORT: DC (GPIO 7) and MOSI (GPIO 11) are connected
    SHORT: DC (GPIO 7) and ENABLE (GPIO 12) are connected
    SHORT: RESET (GPIO 8) and CS (GPIO 6) are connected
    SHORT: RESET (GPIO 8) and SCK (GPIO 10) are connected
    SHORT: RESET (GPIO 8) and MOSI (GPIO 11) are connected
    SHORT: RESET (GPIO 8) and ENABLE (GPIO 12) are connected
    SHORT: BUSY (GPIO 9) and CS (GPIO 6) are connected
    SHORT: BUSY (GPIO 9) and SCK (GPIO 10) are connected
    SHORT: BUSY (GPIO 9) and MOSI (GPIO 11) are connected
    SHORT: BUSY (GPIO 9) and ENABLE (GPIO 12) are connected
    SHORT: SCK (GPIO 10) and CS (GPIO 6) are connected
    SHORT: SCK (GPIO 10) and MOSI (GPIO 11) are connected
    SHORT: SCK (GPIO 10) and ENABLE (GPIO 12) are connected
    SHORT: MOSI (GPIO 11) and CS (GPIO 6) are connected
    SHORT: MOSI (GPIO 11) and ENABLE (GPIO 12) are connected
    SHORT: ENABLE (GPIO 12) and CS (GPIO 6) are connected
    => 33 fault(s) above. Fix those before anything else.
    Pins restored to their normal configuration.


# Pauses
With the wifi chip:

1.000000 0
2.500000 1246
6.250000 20
15.625000 58
39.062500 3
97.656250 1
244.140625 3
610.351562 14
1525.878906 71
3814.697266 22
9536.743164 39
23841.857910 145
59604.644775 1266
149011.611938 9
372529.029846 3
931322.574615 2
2328306.436539 16
5820766.091347 7

Without the wifi chip:



# Thoughts on Persisting Settings to Pico On-Board Flash
```c++
struct ConfigRecord {
  std::uint32_t magic;
  std::uint16_t version;
  char temperature_unit; // 'C' or 'F' (maybe 'K'?)
  char padding[1];
  char font[64]; // null-terminated
  char time_zone[64]; // null-terminated
  char wifi_ssid[32]; // null-terminated
  char wifi_password[64]; // null-terminated
  uint32_t crc32;
  char zeroes[256 - 236];
};
```

If we're going with the "just write the whole thing to a flash page" approach, then there's no need
to be stodgy with the format. Use the string representation of almost everything, with plenty of
room, and a CRC32 and explicit zeros at the end.

I added a padding byte so that the string-valued fields and the CRC32 that follow them are all word
aligned; not that it matters, but I thought it looked nice.

We can fit 16 of these on a sector. Let the config sector be the last sector in flash. Erase it the
first time (we'll have a serial command for this eventually) and subsequently find the last page
whose first word is not all 1's. That's the most recent config. The next page after that is where
the next config write will go. If that's outside of the sector, then wipe the sector and start at
the beginning.

The magic word can be... "box" including the null terminator, i.e. `{'b', 'o', 'x', '\0'}`.

Don't worry about the interrupt cost of programming and erasing. The only potential concern is
missing the edge trigger from the real-time clock. How can we avoid that?

# The intermittent button hang (July 2026)

## Symptoms

Press either button (data on GP18, font on GP15) and sometimes nothing happens.
The display doesn't update and the program appears dead. It isn't: press a
button again and everything catches up at once, including the update that was
supposed to happen the first time. The `Button` awaiter latches one pending
press, so you get two updates in a row.

Tracing every `co_await` (the `#define co_await picoro::debug(...), co_await`
hack in `EPD.cpp` and `SSD1680.cpp`) put the stall at `EPD.cpp:186`, the first
`picoro::sleep_for` inside `EPD::hardwareReset()`, reached via
`displayPartial() -> powerUp() -> hardwareReset()`. Always a `sleep_for`, never
a `busy_wait`.

Printing `context->next_time` each time round the event loop showed the timer
was registered and the deadline was sane, counting down normally:

```
} next_time in 9938 us
{} next_time in 9479 us
{} next_time in 7583 us
```

and then the loop stopped printing `{` altogether — so it was blocked inside
`async_context_wait_for_work_ms`, not spinning. Adding a print to
`Sleep::on_expire` confirmed the timer never fired.

Replacing the GPIO-interrupt `busy_wait()` with a `digitalRead` + 10 ms
`sleep_for` polling loop made the hang go away. Replacing the event loop's
`async_context_wait_for_work_ms` with a bare busy-poll also made it go away.

## What was changed

Four commits, all of which stand on their own regardless of the eventual
resolution.

This repo:

- `13d032b` — `adafruit/EPD.cpp`: pull up BUSY. The old comment said "push-pull
  driven, no pull", which is true only while the panel is powered. `powerDown()`
  drops `_enable_pin`, cutting the breakout's regulator, after which nothing
  drives BUSY at all. A floating input with edge interrupts armed on it is a
  wakeup generator.

`picoro` submodule (branch `gpio`):

- `2f77903` — disarm a pin's edge interrupts while nobody is subscribed.
  `gpio_subscribe` used to enable them on first use and never disable them.
  Needed a `pin` field on `MonitoredGPIO` (it had no way to know its own GPIO
  number) and a `dispatching` flag, because `do_work()` nulls `subscribers`
  while iterating and a nested `gpio_unsubscribe` — which happens for real, via
  `PinLow::await_ready()` on a resumed coroutine — would otherwise see an empty
  list and disarm the pin mid-dispatch.
- `38292df` — don't drop the wakeup when the event ring is full.
  `handle_gpio_irq` returned early without `async_context_set_work_pending`, so
  a full queue could end up with nothing scheduled to drain it.
- `357e890` — call `irq_set_enabled(IO_IRQ_BANK0, true)` ourselves. Neither
  `gpio_set_irq_callback` nor `gpio_set_irq_enabled` touches the NVIC; only
  `gpio_set_irq_enabled_with_callback` does. This worked previously only as a
  side effect of some other library (probably the cyw43 driver) enabling it.

## Result

These helped. With the interrupt-driven `busy_wait()` restored, the hang went
from reliable to occasional. They did not eliminate it. Plausibly because the
BUSY pin was only one source of spurious wakeups: `Button` subscribes at
construction and returns `keep_me` forever, so contact bounce still fires GPIO
interrupts, and it fires them precisely in the window after a press, which is
when the hang happened.

## What actually fixed it

Reverting `eink/pico-sdk` from 2.3.0 to 2.2.0. So far no hangs at all, with the
interrupt `busy_wait()` and the normal `async_context_wait_for_work_ms` event
loop both in place.

The suspect is `best_effort_wfe_or_timeout` in `src/common/pico_time/time.c`.
2.3.0 added a static cache to its fast path; that line is the entire diff of the
function between the two releases:

```diff
-        if (ta_wakes_up_on_or_before(alarm_pool_get_default()->timer, ...
+        static uint64_t last_added = INT64_MAX;
+        if (last_added == to_us_since_boot(timeout_timestamp) || ta_wakes_up_on_or_before(...
@@
+                last_added = to_us_since_boot(timeout_timestamp);
```

Either branch of that `||` leads to a bare `__wfe()`, which has no timeout
argument. It only wakes if something else arranged an interrupt. The deadline
being known and correct everywhere in software is irrelevant; the only thing
that turns it into a wakeup is a write to `timer_hw->alarm[n]`, and that write
is skipped when the code concludes an alarm is already pending.

`async_context_poll` is the only backend exposed to this. It owns no timer:
`async_context_base_execute_once` computes `next_time`, `async_context_poll_poll`
discards the return value, and `async_context_poll_wait_for_work_until` reads
`next_time` back and hands it to `sem_acquire_block_until`, which hands it to
`best_effort_wfe_or_timeout`. Compare `async_context_threadsafe_background.c:257`
and `:283`, which take the same return value and arm a real alarm with it.

Most poll-mode applications are poll-mode because they're running
`cyw43_arch_poll` with lwIP, whose timers keep the SDK alarm pool populated. This
app has no SDK alarm pool users at all — picoro's `Sleep` workers live in the
async_context's own `at_time_list` — which is probably why it shows up here and
not in the wild.

Related upstream, neither of which covers this:

- Issue #2469 (May 2025), "best_effort_wfe_or_timeout hangs indefinitely",
  second call hangs when no alarms are active, works if an alarm is scheduled
  beforehand. Closed as can't-reproduce.
- PR #3057 (merged 2 July 2026, one line, hours before the 2.3.0 tag) fixes a
  different bug in the same new code: uninitialised `last_added` hanging on a
  first call with `until == 0`. It's already in 2.3.0.

No commits to `time.c` since the 2.3.0 tag; `develop` still has the same code.

## Caveat

The 2.2.0 result is empirical. I argued at length that the downgrade *shouldn't*
help — that with the register still holding the old deadline,
`ta_wakes_up_on_or_before` would return true anyway and 2.2.0 would take the
same bare `__wfe()`. That argument rested on an assumption about the state of
`timer_hw->alarm[n]` and `timer_hw->armed` after `cancel_alarm`, which was never
actually verified. The hardware disagreed. The honest reading is that `last_added`
is a cache that outlives what it caches, and 2.3.0 is a regression.

If this ever needs settling properly, read `timer_hw->armed` and
`timer_hw->alarm[n]` at the top of the second call to `best_effort_wfe_or_timeout`.

## If 2.3.0 becomes necessary

Keep one permanent entry in the SDK alarm pool (a no-op
`add_repeating_timer_ms`, a second or so). The alarm pool handler skips
`ta_set_timeout` entirely when the pool empties (`time.c:274`), so a pool that is
never empty keeps the hardware alarm armed and the fast path honest.
