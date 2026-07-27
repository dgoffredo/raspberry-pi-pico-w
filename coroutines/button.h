#pragma once

#include <pico/async_context.h>
#include <pico/time.h>

#include <cstdint>
#include <functional>

struct Button {
  async_when_pending_worker_t worker;
  async_context_t *ctx;
  std::uint8_t gpio;
  volatile int event_count;

  struct Event {
    absolute_time_t when;
    std::uint32_t mask;
  };

  Event events[8];
  absolute_time_t previous;
  volatile unsigned next_write;
  unsigned next_read;

  enum { up, down } state;

  std::function<void()> on_press;

  static void do_work(async_context_t*, async_when_pending_worker_t*);
};

extern Button button;

void gpio_irq_handler(uint gpio, uint32_t event_mask);
