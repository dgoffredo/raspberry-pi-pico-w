#include <pico/async_context_poll.h>
#include <pico/stdlib.h>
#include <pico/time.h>

#include <hardware/gpio.h>
#include <hardware/i2c.h>

#include <tusb.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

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
  when.year = 2000 + from_bcd(raw[6]);
  return when;
}

async_context_t *alarm_context = nullptr;
async_when_pending_worker_t alarm_worker = {};

void handle_alarm(async_context_t *context,
                  async_when_pending_worker_t *worker) {
  if (!update_register(status_register, status_a1f, 0)) {
    std::printf("unable to acknowledge the alarm\n");
  }

  std::uint8_t raw[7];
  if (read_registers(seconds_register, raw, sizeof raw)) {
    const DateTime now = decode_time(raw);
    std::printf("%04d-%02d-%02d %02d:%02d:%02d (weekday %d)\n", now.year,
                now.month, now.day, now.hour, now.minute, now.second,
                now.day_of_week);
  } else {
    std::printf("unable to read the time\n");
  }

  if (!gpio_get(alarm_pin)) {
    async_context_set_work_pending(context, worker);
  }
}

void handle_alarm_irq(uint, std::uint32_t) {
  async_context_set_work_pending(alarm_context, &alarm_worker);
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

  async_context_poll_t context = {};
  if (!async_context_poll_init_with_defaults(&context)) {
    std::printf("unable to initialize the async context\n");
    return 1;
  }

  alarm_context = &context.core;
  alarm_worker.do_work = handle_alarm;
  if (!async_context_add_when_pending_worker(alarm_context, &alarm_worker)) {
    std::printf("unable to register the alarm worker\n");
    return 1;
  }

  if (!configure_alarm()) {
    std::printf("unable to configure the alarm\n");
    return 1;
  }

  gpio_set_irq_enabled_with_callback(alarm_pin, GPIO_IRQ_EDGE_FALL, true,
                                     handle_alarm_irq);

  if (!gpio_get(alarm_pin)) {
    async_context_set_work_pending(alarm_context, &alarm_worker);
  }

  for (;;) {
    async_context_poll(alarm_context);
    async_context_wait_for_work_ms(alarm_context, 1000);
  }
}
