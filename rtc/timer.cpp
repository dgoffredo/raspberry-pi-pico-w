#include <pico/async_context_poll.h>
#include <pico/critical_section.h>
#include <pico/stdlib.h>
#include <pico/time.h>

#include <hardware/gpio.h>
#include <hardware/i2c.h>

#include <tusb.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace {

constexpr std::uint8_t device_address = 0x68;

constexpr uint sda_pin = 16;
constexpr uint scl_pin = 17;
constexpr uint alarm_pin = 15;

constexpr unsigned i2c_clock_hz = 400 * 1000;
constexpr uint i2c_timeout_us = 10 * 1000;

constexpr std::uint8_t seconds_register = 0x00;
constexpr std::uint8_t alarm1_seconds_register = 0x07;
constexpr std::uint8_t control_register = 0x0e;
constexpr std::uint8_t status_register = 0x0f;

constexpr std::uint8_t alarm_mask_bit = 0x80;
constexpr std::uint8_t control_intcn = 0x04;
constexpr std::uint8_t control_a1ie = 0x01;
constexpr std::uint8_t status_a1f = 0x01;
constexpr std::uint8_t status_a2f = 0x02;
constexpr std::uint8_t status_osf = 0x80;
constexpr std::uint8_t month_century = 0x80;

constexpr std::size_t input_capacity = 128;
constexpr std::size_t line_capacity = 128;
constexpr const char *prompt = "pico> ";

constexpr char key_backspace = 0x08;
constexpr char key_delete = 0x7f;
constexpr char key_escape = 0x1b;
constexpr char key_interrupt = 0x03;
constexpr char key_kill = 0x15;

struct DateTime {
  int year;
  int month;
  int day;
  int day_of_week;
  int hour;
  int minute;
  int second;
};

bool write_registers(std::uint8_t first, const std::uint8_t *values,
                     std::size_t count) {
  std::uint8_t message[8];
  if (count + 1 > sizeof message) {
    return false;
  }
  message[0] = first;
  std::memcpy(message + 1, values, count);

  const int rc = i2c_write_timeout_us(i2c0, device_address, message, count + 1,
                                      false, i2c_timeout_us);
  return rc == static_cast<int>(count + 1);
}

bool read_registers(std::uint8_t first, std::uint8_t *values,
                    std::size_t count) {
  int rc = i2c_write_timeout_us(i2c0, device_address, &first, 1, true,
                                i2c_timeout_us);
  if (rc != 1) {
    return false;
  }

  rc = i2c_read_timeout_us(i2c0, device_address, values, count, false,
                           i2c_timeout_us);
  return rc == static_cast<int>(count);
}

bool update_register(std::uint8_t address, std::uint8_t clear,
                     std::uint8_t set) {
  std::uint8_t value;
  if (!read_registers(address, &value, 1)) {
    return false;
  }

  value = (value & ~clear) | set;
  return write_registers(address, &value, 1);
}

bool configure_alarm() {
  const std::uint8_t masks[4] = {alarm_mask_bit, alarm_mask_bit, alarm_mask_bit,
                                 alarm_mask_bit};
  if (!write_registers(alarm1_seconds_register, masks, sizeof masks)) {
    return false;
  }

  const std::uint8_t control = control_intcn | control_a1ie;
  if (!write_registers(control_register, &control, 1)) {
    return false;
  }

  return update_register(status_register, status_a1f | status_a2f, 0);
}

int from_bcd(std::uint8_t value) {
  return (value >> 4) * 10 + (value & 0x0f);
}

DateTime decode_time(const std::uint8_t (&raw)[7]) {
  DateTime when;
  when.second = from_bcd(raw[0] & 0x7f);
  when.minute = from_bcd(raw[1] & 0x7f);
  when.hour = from_bcd(raw[2] & 0x3f);
  when.day_of_week = raw[3] & 0x07;
  when.day = from_bcd(raw[4] & 0x3f);
  when.month = from_bcd(raw[5] & 0x1f);
  when.year = ((raw[5] & month_century) ? 1900 : 2000) + from_bcd(raw[6]);
  return when;
}

std::uint8_t to_bcd(int value) {
  return static_cast<std::uint8_t>(((value / 10) << 4) | (value % 10));
}

bool is_leap_year(int year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

int days_in_month(int year, int month) {
  static const int lengths[12] = {31, 28, 31, 30, 31, 30,
                                  31, 31, 30, 31, 30, 31};
  if (month == 2 && is_leap_year(year)) {
    return 29;
  }
  return lengths[month - 1];
}

int compute_day_of_week(int year, int month, int day) {
  static const int offsets[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  const int shifted = year - (month < 3 ? 1 : 0);
  const int sunday_based = (shifted + shifted / 4 - shifted / 100 +
                            shifted / 400 + offsets[month - 1] + day) %
                           7;
  return sunday_based + 1;
}

bool parse_number(std::string_view text, std::size_t offset, std::size_t width,
                  int &result) {
  int value = 0;
  for (std::size_t i = 0; i < width; ++i) {
    const char ch = text[offset + i];
    if (ch < '0' || ch > '9') {
      return false;
    }
    value = value * 10 + (ch - '0');
  }
  result = value;
  return true;
}

bool parse_datetime(std::string_view text, DateTime &when) {
  if (text.size() != 19 || text[4] != '-' || text[7] != '-' ||
      (text[10] != 'T' && text[10] != ' ') || text[13] != ':' ||
      text[16] != ':') {
    return false;
  }

  if (!parse_number(text, 0, 4, when.year) ||
      !parse_number(text, 5, 2, when.month) ||
      !parse_number(text, 8, 2, when.day) ||
      !parse_number(text, 11, 2, when.hour) ||
      !parse_number(text, 14, 2, when.minute) ||
      !parse_number(text, 17, 2, when.second)) {
    return false;
  }

  if (when.year < 1900 || when.year > 2099 || when.month < 1 ||
      when.month > 12 || when.day < 1 ||
      when.day > days_in_month(when.year, when.month) || when.hour > 23 ||
      when.minute > 59 || when.second > 59) {
    return false;
  }

  when.day_of_week = compute_day_of_week(when.year, when.month, when.day);
  return true;
}

bool set_time(const DateTime &when) {
  const bool nineteen_hundreds = when.year < 2000;
  const std::uint8_t month =
      to_bcd(when.month) | (nineteen_hundreds ? month_century : 0);

  const std::uint8_t values[7] = {
      to_bcd(when.second),
      to_bcd(when.minute),
      to_bcd(when.hour),
      static_cast<std::uint8_t>(when.day_of_week),
      to_bcd(when.day),
      month,
      to_bcd(when.year - (nineteen_hundreds ? 1900 : 2000))};

  if (!write_registers(seconds_register, values, sizeof values)) {
    return false;
  }

  return update_register(status_register, status_osf, 0);
}

async_context_t *main_context = nullptr;
async_when_pending_worker_t alarm_worker = {};
async_when_pending_worker_t editor_worker = {};
async_when_pending_worker_t command_worker = {};

bool count_seconds = false;

critical_section_t input_lock;
char input_buffer[input_capacity];
std::size_t input_filled = 0;
std::size_t input_read = 0;
bool input_overflowed = false;

enum class EscapeState { none, escape, control_sequence };

char edit_buffer[line_capacity];
std::size_t edit_length = 0;
std::size_t edit_cursor = 0;
EscapeState escape_state = EscapeState::none;
bool skip_line_feed = false;

char line_buffer[line_capacity];
std::size_t line_length = 0;
bool line_ready = false;

void handle_command(std::string_view line) {
  std::printf("command: \"%.*s\"\n", static_cast<int>(line.size()),
              line.data());
  constexpr std::string_view set_datetime = "set datetime ";

  if (line == "start count") {
    count_seconds = true;
  } else if (line == "stop count") {
    count_seconds = false;
  } else if (line.substr(0, set_datetime.size()) == set_datetime) {
    // note for future self:
    //
    //     $ setting() { date --iso=s | sed 's/[+-]..:..$//; s/^/set datetime /'; }
    //     $ cmd=$(setting); while true; do newcmd=$(setting); if [ "$newcmd" != "$cmd" ]; then echo "$newcmd"; break; fi; done >/dev/ttyACM0
    //
    DateTime when;
    if (!parse_datetime(line.substr(set_datetime.size()), when)) {
      std::printf("expected a datetime like 2026-07-29T02:12:37, "
                  "with a year from 1900 to 2099\n");
    } else if (!set_time(when)) {
      std::printf("unable to set the time\n");
    } else {
      std::printf("clock set\n");
    }
  } else {
    std::printf("unrecognized command\n");
  }
}

void erase_line() { std::printf("\r\x1b[K"); }

void draw_line() {
  std::printf("%s%.*s", prompt, static_cast<int>(edit_length), edit_buffer);
  const std::size_t tail = edit_length - edit_cursor;
  if (tail > 0) {
    std::printf("\x1b[%uD", static_cast<unsigned>(tail));
  }
}

void redraw_tail() {
  const std::size_t tail = edit_length - edit_cursor;
  std::printf("%.*s \x1b[%uD", static_cast<int>(tail), edit_buffer + edit_cursor,
              static_cast<unsigned>(tail + 1));
}

void insert_character(char ch) {
  if (edit_length + 1 >= line_capacity) {
    return;
  }
  std::memmove(edit_buffer + edit_cursor + 1, edit_buffer + edit_cursor,
               edit_length - edit_cursor);
  edit_buffer[edit_cursor] = ch;
  ++edit_length;
  ++edit_cursor;

  std::putchar(ch);
  redraw_tail();
}

void delete_before_cursor() {
  if (edit_cursor == 0) {
    return;
  }
  std::memmove(edit_buffer + edit_cursor - 1, edit_buffer + edit_cursor,
               edit_length - edit_cursor);
  --edit_length;
  --edit_cursor;

  std::putchar('\b');
  redraw_tail();
}

void reset_line() {
  edit_length = 0;
  edit_cursor = 0;
}

void finish_line() {
  std::putchar('\n');
  std::memcpy(line_buffer, edit_buffer, edit_length);
  line_length = edit_length;
  line_ready = true;
  reset_line();
}

void handle_control_sequence(char final) {
  switch (final) {
  case 'D':
    if (edit_cursor > 0) {
      --edit_cursor;
      std::printf("\x1b[D");
    }
    break;
  case 'C':
    if (edit_cursor < edit_length) {
      ++edit_cursor;
      std::printf("\x1b[C");
    }
    break;
  case 'H':
    edit_cursor = 0;
    erase_line();
    draw_line();
    break;
  case 'F':
    edit_cursor = edit_length;
    erase_line();
    draw_line();
    break;
  default:
    break;
  }
}

void handle_byte(char ch) {
  switch (escape_state) {
  case EscapeState::escape:
    escape_state = (ch == '[' || ch == 'O') ? EscapeState::control_sequence
                                            : EscapeState::none;
    return;
  case EscapeState::control_sequence:
    if (ch >= 0x40 && ch <= 0x7e) {
      handle_control_sequence(ch);
      escape_state = EscapeState::none;
    }
    return;
  case EscapeState::none:
    break;
  }

  const bool was_return = skip_line_feed;
  skip_line_feed = false;

  if (ch == '\n' && was_return) {
    return;
  }

  if (ch == key_escape) {
    escape_state = EscapeState::escape;
  } else if (ch == '\r' || ch == '\n') {
    skip_line_feed = ch == '\r';
    finish_line();
  } else if (ch == key_delete || ch == key_backspace) {
    delete_before_cursor();
  } else if (ch == key_kill) {
    reset_line();
    erase_line();
    draw_line();
  } else if (ch == key_interrupt) {
    std::printf("^C\n");
    reset_line();
    draw_line();
  } else if (ch >= 0x20 && ch <= 0x7e) {
    insert_character(ch);
  }
}

void handle_alarm(async_context_t *context,
                  async_when_pending_worker_t *worker) {
  bool printed = false;

  if (!update_register(status_register, status_a1f, 0)) {
    erase_line();
    std::printf("unable to acknowledge the alarm\n");
    printed = true;
  }

  std::uint8_t raw[7];
  if (read_registers(seconds_register, raw, sizeof raw)) {
    if (count_seconds) {
      const DateTime now = decode_time(raw);
      erase_line();
      std::printf("%04d-%02d-%02d %02d:%02d:%02d (weekday %d)\n", now.year,
                  now.month, now.day, now.hour, now.minute, now.second,
                  now.day_of_week);
      printed = true;
    }
  } else {
    erase_line();
    std::printf("unable to read the time\n");
    printed = true;
  }

  if (printed) {
    draw_line();
    std::fflush(stdout);
  }

  if (!gpio_get(alarm_pin)) {
    async_context_set_work_pending(context, worker);
  }
}

void handle_alarm_irq(uint, std::uint32_t) {
  async_context_set_work_pending(main_context, &alarm_worker);
}

void handle_stdin(void *) {
  char chunk[32];
  const int rc = stdio_get_until(chunk, sizeof chunk, get_absolute_time());
  if (rc <= 0) {
    return;
  }

  critical_section_enter_blocking(&input_lock);
  for (int i = 0; i < rc; ++i) {
    if (input_filled == input_capacity) {
      input_overflowed = true;
      break;
    }
    input_buffer[input_filled++] = chunk[i];
  }
  critical_section_exit(&input_lock);

  async_context_set_work_pending(main_context, &editor_worker);
}

void handle_editor(async_context_t *context,
                   async_when_pending_worker_t *worker) {
  for (;;) {
    if (line_ready) {
      async_context_set_work_pending(context, &command_worker);
      async_context_set_work_pending(context, worker);
      break;
    }

    char ch = 0;
    bool have = false;
    bool overflowed = false;

    critical_section_enter_blocking(&input_lock);
    if (input_read < input_filled) {
      ch = input_buffer[input_read++];
      have = true;
    } else {
      input_read = 0;
      input_filled = 0;
      overflowed = input_overflowed;
      input_overflowed = false;
    }
    critical_section_exit(&input_lock);

    if (have) {
      handle_byte(ch);
      continue;
    }

    if (overflowed) {
      erase_line();
      std::printf("input too long; discarded\n");
      reset_line();
      escape_state = EscapeState::none;
      draw_line();
    }
    break;
  }

  std::fflush(stdout);
}

void handle_line(async_context_t *, async_when_pending_worker_t *) {
  if (!line_ready) {
    return;
  }

  if (line_length > 0) {
    handle_command(std::string_view(line_buffer, line_length));
  }

  line_length = 0;
  line_ready = false;
  draw_line();
  std::fflush(stdout);
}

} // namespace

int main() {
  stdio_init_all();

  for (int i = 0; i < 4 && !tud_cdc_connected(); ++i) {
    sleep_ms(1000);
  }
  std::printf("Thanks for coming along.\n");

  i2c_init(i2c0, i2c_clock_hz);
  gpio_set_function(sda_pin, GPIO_FUNC_I2C);
  gpio_set_function(scl_pin, GPIO_FUNC_I2C);
  gpio_pull_up(sda_pin);
  gpio_pull_up(scl_pin);

  gpio_init(alarm_pin);
  gpio_set_dir(alarm_pin, GPIO_IN);
  gpio_pull_up(alarm_pin);

  critical_section_init(&input_lock);

  async_context_poll_t context = {};
  if (!async_context_poll_init_with_defaults(&context)) {
    std::printf("unable to initialize the async context\n");
    return 1;
  }

  main_context = &context.core;
  alarm_worker.do_work = handle_alarm;
  editor_worker.do_work = handle_editor;
  command_worker.do_work = handle_line;

  if (!async_context_add_when_pending_worker(main_context, &alarm_worker) ||
      !async_context_add_when_pending_worker(main_context, &editor_worker) ||
      !async_context_add_when_pending_worker(main_context, &command_worker)) {
    std::printf("unable to register the workers\n");
    return 1;
  }

  if (!configure_alarm()) {
    std::printf("unable to configure the alarm\n");
    return 1;
  }

  gpio_set_irq_enabled_with_callback(alarm_pin, GPIO_IRQ_EDGE_FALL, true,
                                     handle_alarm_irq);

  stdio_set_chars_available_callback(handle_stdin, nullptr);

  if (!gpio_get(alarm_pin)) {
    async_context_set_work_pending(main_context, &alarm_worker);
  }

  draw_line();
  std::fflush(stdout);

  for (;;) {
    async_context_poll(main_context);
    async_context_wait_for_work_ms(main_context, 1000);
  }
}
