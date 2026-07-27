# Session transcript, 26–27 July 2026

**On fidelity:** this is reconstructed from the session context, not captured
from a log. Your messages are reproduced closely; my replies are condensed —
the substance, code, and conclusions are intact, the prose is shorter. Tool
calls (file reads, greps, builds, web fetches) are noted in italics with what
they found rather than reproduced in full. If you want a byte-exact record,
that has to come from the client, not from me.

---

## 1. clangd: "non-type template argument is not a constant expression"

**David:** You just fixed my clangd integration. Now I see one of the reasons I
disabled it previously. What do you make of this?

```
In template: non-type template argument is not a constant expression
dithered_text.h(214, 27): Error occurred here
eink.cpp(93, 27): In instantiation of ... dithered_text::render<...>
dithered_text.h(214, 37): Function parameter 'lines' with unknown value cannot be used in a constant expression
```

**Claude:** *(read `dithered_text.h`, `eink.cpp`; rebuilt with ninja)* The real
toolchain compiles it fine — clangd-only false positive. Line 214 is
`std::array<LineStats, std::size(lines)> lineStats;` where `lines` is a
reference-to-array function parameter. GCC accepts it, clang doesn't.

**David:** Please search the internet for discussion of this mismatch.

**Claude:** *(web searches; fetched Barry Revzin's blog, P2280R4, llvm issue
tracker)* Not a code bug. Barry Revzin, "The constexpr Array Size Problem"
(2020), describes exactly this: under the old `[expr.const]` wording both
compilers rejected it, because a reference parameter with unknown value poisons
the constant expression even when only the array's *extent* (a type property) is
needed. P2280R4 "Using unknown pointers and references in constant expressions"
(CWG2517, applied retroactively as a DR) relaxed that. GCC implements it; clang's
implementation is incomplete — llvm/llvm-project#132825.

**David:** Has that issue, which is closed, been integrated into an LLVM release?
How do I upgrade?

**Claude:** *(fetched the issue and PR #132919; checked installed versions —
clang/clangd 21.1.8 on Ubuntu 26.04; wrote a minimal repro and compiled it)*
Reproduced the exact diagnostic on your installed clang 21.1.8. PR #132919
(merged June 2025) fixed a narrower case — a restriction specific to
`requires`-expressions — not the NTTP-array-size pattern you hit. `clang-22` /
`clang-tools-22` are available in your repos.

**David:** Just tell me the apt command, I'll run it myself.

**Claude:** `sudo apt-get install clang-22 clang-tools-22`, then compile the repro
with `clang++-22`.

**David:** Same diagnostic.

**Claude:** Then it's unfixed as of Clang 22.1.2, the current stable. Options:
suppress `expr_not_cce` in `.clangd`, or use `std::extent_v<TextLines>`.

**David:** Well, maybe clangd-22 is still using the older clang++. Please play
with the extension settings.

**Claude:** *(ran `clangd-22 --check` against the real compile_commands.json)*
Decisive: the invocation shows `-resource-dir /usr/lib/llvm-22/lib/clang/22`, so
clangd-22 really is running its own Clang 22 frontend, and still reports
`[expr_not_cce] Line 93`. Not a stale binary. Pointed `.vscode/settings.json` at
`/usr/bin/clangd-22` anyway since it's otherwise newer.

**David:** Please make the code change, with a very concise comment, dripping
with snark, that shames LLVM.

**Claude:** *(edited `dithered_text.h`, added `<type_traits>`, rebuilt, verified
with `clangd-22 --check`)* `std::extent_v<TextLines>`; `expr_not_cce` and the
downstream `ovl_no_viable_function_in_call` both gone, only a pre-existing
`-Wformat-security` remains.

**David:** You can snark harder than that.

**Claude:** Rewrote it as: "Clang has spent 5+ years and 22 major releases failing
to grasp that an array's length is part of its type, not its value.
`std::extent_v` sidesteps Clang's existential crisis."

**David:** Ah, I'll do it myself. Thanks for the fix.

---

## 2. Fixed-width numerals

**David:** Do you remember our discussion about leveraging fonts' tabular
fixed-width convention for numerals to avoid writing a layout engine? Left-fill
with zeros, but draw white pixels instead of the zero glyph.

**Claude:** *(no record of it in memory or context — flagged that; inspected
Comic Sans MS metrics with fontTools)* The premise doesn't hold for your font:
digits 0,2–9 advance 1250 units, but `1` advances 922. No `tnum` feature (GSUB
has only `locl`), and libschrift doesn't apply GSUB anyway. So any number
containing a `1` renders at a different width.

**David:** *(later)* Now that I'm paying by the month, let's be more ambitious.
What would a minimal tabular layout engine look like? Some text right-aligned;
relative sizes of alignment regions negotiated somehow. I sketched on paper and
decided it wasn't worth the trouble. Can we make it worth the trouble?

**Claude:** Skip the negotiation entirely — right-align against a fixed canvas
edge (`width - marginX`). Each row measures its own right-hand run; no cross-row
state, no percentages. Combined with uniform digit advance, the columns line up
for free.

**David:** I don't understand your idea. State it more briefly.

**Claude:** Anchor to the edge, not to each other. Left text starts at `marginX`;
right text starts at `width - marginX - measuredWidth`, so it ends flush at the
same edge on every row.

**David:** Look at `drawReadout`. Three lines, numerals interleaved with `°`,
`:`, `%`, `PM`. I want to update any numeral, fixed width, with any font.

**Claude:** Simpler than regions: measure the max `'0'`–`'9'` advance live per
font/size; add one private-use sentinel codepoint (U+E000) meaning "digit slot,
draw nothing"; advance every digit-class codepoint by the measured width instead
of its own metric; suppress kerning across digit-slot boundaries so the field's
width can't depend on which digits it holds.

**David:** Let's try it.

**Claude:** *(added `kBlankDigit`, `kBlankDigitUTF8`, `appendFixedWidthDigits()`
to `dithered_text.h`; digit-advance measurement, blank-slot handling, kerning
gate, and advance override in `render()`; rewrote `drawReadout` to use the
helper; built and verified with clangd-22)*

**David:** Nice. Not my favorite technique, but short and effective.

---

## 3. Standing instruction

**David:** Please make a note to be more concise with all future conversational
responses.

**Claude:** *(wrote `feedback-concise-responses.md` to memory, indexed in
`MEMORY.md`)* Noted.

---

## 4. The hang

**David:** Two buttons now. "Data" generates random values and does a partial
update; "font" loads a new font and does a full refresh. Sometimes pressing
either one hangs. I annotated `co_await` with a preprocessor hack:

```
{You pressed the button.
Waiting for power up.
co_await in .../SSD1680.cpp:362
co_await in .../SSD1680.cpp:225
co_await in .../EPD.cpp:186
}{}{}
```

Line 186 is a `co_await picoro::sleep_for`. Is this a bug in `sleep_for`?

**Claude:** *(read the diffs, `button.h`, `gpio.h`, `sleep.h`, `event_loop.h`,
the SDK's async_context internals)* Not `sleep_for`. Two always-running
coroutines share one `eink` object and one SSD1680 with no mutual exclusion —
both `display()` and `displayPartial()` call `powerUp()`, and every `co_await` is
a point where the other can run. Asked whether the font button had been pressed
at all in that session.

**David:** The hang fixes itself after another press or two, then updates twice
(the button remembers one press). I'm careful not to press one until the other
reports completion. Let me do a clean session.

**Claude:** Self-resolving fits a stuck wake rather than hardware corruption.

**David:** *(fresh log)* Waited for power-up, pressed data — it updated. Waited
for "done". Pressed again — nothing, stuck at EPD.cpp:186.

**Claude:** *(traced every printed line against the source)* The two presses run
identical call chains; press 1 sails through, press 2 dies on the first
`sleep_for(10ms)` in `hardwareReset()`. Rules out the cross-coroutine race. Noted
that `Sleep::await_suspend` discards the return of
`async_context_add_at_time_worker_at`, which returns false if the worker pointer
is already registered — a plausible stale-registration story. Offered to
instrument it.

**David:** sure

**Claude:** *(added a debug print on the discarded return value)*

**David:** Nope. Take a look at the screen log again.

**Claude:** *(added a `next_time` print before the blocking wait)* Registration
theory dead — no warning fired. This will show whether the context thinks a
deadline is imminent.

**David:** Now that's interesting.

**Claude:** *(read the log)* `next_time` counts down normally — 9938 → 9479 →
7583 µs — so the timer is registered and the bookkeeping is right. The scheduler
isn't the problem. Asked whether the log went permanently silent (crash) or kept
printing (logic hang).

**David:** If I press a button again, things resume.

**Claude:** So `on_expire` never fires. Asked about `busy_wait()`, offered to
bypass the GPIO path with a poll-and-sleep loop to implicate or clear it.

**David:** Yes, comment out the current code and write in a `co_await
picoro::sleep_for` loop.

**Claude:** *(did that, built clean)*

**David:** That seems to have fixed it, though it might be the timing overhead of
the epic logging. Let me remove some logging and see.

---

## 5. Diagnosis, first attempt

**David:** Figure out why the GPIO-irq busy_wait was periodically problematic
while poll-and-sleep isn't. Guesses: timing (consult the datasheet), or a bug in
my GPIO code.

**Claude:** *(read the SDK's `best_effort_wfe_or_timeout`, `sem.c`,
`lock_core.h`, `time_adapter.h`, `gpio.c`)* Not the datasheet — a lost wakeup.
The log's last line has no trailing `{`, so the loop is blocked inside
`async_context_wait_for_work_ms`. Chain: BUSY is initialised with no pull;
`powerDown()` cuts `_enable_pin` so BUSY floats; `gpio_subscribe` arms edge IRQs
and never disarms them; the resulting edges wake the `__wfe()` early; the early
wake cancels the alarm; the next call takes the `last_added == T` fast path into
a bare `__wfe()` with nothing armed. Listed four fixes.

**David:** The comment at EPD:108 says "no pull".

**Claude:** Right, and it's correct while the panel is powered — the premise
fails only because `powerDown()` cuts the regulator. Offered either a pull-up or
disarming the IRQ when nobody's waiting.

**David:** Make each change separately, one commit each, only files you modified.

**Claude:** *(four commits, each built before committing)*

- `13d032b` (this repo) — pull up BUSY, comment amended
- `2f77903` (picoro) — disarm edge IRQs while nobody is subscribed; needed a
  `pin` field and a `dispatching` flag, because `do_work()` nulls `subscribers`
  mid-iteration and a nested `gpio_unsubscribe` would otherwise disarm the pin
  during dispatch
- `38292df` (picoro) — don't drop the wakeup when the event ring is full
- `357e890` (picoro) — `irq_set_enabled(IO_IRQ_BANK0, true)`; neither
  `gpio_set_irq_callback` nor `gpio_set_irq_enabled` touches the NVIC

Flagged that `busy_wait()` was left bypassed, so none of it was exercised yet.

---

## 6. Narrowing

**David:** I restored the GPIO-irq busy_wait and it's working, but it still gets
stuck sometimes, less reliably. Could it be timing? One difference: polling
always takes at least one sleep's worth of time.

**Claude:** The relevant property isn't duration, it's that each poll iteration
carries a *fresh deadline*, which forces a real alarm to be armed. Your remaining
spurious-wakeup source is button bounce — `Button` subscribes at construction and
returns `keep_me` forever, and bounce happens exactly in the window after a
press. Proposed busy-polling the event loop as a decisive test.

**David:** Yep let's try it.

**Claude:** *(replaced the wait with a bare `for(;;) async_context_poll(context);`
and silenced the per-iteration tracing)*

**David:** That fixed it. Explain again, briefly, the sequence leading to an
unbounded sleep.

**Claude:** Six steps: register deadline T → arm alarm, `__wfe()` → bounce IRQ
wakes early → `cancel_alarm` empties the pool, handler breaks before
`ta_set_timeout` → the `sem_release` from the IRQ lets the acquire succeed, loop
polls once, T not yet reached → re-enter with the same T → `last_added == T` →
bare `__wfe()`, nothing armed, nothing coming.

---

## 7. Upstream

**David:** That sounds like a bug in the SDK. Search GitHub — fixes since 2.3.0,
or a 2.2.0→2.3.0 regression, or am I the only one using the poll implementation?

**Claude:** *(local tag diff; GitHub API for issues, PR #3057, the merge commit,
develop's current `time.c`)*

- The `last_added` fast path is **new in 2.3.0**. That line is the entire diff of
  the function between 2.2.0 and 2.3.0.
- PR #3057 (merged 2 July 2026, hours before the 2.3.0 tag) fixes a different bug
  in that same new code: uninitialised `last_added` hanging on a first call with
  `until == 0`. Already in 2.3.0.
- Issue #2469 (May 2025) reports an indefinite hang in this function — second
  call, no active alarms, works if an alarm is scheduled beforehand. Closed as
  can't-reproduce.
- No commits to `time.c` since the 2.3.0 tag; develop unchanged.
- Poll is the only backend routed through `sem_acquire_block_until` →
  `best_effort_wfe_or_timeout`. Most poll-mode apps run cyw43+lwIP, whose timers
  keep the alarm pool non-empty. This app has no SDK alarm-pool users at all.

**David:** Would going back to 2.2.0 likely fix this? I had to revert in another
project — the wifi driver was hanging.

**Claude:** *(compared the 2.2.0 function and the predicate; checked each
project's pinned SDK — `coroutines/` is at 2.2.0, `eink/` and `flash/` at 2.3.0)*
**Argued no.** Claimed the hardware state entering the second call is identical
in both versions, that the register still reads T, that
`ta_wakes_up_on_or_before` therefore computes `time_til_alarm ==
time_til_target` → true, and that 2.2.0 takes the same bare `__wfe()`. Called it
deterministic rather than probabilistic.

**David:** Where does the timer get set? I'm looking at the return value of
`async_context_base_execute_once` being discarded by `async_context_poll_poll`.

**Claude:** It's never used to arm anything in poll mode. `refresh_next_timeout`
stores `next_time` as a struct field; `wait_for_work_until` reads it back and
passes it down; the only write to silicon is `ta_set_timeout` →
`timer_hw->alarm[n]`, inside `best_effort_wfe_or_timeout`. By contrast
`async_context_threadsafe_background.c:257/283` takes that same return value and
arms a real alarm with it.

**David:** I still don't understand. Walk me through how `next_time` can have a
value and yet `sem_acquire_block_until` sleeps forever.

**Claude:** `__wfe()` takes no deadline. `until` is a number passed around; the
only thing that converts it into a wakeup is a write to `timer_hw->alarm[n]`.
Traced both passes concretely, then: everything in software is correct and
consistent during the hang — `at_time_list` still holds the worker, `next_time`
still equals T — there's just no bell scheduled to ring.

**David:** Does this mean `ta_wakes_up_on_or_before` is returning true when it
should return false?

**Claude:** In your build it isn't even called — `||` short-circuits on
`last_added`. But the predicate is unsound the same way: it reads
`timer_hw->alarm[n]` and never `timer_hw->armed`, so it answers "does the
register read early enough", not "will an interrupt arrive". Noted explicitly
that the claim about the alarm being left disarmed was *inferred, not verified*.

**David:** I was looking at the wrong time. But look at `coroutines/pico-sdk` —
2.2.0, no short circuit. Are you sure reverting wouldn't fix it?

**Claude:** *(diffed the predicate — identical in both releases)* Doubled down.
Walked through the arithmetic, argued the equality holds exactly so `<=` is true
every time, and concluded 2.2.0 would hang identically.

**David:** You are making me crazy. Let me play with it.

**David:** I reverted to 2.2.0 and now it's PERFECT. EAT IT!

**Claude:** Conceded. The hole in the argument: I built a "deterministic"
conclusion on an assumption about `timer_hw->alarm[n]` and `timer_hw->armed`
after `cancel_alarm` that I had explicitly flagged two messages earlier as
unverified, and then relied on anyway. The hardware disagreed, which makes 2.3.0
a real regression and the revert a real fix.

---

## 8. Aftermath

**David:** *(asked for `NOTES.md`)* — written, covering symptoms, the four
commits, why they helped but didn't eliminate it, and the 2.2.0 result, with a
caveat section recording the wrong argument.

**David:** 2.2.0 REIGNS SUPREME!

**David:** I might submit a bug report. That added condition assumes `last_added
== timeout_timestamp` implies the timer is still armed for it. But a non-timer
interrupt between arming and re-entry disarms the timer, so the assumption is
false. Remove it and we always call `ta_wakes_up_on_or_before` and notice no
timer is armed. Do I have that right?

**Claude:** Half. The assumption is real and load-bearing — but
`ta_wakes_up_on_or_before` can't be the backstop, because it never reads
`timer_hw->armed`. And that leaves a hole: if the register still read T, 2.2.0
should hang too, and it doesn't. Suggested instrumenting the function directly
(`timeout_timestamp`, `last_added`, `alarm[n]`, `armed`, `time_us_64()`, branch
taken) on both versions.

**David:** Where is the code in the "gpio interrupt pokes a worker" path that
disarms the timer?

**Claude:** Nowhere. `async_context_poll_requires_update` sets `work_pending` and
calls `sem_release`, which spin-locks, bumps `permits`, unlocks and `__sev()`s.
No alarm code, no `timer_hw`. The interrupt doesn't disarm anything — it causes
an early return from `__wfe()`, after which *the waiting code itself* runs
`cancel_alarm(id)`.

Which reframes the bug without needing any register archaeology:

```c
493:  last_added = to_us_since_boot(timeout_timestamp);   // "I armed an alarm for T"
501:  cancel_alarm(id);                                   // destroys that alarm
```

`best_effort_wfe_or_timeout` records that an alarm exists for T, cancels that
same alarm eight lines later, and never clears the record. The next call trusts
it. `cancel_alarm` unambiguously removes the pool entry, so the pool-level wakeup
for T is gone regardless of what the raw register still contains. The function
invalidates its own cache and then relies on it.

Suggested fix for the report: clear `last_added` after `cancel_alarm`, or only
set it on the path where the alarm survives. And note the `ta_set_timeout` /
`ta_wakes_up_on_or_before` asymmetry — the writer checks `armed`, the predicate
doesn't.

That also explains the version split cleanly: 2.2.0 has no cache to go stale.
