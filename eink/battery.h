#pragma once

// Decides, from the stream of `vbat::Record`s taken while on battery, when the
// battery is low and when it is empty enough that the device should shut down.
//
// All voltages here are REPORTED volts: what a record's mean ADC code comes to
// assuming a 3.3 V reference and an exact 1:1 divider. On the board whose full
// discharge the thresholds came from (battery-analysis/flash8.csv), the cell
// was really about 1.6% higher. Keeping the thresholds in the same units as the
// log is deliberate. A board whose divider differs shifts both.
//
// Nothing in here depends on the hardware, so that a recorded discharge can be
// replayed through it on the host.

#include <vbat.h>

#include <cstddef>

namespace battery {

enum class Level { ok, low, empty };

const char* level_name(Level level);

float reported_volts(float mean_code);

// In flash8: three days between the two, and then 1.6 days until the 3.3 V
// regulator drops out at about 3.31 V.
inline constexpr float low_volts = 3.55f;
inline constexpr float empty_volts = 3.40f;

// Whether a record can be believed.
bool plausible(const vbat::Record& record);

class Monitor {
public:
  // Half an hour at the battery cadence. A burst of SCD41 current drifts
  // through the sampling instant for ten minutes every four hours, so the
  // median has to be taken over something comfortably longer than that.
  static constexpr std::size_t window = 61;

  // Account for a record taken on battery, and return the resulting level,
  // which never improves until `reset`: a cell's voltage rebounds when its load
  // goes away, and that isn't charge.
  Level add(const vbat::Record& record);

  // External power is present. Forget everything but the rejection count.
  void reset();

  // Make the level at least as bad as `level`.
  void force(Level level);

  Level level() const { return level_; }
  std::size_t count() const { return count_; }
  // Records discarded as implausible, since boot.
  unsigned rejected() const { return rejected_; }
  // The median of the window in reported volts, or zero if it is empty.
  float median_volts() const;

private:
  float volts_[window];
  std::size_t next_ = 0;
  std::size_t count_ = 0;
  unsigned rejected_ = 0;
  Level level_ = Level::ok;
};

}  // namespace battery
