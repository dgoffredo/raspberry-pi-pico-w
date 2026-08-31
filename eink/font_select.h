#pragma once

#include <display.h>
#include <fonts.h>
#include <settings.h>

#include <adafruit/GFX.h>

#include <libschrift/schrift.h>

#include <picoro/coroutine.h>

#include <pico/async_context.h>

// Draw `theme.name`, in that theme's own numerals, in a bordered white box in
// the middle of the screen -- on top of whatever is already in the framebuffer.
// Deliberately does not clear the buffer: a partial refresh only drives pixels
// that changed, so the readout underneath is left physically untouched.
Display::CustomMessage theme_name_message(const Theme& theme);

// The same box, announcing which measurement the readout is now about. The
// emphasis button costs a full refresh -- the icon and header are chrome -- so
// this goes up immediately and `commit_font` coalesces a burst of presses into
// one refresh at the end.
Display::CustomMessage emphasis_name_message(Emphasis emphasis);

// Dismiss the theme-name modal, but only if no further press has replaced it in
// the meantime. Meant to be `detach()`ed and left to expire on its own, rather
// than cancelled. Surviving to expiry is what "the user settled on this theme"
// means, so that is where the choice is persisted.
picoro::Coroutine<void> commit_font(async_context_t* ctx, picoline::Console& console,
                                    SettingsStore& store, const Timezone& timezone,
                                    Display& display, unsigned id);
