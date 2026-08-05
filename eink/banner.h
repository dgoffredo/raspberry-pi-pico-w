#pragma once

#include <display.h>
#include <fonts.h>

#include <adafruit/GFX.h>

#include <libschrift/schrift.h>

// Draw a short standing message alone on an otherwise blank screen, centered
// on both axes and scaled up to fill it. Unlike `font_name_message`, this
// clears the framebuffer first and asks for a full refresh: it replaces the
// readout rather than overlaying it, and a message that will sit on the screen
// indefinitely should not be left in whatever ghosting a partial update leaves
// behind.
Display::Refresh banner_message(adafruit::GFX& eink, const FontInfo& font_info,
                                SFT_Font* font);

// Blank the screen to white and leave it that way, again with a full refresh.
Display::Refresh blank_message(adafruit::GFX& eink, const FontInfo& font_info,
                               SFT_Font* font);
