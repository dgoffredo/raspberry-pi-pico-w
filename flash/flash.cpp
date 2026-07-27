#include <algorithm>
#include <cassert>
#include <cstdint>
#include <functional>
#include <limits>
#include <type_traits>

#include <hardware/flash.h>
#include <pico/flash.h>
#include <pico/stdlib.h>
#include <tusb.h>

const std::uint32_t sequence[] = {
  1,
  1,
  2,
  4,
  9,
  21,
  51,
  127,
  323,
  835,
  2'188,
  5'798,
  15'511,
  41'835,
  113'634,
  310'572,
  853'467,
  2'356'779,
  6'536'382,
  18'199'284,
  50'852'019,
  142'547'559,
  400'763'223,
  1'129'760'415,
  3'192'727'797
};

template<class... Ts>
struct overloaded : Ts... {
    using Ts::operator()...;
};

template<class... Ts>
overloaded(Ts...) -> overloaded<Ts...>;

template <typename T>
requires (std::is_trivially_copyable_v<T> &&
    alignof(T) >= alignof(std::uint16_t) &&
    sizeof(T) % sizeof(std::uint16_t) == 0)
bool isErased(const T& value) {
        // If all of the bits are 1, then it's erased.
        const auto* const begin = reinterpret_cast<const std::uint16_t*>(&value);
        const auto* const end = begin + sizeof(T)/sizeof(*begin);
        constexpr auto all1s = std::numeric_limits<std::uint16_t>::max();
        return std::all_of(begin, end, [](std::uint16_t chunk) { return chunk == all1s; });
}

constexpr struct {
    size_t size = PICO_FLASH_SIZE_BYTES; // either 2 MB (pico 1) or 4 MB (pico 2)
    size_t pageSize = FLASH_PAGE_SIZE; // 256 bytes
    size_t sectorSize = FLASH_SECTOR_SIZE; // 4096 bytes
} flash = {};

struct JournalInfo {
    // Magic value used to detect whether there's a journal on the flash drive:
    // {'C', 'O', '2', 'J'}, i.e. CO₂ journal.
    char magic[4];
     // The journal format version. Newer programs can read older journals, but older programs can't
     // read newer journals.
    std::uint16_t version;
    std::uint16_t capacityInSectors;
};

struct CO2Concentration {
    std::uint16_t ppm : 13;
};
struct Brightness {
    std::uint16_t magnitude : 4;
};
struct Reserved {};
struct Erased{};

// [0, 2**13) -> CO2 measurement
// [2**13, 2**13 + 16) -> 7-segment display brightness
// [2**13 + 16, 2**16 - 1) -> reserved
// 2**16 - 1 -> erased
struct EventRecord {
    std::uint16_t raw;

    auto visit(auto&& visitor) const {
        constexpr std::uint16_t co2Cutoff = 1<<13;
        if (raw == std::numeric_limits<std::uint16_t>::max()) {
            return visitor(Erased{});
        } else if (raw < co2Cutoff) {
            return visitor(CO2Concentration{.ppm=raw});
        } else if (raw < co2Cutoff + 16) {
            return visitor(Brightness{.magnitude=std::uint16_t(raw - co2Cutoff)});
        } else {
            return visitor(Reserved{});
        }
    }
};

struct PageHeader {
    // The program collects measurements in memory until FLASH_PAGE_SIZE of data has been collected,
    // then writes all of those measurements to flash at once. Contiguous pages written during the
    // same power cycle share a clock (see tickSecondsOfFirstMeasurement, below). However, when the
    // chip power cycles, the clock resets. At boot, the program scans flash for the most recently
    // written page and sets its isLastPageWrittenBeforePowerDown bit to 1. This determines which
    // tickSecondsOfFirstMeasurement values can be compared with each other.
    bool isLastPageWrittenBeforePowerDown : 1;
    // tickSecondsOfFirstMeasurement is the number of seconds since boot that had elapsed when the
    // first measurement of this page was taken. It's used to account for time drift when multiple
    // pages worth of measurements are written within one power cycle.
    // This will overflow if the microcontroller runs continuously for over 34 years.
    std::uint32_t tickSecondsOfFirstMeasurement : 31;
};

struct Page {
    PageHeader header;
    EventRecord events[(flash.pageSize-sizeof(PageHeader))/sizeof(EventRecord)];
};
static_assert(sizeof(Page) == flash.pageSize);

struct SectorHeader {
    // journalInfo is repeated in every sector.
    JournalInfo journalInfo;
    // The SectorHeader (which contains a SectorInfo) is page aligned and contains event records,
    // and so includes page info.
    PageHeader pageHeader;
    // When the first page of EventRecord is programmed for a newly erased flash sector, the
    // SectorHeader is first written, with the EventRecord values following.
    // The sequenceNumber is a counter of how often this has happened in the entire persistent
    // history of the microcontroller. This way we can find the most recent sector via the maximum
    // sequence number.
    // If one measurement is taken every 5 seconds, then the sequence number will overflow after
    // pow(2, 31) * 5 * (FLASH_SECTOR_SIZE - sizeof(SectorHeader))/sizeof(EventRecord)
    // seconds of measurements, which is about 695,467 years.
    // File a bug report if this happens.
    std::uint32_t sequenceNumber;
    // Number of sectors between the beginning of the journal circular buffer and this sector.
    std::uint16_t sectorOffset;
    // as many events as fit in the rest of the page
    EventRecord events[(flash.pageSize-(8+4+4+2))/sizeof(EventRecord)];
};
static_assert(sizeof(SectorHeader) == flash.pageSize);

struct Sector {
    SectorHeader header;
    Page pages[(flash.sectorSize-sizeof(SectorHeader))/sizeof(Page)];
};
static_assert(sizeof(Sector) == flash.sectorSize);

Sector& mostRecentSector(char* journalBegin, char* journalEnd) {
    // non-empty, sector-aligned
    assert(journalBegin != journalEnd);
    assert(std::intptr_t(journalBegin) % flash.sectorSize == 0);
    assert((journalEnd - journalBegin) % flash.sectorSize == 0);

    // - search for first erased sector, keeping track of sequence numbers
    // - found an erased sector?
    //     - if we're at journalBegin, then return the erased sector
    //     - if we're not at journalBegin, then it's the previous sector
    // - no erased sector?
    //     - it's the sector with the largest sequence number
    Sector* withMaxSeq = nullptr;
    std::uint32_t maxSeq;
    auto* const begin = reinterpret_cast<Sector*>(journalBegin);
    auto* const end = reinterpret_cast<Sector*>(journalEnd);
    auto sector = begin;
    for (; sector != end && !isErased(sector); ++sector) {
        if (!withMaxSeq || sector->header.sequenceNumber > maxSeq) {
            withMaxSeq = sector;
            maxSeq = sector->header.sequenceNumber;
        }
    }

    if (sector == begin) {
        return *sector;
    } else if (sector != end) {
        return *(sector - 1);
    } else {
        return *withMaxSeq;
    }
}


int main() {
  stdio_init_all();

  // Wait for the host to attach to the USB terminal (e.g. ttyACM0).
  // Give up after 10 seconds.
  for (int i = 0; i < 10 && !tud_cdc_connected(); ++i) {
    sleep_ms(1000);
  }

  printf("flash size: %d (0x%X)\n"
    "page size: %d (0x%X)\n"
    "sector size: %d (0x%X)\n"
    "\n",
    int(flash.size), int(flash.size),
    int(flash.pageSize), int(flash.pageSize),
    int(flash.sectorSize), int(flash.sectorSize));
  //size_t size = PICO_FLASH_SIZE_BYTES; // either 2 MB (pico 1) or 4 MB (pico 2)
  //size_t pageSize = FLASH_PAGE_SIZE; // 256 bytes
  //size_t sectorSize = FLASH_SECTOR_SIZE; // 4096 bytes

  const auto flash_begin = reinterpret_cast<const std::uint32_t*>(XIP_BASE);
  const auto one_meg_later = flash_begin + (1 << 17);
  auto searcher = std::boyer_moore_horspool_searcher(std::begin(sequence), std::end(sequence));
  auto found = std::search(flash_begin, one_meg_later, searcher);
  if (found == one_meg_later) {
    printf("Sequence not found.\n");
  } else {
    printf("Sequence found %d bytes from the beginning of flash.\n", (found - flash_begin)*4);
  }

  auto main_addr = reinterpret_cast<const char*>(&main);
  auto flash_addr = reinterpret_cast<const char *>(flash_begin);
  printf("For comparison, &main is %d bytes from the beginning of flash.\n", main_addr - flash_addr);

  printf("  0 1 2 3 4 5 6 7 8 9 A B C D E F\n");
  for (int high = 0; high < 0x10; ++high) {
    printf("%X ", high);
    for (int low = 0; low < 0x10; ++low) {
      const auto address = reinterpret_cast<const char*>(XIP_BASE + flash.size - 1024*1024 + ((high << 4) | low) * flash.sectorSize);
      const auto& sector = *reinterpret_cast<const Sector*>(address);
      printf("%s ", isErased(sector) ? "x" : "!");
    }
    printf("\n");
  }

  // Is the first sector one megabyte from the end of flash erased?
  const std::uint32_t journalSize = 1024*1024;
  const std::uint32_t journalFlashOffset = flash.size - journalSize;
  const auto journalBegin = reinterpret_cast<const char*>(XIP_BASE + journalFlashOffset);
  const auto journalEnd = journalBegin + journalSize;
  const auto& sector = *reinterpret_cast<const Sector*>(journalBegin);
  const bool firstIsErased = isErased(sector);
  printf("Is the first sector one megabyte from the end of flash erased? %s\n", firstIsErased ? "yes" : "no");

  if (firstIsErased) {
    const std::uint16_t all1s = std::numeric_limits<std::uint16_t>::max();
    const auto& erased = *reinterpret_cast<const EventRecord*>(&all1s);
    SectorHeader header = {
      .journalInfo = {
        .magic = {'C', 'O', '2', 'J'},
        .version = 1,
        .capacityInSectors = 1024*1024/flash.sectorSize, // 256
      },
      .pageHeader = {
        .isLastPageWrittenBeforePowerDown = false,
        .tickSecondsOfFirstMeasurement = 1337
      },
      .sequenceNumber = 0,
      .sectorOffset = 0,
      .events = {erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased, erased},
    };

    printf("Writing sector header...\n");
    uint32_t interrupts = save_and_disable_interrupts();
    flash_range_program(journalFlashOffset, reinterpret_cast<std::uint8_t*>(&header), sizeof header);
    restore_interrupts(interrupts);
    printf("Finished writing sector header.\n");
  } else {
    const auto& header = *reinterpret_cast<const SectorHeader*>(journalBegin);
    printf(
      "journal sector header:\n"
      "    magic: %*s\n"
      "    version: %u\n"
      "    capacityInSectors: %u\n"
      "    isLastPageWrittenBeforePowerDown: %s\n"
      "    tickSecondsOfFirstMeasurement: %u\n"
      "    sequenceNumber: %u\n"
      "    sectorOffset: %u\n",
      4, header.journalInfo.magic,
      unsigned(header.journalInfo.version),
      unsigned(header.journalInfo.capacityInSectors),
      header.pageHeader.isLastPageWrittenBeforePowerDown ? "true" : "false",
      unsigned(header.pageHeader.tickSecondsOfFirstMeasurement),
      unsigned(header.sequenceNumber),
      unsigned(header.sectorOffset));
  }

  // Print the magic bytes of unerased sectors.
  for (const char *address = journalBegin; address != journalEnd; address += flash.sectorSize) {
      const auto& sector = *reinterpret_cast<const Sector*>(address);
      if (isErased(sector)) {
        continue;
      }
      printf("First four bytes of sector %d: %c %c %c %c\n", (address - journalBegin) / flash.sectorSize, address[0], address[1], address[2], address[3]);
  }

  for (;;) {
      sleep_ms(1000);
      printf(".");
  }
}
