#pragma once

// Statistics about the battery voltage, sampled on the ADC's 1:1 divider,
// kept in a sliding window in memory and appended to a region of flash.
//
// The point is a discharge curve: absolute volts are only as good as the 3V3
// rail the ADC measures against, but the *droop* over hours divided into the
// cell's rated capacity is an average current, which is otherwise unmeasured.

#include <cstddef>
#include <cstdint>

namespace vbat {

// Exactly as stored in flash: 16 bytes, little endian, no padding. `mean` and
// `stddev` are raw ADC codes with their fractional part intact; `min` and `max`
// are codes that were actually observed. Converting to volts is the reader's
// job, since the divider ratio and the reference are the reader's to calibrate.
struct Record {
  std::uint32_t when;  // Unix time, UTC, from the DS3231
  float mean;
  float stddev;
  std::uint16_t min;
  std::uint16_t max;
};
static_assert(sizeof(Record) == 16, "a record must divide a flash page evenly");

// How many conversions go into one record.
inline constexpr unsigned samples_per_record = 512;

// Find where flash left off, so that appending continues rather than
// overwrites. Call once at startup. Returns false if the program image has
// grown into the region, in which case nothing is ever written to flash.
bool init();

// Take a run of samples and reduce it to one record, stamped `when`. The ADC is
// enabled only for the duration: `adc_init()` leaves it enabled forever
// otherwise, and its analog bias does not care that clk_adc is gated while the
// chip is dormant.
Record measure(std::uint32_t when);

// Append to the window in memory, and to flash while the region has room.
// Returns false only if a flash write failed.
bool append(const Record& record);

// The sliding window, oldest first.
std::size_t memory_size();
std::size_t memory_capacity();
const Record& memory_at(std::size_t index);
std::uint32_t memory_dropped();  // records that have fallen off the back
void memory_clear();

// The flash region, oldest first. `flash_size()` counts only what has been
// programmed: records wait in a staging page until there are enough to fill it.
std::size_t flash_size();
const Record& flash_at(std::size_t index);
std::size_t flash_capacity();
bool flash_is_full();

// Erase the whole region, a sector at a time so that interrupts get a look in
// between. Tens of seconds.
bool flash_clear();

}  // namespace vbat
