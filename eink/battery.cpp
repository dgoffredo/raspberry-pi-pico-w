#include <battery.h>

#include <algorithm>

namespace battery {
namespace {

// An ADC fault in flash8 read half a volt low for 32 hours. Its signature is a
// burst whose first few samples are right and which then collapses, so that
// the maximum stands about 198 codes above the mean. The most that any good
// record managed is 30.
constexpr float max_codes_above_mean = 80;

// The divided voltage is measured against a rail that the same battery
// supplies, so the rail can't exceed the battery and the ratio can't fall
// below the divider's. That floor was 3.246 V in flash8. Anything well under it
// is a broken divider, not a flat battery.
constexpr float min_possible_volts = 3.15f;

// Having been shut down doesn't survive a reset, such as the brownout of a cell
// that has been left shut down for weeks. Waiting half an hour to find out
// again costs a worn-out cell half an hour of full load. So, until the window
// fills, settle for fewer records against a stricter threshold. It is stricter
// by more than the worst load-induced sag seen (28 mV), so that a cell that is
// really above `empty_volts` doesn't trip it.
constexpr std::size_t early_count = 9;
constexpr float early_empty_volts = empty_volts - 0.03f;

}  // namespace

const char* level_name(Level level) {
  switch (level) {
    case Level::ok: return "ok";
    case Level::low: return "low";
    case Level::empty: return "empty";
  }
  return "?";
}

float reported_volts(float mean_code) {
  // 12-bit conversion, ADC_VREF == 3.3 V, 1:1 divider.
  return mean_code * (3.3f / (1 << 12)) * 2;
}

bool plausible(const vbat::Record& record) {
  return float(record.max) - record.mean <= max_codes_above_mean &&
         reported_volts(record.mean) >= min_possible_volts;
}

Level Monitor::add(const vbat::Record& record) {
  if (!plausible(record)) {
    ++rejected_;
    return level_;
  }

  volts_[next_] = reported_volts(record.mean);
  next_ = (next_ + 1) % window;
  count_ = std::min(count_ + 1, window);

  const float median = median_volts();
  if (count_ == window) {
    if (median < empty_volts) {
      force(Level::empty);
    } else if (median < low_volts) {
      force(Level::low);
    }
  } else if (count_ >= early_count && median < early_empty_volts) {
    force(Level::empty);
  }
  return level_;
}

void Monitor::reset() {
  next_ = 0;
  count_ = 0;
  level_ = Level::ok;
}

void Monitor::force(Level level) {
  level_ = std::max(level_, level);
}

float Monitor::median_volts() const {
  if (count_ == 0) {
    return 0;
  }
  // The window's first `count_` elements are the ones that have been written,
  // whether or not it has wrapped.
  float sorted[window];
  std::copy_n(volts_, count_, sorted);
  std::nth_element(sorted, sorted + count_ / 2, sorted + count_);
  return sorted[count_ / 2];
}

}  // namespace battery
