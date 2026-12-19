#pragma once

// dithered_text.h
//
// Backend-agnostic text renderer: lays out UTF-8 text with libschrift and
// emits it to an arbitrary pixel sink, downsampling libschrift's 8-bit ink
// coverage to a small number of gray levels with ordered (Bayer) dithering.
//
// It depends only on libschrift and the C++ standard library and knows nothing
// about the destination framebuffer. The caller supplies:
//   * a loaded SFT_Font* and a canvas width/height (for clipping),
//   * the lines of text (TextLine[]) and a Layout (margins, leading),
//   * a `palette` mapping the kLevels dither levels to the caller's own color
//     type (e.g. an e-paper's EPD_* codes), and
//   * a `setPixel(x, y, color)` callable that writes one pixel.
// Both the color type and the setPixel callable are deduced, so this drops into
// any framebuffer/driver without adaptation.
//
//   Why ordered dithering (for e-ink)?
//   ----------------------------------
//   Each pixel is thresholded against a fixed value that depends only on its
//   absolute (x, y) position. That makes the pattern deterministic and
//   spatially stable -- identical content maps to identical pixels every
//   refresh, so partial updates flip the fewest cells -- and local, with no
//   error propagation between neighbours. Error-diffusion dithers have neither
//   property and tend to smear/ghost on bistable e-ink panels.
//
//   Colour space.
//   -------------
//   libschrift's coverage ramp is linear (its man page notes it is not
//   gamma-corrected). If the caller's gray levels are (roughly) evenly spaced,
//   dithering directly on coverage keeps the average tone of a dithered region
//   faithful to the requested coverage, with no gamma round-trip needed.

#include <libschrift/schrift.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <vector>

namespace dithered_text {

// Number of output gray levels the dither targets. Level 0 is the lightest
// ("paper") and kLevels-1 is the darkest ("ink").
inline constexpr unsigned kLevels = 4;

// Synthesized subscripts: when a subscript codepoint (U+2080..U+2089) has no
// glyph, the base digit is rendered at this size and dropped by this much,
// each as a fraction of the line's em size.
inline constexpr double kSubscriptScale = 0.65;
inline constexpr double kSubscriptDrop = 0.18;

// One line of text to render.
struct TextLine {
    const char* text; // UTF-8, NUL-terminated
    double size;      // em-square size, in pixels
};

// A private-use codepoint meaning "digit slot: advance like a digit, draw
// nothing." render() gives every '0'-'9' and kBlankDigit in a line the same,
// live-measured advance (see the digit-run handling in render()), so a
// numeral field of fixed width never shifts the text after it, regardless of
// which digits it holds or which font is loaded. Build such fields with
// appendFixedWidthDigits() rather than embedding kBlankDigitUTF8 by hand.
inline constexpr SFT_UChar kBlankDigit = 0xE000;
inline constexpr char kBlankDigitUTF8[] = "\xEE\x80\x80"; // UTF-8 for kBlankDigit

// Appends `value`, right-justified, into `width` decimal digit slots at
// `out`, and returns the position just past what was written (not
// NUL-terminated -- compose with more appends or snprintf, and
// NUL-terminate once at the end). Slots unused by `value` are filled with
// kBlankDigit (reserves a digit's width, draws nothing) unless `zeroFill` is
// set, which fills them with a visible '0' instead. A `value` needing more
// digits than `width` is written in full, uncapped, rather than truncated.
// `end` bounds the write (pass e.g. `buf + sizeof buf`).
inline char* appendFixedWidthDigits(char* out, const char* end, unsigned value,
                                     int width, bool zeroFill = false)
{
    char digits[10]; // enough for any 32-bit value
    int n = 0;
    do {
        digits[n++] = char('0' + value % 10);
        value /= 10;
    } while (value != 0);

    char* p = out;
    for (int i = n; i < width && (zeroFill ? p < end : p + 3 <= end); ++i) {
        if (zeroFill) {
            *p++ = '0';
        } else {
            *p++ = kBlankDigitUTF8[0];
            *p++ = kBlankDigitUTF8[1];
            *p++ = kBlankDigitUTF8[2];
        }
    }
    while (n > 0 && p < end) {
        *p++ = digits[--n];
    }
    return p;
}

// Placement of the text block on the canvas.
struct Layout {
    int marginX = 0;             // left inset of every line, in pixels
    int offsetY = 0;             // top of the first line, in pixels
    double extraLeading = 0.0;   // extra spacing between baselines, as a
                                 // fraction of each line's em size (0 = the
                                 // font's natural line height)
    double letterSpacing = 0.0;  // extra space between characters, as a
                                 // fraction of each line's em size; none goes
                                 // before a comma

    // Tone mapping of libschrift's coverage onto the palette's levels:
    //   dither = true  -> ordered (Bayer) dithering between adjacent levels.
    //                     Best for tonal fills / grayscale (many levels).
    //   dither = false -> each pixel rounds to the nearest level at
    //                     `roundUpThreshold`. Crisp, no speckle -- best for text,
    //                     especially mono (2 levels). Lower the threshold to
    //                     darken/bolden (coverage is linear, not gamma'd).
    bool dither = true;
    double roundUpThreshold = 0.5; // only used when dither == false; in (0, 1)

    // Give every '0'-'9' and kBlankDigit the widest digit's advance, so a
    // numeral field's width does not depend on which digits are in it. True
    // is what every caller wants, and what makes appendFixedWidthDigits()
    // mean anything.
    //
    // False is for a face whose digits are too unequal to uniformise: Purisa
    // runs 0.352 em ('1') to 0.772 em ('2'), so the rule pads the '1' by 119%
    // and "1187" comes apart into "1 1 8 7". Set with their own advances it
    // reads as itself again. A caller that turns this off owns the field
    // itself -- measure the widest digit repeated, and right-align the value
    // inside it, so that whatever follows the value still does not move.
    // kBlankDigit then reserves nothing, since there is no slot to reserve.
    bool tabularDigits = true;

    // Lay the text out and report where every glyph lands, but do not
    // rasterize it and do not call setPixel.
    //
    // This is not an optimization, it is a memory limit. libschrift rasterizes
    // through a cell buffer of width * height * sizeof(Cell), and a numeral at
    // the size a hero readout wants is nine thousand pixels -- so a caller
    // that measures a field by rendering it into a no-op sink pays a
    // seventy-kilobyte allocation for an answer it could have had from the
    // glyph metrics alone. The bounding boxes are identical either way: they
    // come from SFT_GMetrics, not from the coverage.
    bool measureOnly = false;
};

namespace detail {

// Build an Order x Order Bayer threshold matrix at compile time (Order must be
// a power of two) via the standard recurrence
//     M_2n = [ 4*M_n + 0   4*M_n + 2 ]
//            [ 4*M_n + 3   4*M_n + 1 ]
// starting from M_1 = [0]. Entries span 0 .. Order*Order-1.
template <int Order>
constexpr std::array<std::array<int, Order>, Order> makeBayer()
{
    static_assert(Order > 0 && (Order & (Order - 1)) == 0,
                  "Bayer order must be a power of two");
    std::array<std::array<int, Order>, Order> m{};
    for (int n = 1; n < Order; n *= 2) {
        for (int y = 0; y < n; ++y) {
            for (int x = 0; x < n; ++x) {
                const int base = 4 * m[y][x];
                m[y][x]         = base + 0;
                m[y][x + n]     = base + 2;
                m[y + n][x]     = base + 3;
                m[y + n][x + n] = base + 1;
            }
        }
    }
    return m;
}

// Map an 8-bit ink coverage (0 = bare paper, 255 = solid ink) to a level in
// [0, levels-1]. With `dither` the choice between the two nearest levels is made
// by an ordered (Bayer) threshold keyed on absolute canvas coordinates, so the
// pattern is continuous and position-stable across the image; without it, the
// pixel rounds to the nearer level at `roundUpThreshold` (crisp, no dither).
template <std::size_t Order>
inline unsigned toneLevel(const std::array<std::array<int, Order>, Order>& bayer,
                          unsigned coverage, unsigned x, unsigned y,
                          unsigned levels, bool dither, double roundUpThreshold)
{
    // Position coverage on the [0, levels-1] scale of output levels.
    const double scaled = coverage / 255.0 * (levels - 1);
    const int lower = static_cast<int>(scaled); // floor; coverage >= 0
    const double frac = scaled - lower;          // distance to the next level up

    // Threshold in [0, 1): the Bayer cell (centered by +0.5) when dithering, or
    // a fixed rounding threshold otherwise.
    const double threshold =
        dither ? (bayer[y % Order][x % Order] + 0.5) / (static_cast<double>(Order) * Order)
               : roundUpThreshold;

    unsigned level = lower + (frac > threshold ? 1u : 0u);
    if (level > levels - 1)
        level = levels - 1;
    return level;
}

// Decode one UTF-8 sequence beginning at *p, advance p past it, and return the
// Unicode codepoint. Malformed input is handled defensively: an invalid lead or
// continuation byte yields U+FFFD and p always advances by at least one byte, so
// callers can never loop forever. A sequence that runs into the terminating NUL
// stops there (p is left pointing at the NUL).
inline SFT_UChar nextCodepoint(const char*& p)
{
    const unsigned char c0 = static_cast<unsigned char>(*p);

    SFT_UChar cp;
    int continuation; // number of trailing continuation bytes expected
    if (c0 < 0x80) {
        ++p;
        return c0; // plain ASCII
    } else if ((c0 & 0xE0) == 0xC0) {
        cp = c0 & 0x1F;
        continuation = 1;
    } else if ((c0 & 0xF0) == 0xE0) {
        cp = c0 & 0x0F;
        continuation = 2;
    } else if ((c0 & 0xF8) == 0xF0) {
        cp = c0 & 0x07;
        continuation = 3;
    } else {
        ++p; // stray continuation byte or invalid lead byte; resync
        return 0xFFFD;
    }

    ++p;
    for (int i = 0; i < continuation; ++i) {
        const unsigned char cc = static_cast<unsigned char>(*p);
        if ((cc & 0xC0) != 0x80)
            return 0xFFFD; // truncated sequence; leave p to resync on this byte
        cp = (cp << 6) | (cc & 0x3F);
        ++p;
    }
    return cp;
}

} // namespace detail

struct BoundingBox {
    // (x, y) is the top left of the box.
    int x, y, width, height;
};

// Render `lines` onto a `width` x `height` canvas.
//
// For every glyph pixel with non-zero coverage that maps to a level above 0
// (i.e. darker than paper), `setPixel(x, y, palette[level])` is called. Level 0
// (paper) is never emitted, so the caller should pre-clear its framebuffer to
// the paper color; `palette[0]` is therefore effectively unused but kept for a
// clean 1:1 level->color mapping.
//
// The NUMBER OF TONE LEVELS is deduced from the palette's length: pass a
// 2-entry palette for mono (paper + ink), a 4-entry palette for grayscale-4,
// etc. Combine with Layout::dither / roundUpThreshold to pick dithering vs crisp
// rounding (see Layout).
//
// BayerOrder (a power of two, default 4) is a template parameter so the matrix
// is built at compile time; TextLines, Color, Levels, and SetPixel are deduced
// from the arguments.
//
// TextLines is a range-for iterable sequence of `const TextLine`.
//
// Returns an array of vectors of bounding boxes -- one vector for each line in `lines`.
template <int BayerOrder = 4, typename TextLines, typename Color, std::size_t Levels,
          typename SetPixel>
auto render(SFT_Font* font,
            int width, int height,
            const TextLines& lines,
            const Color (&palette)[Levels],
            SetPixel setPixel,
            const Layout& layout = {})
{
    struct LineStats {
        double baselineY;
        std::vector<BoundingBox> boundingBoxes;
    };
    // `std::extent_v`, not `std::size`. See <https://github.com/llvm/llvm-project/issues/132825>.
    std::array<LineStats, std::extent_v<TextLines>> lineStats;
    constexpr auto bayer = detail::makeBayer<BayerOrder>();
    std::vector<std::uint8_t> glyphBuf; // reused across glyphs to avoid churn

    // Baseline pen position, marching down the page. With SFT_DOWNWARD_Y the Y
    // axis points down, matching typical framebuffer row order.
    double baseline = layout.offsetY;

    for (auto iter  = std::begin(lines);  iter != std::end(lines); ++iter) {
        const TextLine& line = *iter;
        const auto i = std::distance(std::begin(lines), iter);

        SFT sft{};
        sft.font = font;
        sft.xScale = line.size;
        sft.yScale = line.size;
        sft.xOffset = 0.0;
        sft.yOffset = 0.0;
        sft.flags = SFT_DOWNWARD_Y;

        SFT_LMetrics lm{};
        if (sft_lmetrics(&sft, &lm) < 0)
            continue; // can't measure this line; skip it

        baseline += lm.ascender; // top margin of the line down to its baseline
        lineStats[i].baselineY = baseline;
        double penX = layout.marginX;

        // Uniform digit width for this line's font+size, measured live (so
        // this works for any font, not just ones with tabular figures) and
        // used below for every '0'-'9' and kBlankDigit instead of the
        // glyph's own advance -- see appendFixedWidthDigits().
        double digitAdvance = 0.0;
        for (SFT_UChar d = U'0'; layout.tabularDigits && d <= U'9'; ++d) {
            SFT_Glyph dgid;
            SFT_GMetrics dgm{};
            if (sft_lookup(&sft, d, &dgid) >= 0 && dgid != 0 &&
                sft_gmetrics(&sft, dgid, &dgm) >= 0 && dgm.advanceWidth > digitAdvance) {
                digitAdvance = dgm.advanceWidth;
            }
        }

        std::optional<SFT_Glyph> prev; // for kerning
        bool prevIsDigitSlot = false;

        for (const char* p = line.text; *p != '\0'; /* advanced by decoder */) {
            const SFT_UChar cp = detail::nextCodepoint(p);
            const bool curIsDigitSlot =
                layout.tabularDigits && (cp == kBlankDigit || (cp >= U'0' && cp <= U'9'));

            if (cp == kBlankDigit) {
                // Draws nothing; reserves a digit's width, or nothing at all
                // when there are no uniform slots to reserve.
                penX += digitAdvance;
                prevIsDigitSlot = curIsDigitSlot;
                continue;
            }

            if (prev && cp != U',') {
                penX += line.size * layout.letterSpacing;
            }

            // sft_lookup returns .notdef (gid 0), not an error, for a missing
            // codepoint -- so gid == 0 means "no glyph" here.
            SFT_Glyph gid;
            double glyphScale = line.size;
            double baselineDrop = 0.0;
            if (sft_lookup(&sft, cp, &gid) < 0 || gid == 0) {
                // No direct glyph. Subscript digit -> fall back to the base
                // digit, shrunk and dropped. Anything else missing -> skip.
                if (cp < 0x2080 || cp > 0x2089 ||
                    sft_lookup(&sft, U'0' + (cp - 0x2080), &gid) < 0 || gid == 0) {
                    continue;
                }
                glyphScale = line.size * kSubscriptScale;
                baselineDrop = line.size * kSubscriptDrop;
            }
            sft.xScale = glyphScale; // libschrift reads scale per call
            sft.yScale = glyphScale;

            // Never kern into or out of a digit slot: the font's kerning
            // table can vary per specific digit pair, which would make a
            // fixed-width numeral field's width -- or the position of the
            // text after it -- depend on which digits happen to be in it.
            if (prev && !prevIsDigitSlot && !curIsDigitSlot) {
                SFT_Kerning k{};
                if (sft_kerning(&sft, *prev, gid, &k) >= 0)
                    penX += k.xShift;
            }

            SFT_GMetrics gm{};
            if (sft_gmetrics(&sft, gid, &gm) < 0) {
                prev = gid;
                prevIsDigitSlot = curIsDigitSlot;
                continue;
            }

            if (gm.minWidth > 0 && gm.minHeight > 0) {
                const int gw = gm.minWidth;
                const int gh = gm.minHeight;

                // Top-left corner of the glyph image on the canvas.
                const int x0 = static_cast<int>(std::lround(penX + gm.leftSideBearing));
                const int y0 = static_cast<int>(std::lround(baseline + baselineDrop + gm.yOffset));

                lineStats[i].boundingBoxes.push_back({.x=x0, .y=y0, .width=gw, .height=gh});

                if (layout.measureOnly) {
                    penX += curIsDigitSlot ? digitAdvance : gm.advanceWidth;
                    prev = gid;
                    prevIsDigitSlot = curIsDigitSlot;
                    continue;
                }

                glyphBuf.assign(static_cast<std::size_t>(gw) * gh, 0);

                SFT_Image img{};
                img.pixels = glyphBuf.data();
                img.width = gw;
                img.height = gh;

                if (sft_render(&sft, gid, img) < 0) {
                    continue; // glyph failed to render
                }

                for (int gy = 0; gy < gh; ++gy) {
                    for (int gx = 0; gx < gw; ++gx) {
                        const unsigned coverage =
                            glyphBuf[static_cast<std::size_t>(gy) * gw + gx];
                        if (coverage == 0) {
                            continue; // bare paper
                        }

                        const int px = x0 + gx;
                        const int py = y0 + gy;
                        if (px < 0 || py < 0 || px >= width || py >= height) {
                            continue;
                        }

                        const unsigned level =
                            detail::toneLevel(bayer, coverage, px, py, Levels,
                                              layout.dither, layout.roundUpThreshold);
                        if (level != 0) {
                            setPixel(px, py, palette[level]);
                        }
                    }
                }
            }

            penX += curIsDigitSlot ? digitAdvance : gm.advanceWidth;
            prev = gid;
            prevIsDigitSlot = curIsDigitSlot;
        }

        // Advance below the baseline (descender is negative) plus the line gap
        // and a bit of extra leading, ready for the next line's ascent.
        baseline += -lm.descender + lm.lineGap + line.size * layout.extraLeading;
    }

    return lineStats;
}

} // namespace dithered_text

