#pragma once

#include <display.h>
#include <picoline.h>

#include <picoro/coroutine.h>

#include <pico/async_context.h>

// A bench test for black and white partial updates on top of a grayscale
// picture, which is what the two-layer readout depends on. Lays down four tone
// bars and a framed field with one grayscale refresh, then counts in the field
// with `partials` differential updates.
//
// Three things to look for on the glass:
//
//   - The digits. Every one should appear, and none should leave its
//     predecessor behind.
//   - The field's thin frame, which the first partial adds. It should sit
//     inside the thick gray one with the same gap on all four sides. A gap
//     that differs top from bottom means that the two ink modes address the
//     panel's RAM 8 pixels apart.
//   - The tone bars. They are never redrawn, so any change in them by the end
//     is drift.
//
// "set partial settle" trades the digits' crispness against wear and time.
//
// Stops early if something else takes over the screen, such as
// "display default".
picoro::Coroutine<void> hybrid_test(async_context_t* ctx, picoline::Console& console,
                                    Display& display, int partials);
