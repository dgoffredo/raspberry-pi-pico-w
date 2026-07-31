#pragma once

#include <display.h>
#include <fonts.h>
#include <settings.h>

#include <adafruit/GFX.h>

#include <libschrift/schrift.h>

#include <picoro/coroutine.h>

#include <pico/async_context.h>

// Draw `font_info.name`, in its own typeface, in a bordered white box in the
// middle of the screen -- on top of whatever is already in the framebuffer.
// Deliberately does not clear the buffer: a partial refresh only drives pixels
// that changed, so the readout underneath is left physically untouched.
Display::Refresh font_name_message(adafruit::GFX& eink, const FontInfo& font_info,
                                   SFT_Font* font);

// Dismiss the font-name modal, but only if no further press has replaced it in
// the meantime. Meant to be `detach()`ed and left to expire on its own, rather
// than cancelled. Surviving to expiry is what "the user settled on this font"
// means, so that is where the choice is persisted.
picoro::Coroutine<void> commit_font(async_context_t* ctx, picoline::Console& console,
                                    SettingsStore& store, const Timezone& timezone,
                                    Display& display, unsigned id);
