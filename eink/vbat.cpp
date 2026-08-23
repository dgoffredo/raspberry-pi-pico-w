#include <vbat.h>

#include <peripherals.h>

#include <hardware/adc.h>
#include <hardware/flash.h>
#include <hardware/regs/adc.h>
#include <hardware/structs/adc.h>
#include <pico/flash.h>

#include <cmath>
#include <cstring>

namespace vbat {
namespace {

constexpr unsigned enter_exit_timeout_ms = 1000;

// Anchored to the bottom of the settings sector and grown downwards, so that
// the program -- which ends well short of 1 MB -- has all the room between. The
// last sector is left alone deliberately: a UF2 with an absolute block wipes
// it, which is why the settings sector is the second to last.
constexpr std::uint32_t region_end = PICO_FLASH_SIZE_BYTES - 2 * FLASH_SECTOR_SIZE;
constexpr std::uint32_t region_size = 4 * 1024 * 1024;
constexpr std::uint32_t region_offset = region_end - region_size;

constexpr std::size_t records_per_page = FLASH_PAGE_SIZE / sizeof(Record);
constexpr std::size_t records_per_sector = FLASH_SECTOR_SIZE / sizeof(Record);
constexpr std::size_t pages_per_sector = FLASH_SECTOR_SIZE / FLASH_PAGE_SIZE;
constexpr std::size_t region_sectors = region_size / FLASH_SECTOR_SIZE;
constexpr std::size_t region_records = region_size / sizeof(Record);

static_assert(region_offset % FLASH_SECTOR_SIZE == 0);
static_assert(region_size % FLASH_SECTOR_SIZE == 0);

// The end of the program image, from the linker script.
extern "C" char __flash_binary_end;

// 16 KiB, in bss rather than on the stack.
constexpr std::size_t window_records = 1024;

Record window[window_records];
std::size_t window_head;   // where the next record goes
std::size_t window_count;
std::uint32_t window_dropped;

// Records already programmed, always a whole number of pages, and the ones
// waiting for the rest of their page.
std::size_t committed;
Record staging[records_per_page];
std::size_t staged;

const Record* region() {
  return reinterpret_cast<const Record*>(XIP_BASE + region_offset);
}

// Erased flash reads as all ones, which as a timestamp is in 2106 and as a
// float is a NaN.
bool erased(const Record& record) {
  return record.when == 0xffffffffu;
}

bool erase_sector(std::size_t sector) {
  std::uint32_t offset = region_offset + std::uint32_t(sector) * FLASH_SECTOR_SIZE;
  const auto critical_region = [](void* param) {
    flash_range_erase(*static_cast<const std::uint32_t*>(param), FLASH_SECTOR_SIZE);
  };
  return flash_safe_execute(critical_region, &offset, enter_exit_timeout_ms) == PICO_OK;
}

bool program_staging_page() {
  const std::size_t page = committed / records_per_page;

  // The first page of a sector needs the sector erased under it. Doing it here,
  // rather than erasing the whole region up front, trades one long stall for a
  // short one every 2.1 hours.
  if (page % pages_per_sector == 0) {
    if (!erase_sector(page / pages_per_sector)) {
      return false;
    }
  }

  struct Request {
    std::uint32_t offset;
    const std::uint8_t* data;
  };
  Request request = {
      region_offset + std::uint32_t(page) * FLASH_PAGE_SIZE,
      reinterpret_cast<const std::uint8_t*>(staging),
  };
  const auto critical_region = [](void* param) {
    const auto* const it = static_cast<const Request*>(param);
    flash_range_program(it->offset, it->data, FLASH_PAGE_SIZE);
  };
  if (flash_safe_execute(critical_region, &request, enter_exit_timeout_ms) != PICO_OK) {
    return false;
  }

  committed += records_per_page;
  staged = 0;
  return true;
}

void adc_enable(bool enabled) {
  if (enabled) {
    hw_set_bits(&adc_hw->cs, ADC_CS_EN_BITS);
    while (!(adc_hw->cs & ADC_CS_READY_BITS)) {
      tight_loop_contents();
    }
  } else {
    hw_clear_bits(&adc_hw->cs, ADC_CS_EN_BITS);
  }
}

}  // namespace

bool init() {
  adc_gpio_init(peripherals.vbat_sense_gpio);
  // Reset the block into a known state, then leave it disabled until a
  // measurement wants it.
  adc_init();
  adc_select_input(peripherals.vbat_sense_gpio - 26);
  adc_enable(false);

  // Refuse to write over the program rather than assert: a build that grows
  // past the region should lose its statistics, not its ability to boot.
  const auto binary_end =
      std::uint32_t(reinterpret_cast<std::uintptr_t>(&__flash_binary_end) - XIP_BASE);
  if (binary_end > region_offset) {
    committed = region_records;
    staged = 0;
    return false;
  }

  // Append-only, so the first erased record is the end. Find the sector by its
  // first record -- 1024 reads of cached XIP -- then walk it record by record.
  const Record* const base = region();
  std::size_t sector = 0;
  while (sector < region_sectors && !erased(base[sector * records_per_sector])) {
    ++sector;
  }
  if (sector == region_sectors) {
    committed = region_records;
    staged = 0;
    return true;
  }
  // The end is in the sector *before* the first wholly erased one: that is the
  // partially written one. Walking the erased sector instead would round the
  // frontier up to this boundary and orphan the tail of the previous sector --
  // a hole of erased records that every later dump would carry.
  std::size_t index = sector == 0 ? 0 : (sector - 1) * records_per_sector;
  while (index < region_records && !erased(base[index])) {
    ++index;
  }
  // Only whole pages are ever programmed, so this is one already.
  committed = index;
  staged = 0;
  return true;
}

Record measure(std::uint32_t when) {
  adc_enable(true);
  // Throw one away: the block has just been powered up, and the sample
  // capacitor has just been switched onto a 500 kOhm source.
  (void)adc_read();

  std::uint64_t sum = 0;
  std::uint64_t sum_of_squares = 0;
  std::uint16_t smallest = 0xffff;
  std::uint16_t largest = 0;
  for (unsigned i = 0; i < samples_per_record; ++i) {
    const std::uint16_t sample = adc_read();
    sum += sample;
    sum_of_squares += std::uint64_t(sample) * sample;
    if (sample < smallest) {
      smallest = sample;
    }
    if (sample > largest) {
      largest = sample;
    }
  }

  adc_enable(false);

  constexpr std::uint64_t n = samples_per_record;
  // n*sum_of_squares - sum^2, which is exact in 64 bits for 12-bit samples and
  // avoids the cancellation that (mean of squares - square of mean) suffers.
  const std::uint64_t scaled_variance = n * sum_of_squares - sum * sum;

  Record record;
  record.when = when;
  record.mean = float(double(sum) / double(n));
  record.stddev = float(std::sqrt(double(scaled_variance) / (double(n) * double(n - 1))));
  record.min = smallest;
  record.max = largest;
  return record;
}

bool append(const Record& record) {
  window[window_head] = record;
  window_head = (window_head + 1) % window_records;
  if (window_count < window_records) {
    ++window_count;
  } else {
    ++window_dropped;
  }

  if (committed + staged >= region_records) {
    return true; // the region is full; memory keeps going
  }
  staging[staged++] = record;
  if (staged == records_per_page) {
    return program_staging_page();
  }
  return true;
}

std::size_t memory_size() {
  return window_count;
}

std::size_t memory_capacity() {
  return window_records;
}

const Record& memory_at(std::size_t index) {
  // `window_head` is one past the newest, so it is also the oldest once full.
  const std::size_t oldest = (window_head + window_records - window_count) % window_records;
  return window[(oldest + index) % window_records];
}

std::uint32_t memory_dropped() {
  return window_dropped;
}

void memory_clear() {
  window_head = 0;
  window_count = 0;
  window_dropped = 0;
}

std::size_t flash_size() {
  return committed;
}

const Record& flash_at(std::size_t index) {
  return region()[index];
}

std::size_t flash_capacity() {
  return region_records;
}

bool flash_is_full() {
  return committed + staged >= region_records;
}

bool flash_clear() {
  for (std::size_t sector = 0; sector < region_sectors; ++sector) {
    if (!erase_sector(sector)) {
      return false;
    }
  }
  committed = 0;
  staged = 0;
  return true;
}

}  // namespace vbat
