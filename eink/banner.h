#pragma once

#include <display.h>
#include <fonts.h>

#include <adafruit/EPD.h>

#include <libschrift/schrift.h>

// Draw a short standing message alone on an otherwise blank screen, centered
// on both axes and scaled up to fill it. Unlike `font_name_message`, this
// clears the framebuffer first and asks for a full refresh: it replaces the
// readout rather than overlaying it, and a message that will sit on the screen
// indefinitely should not be left in whatever ghosting a partial update leaves
// behind.
//
// It puts the panel into four-level grayscale to draw, so the letters -- which
// at this size are mostly curve -- get antialiased edges rather than
// stairsteps. `display_server` restores mono once the refresh is done.
Display::Refresh banner_message(adafruit::EPD& eink, const FontInfo& font_info,
                                SFT_Font* font);

// Blank the screen to white and leave it that way, again with a full refresh.
Display::Refresh blank_message(adafruit::EPD& eink, const FontInfo& font_info,
                               SFT_Font* font);
