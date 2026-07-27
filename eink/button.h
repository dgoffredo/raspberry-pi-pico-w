#pragma once

#include <picoro/gpio.h>

#include <coroutine>

class Button : public picoro::GPIOSubscriber {
public:
  const unsigned gpio;
  absolute_time_t previous;
  enum { up, down } state;
  bool pending;
  std::coroutine_handle<> continuation;

  struct Options {
    async_context_t* ctx;
    unsigned gpio_pin;
  };

  explicit Button(Options options)
  : gpio(options.gpio_pin), previous(nil_time), state(up), pending(false) {
    gpio_set_function(gpio, GPIO_FUNC_SIO);
    gpio_set_dir(gpio, GPIO_IN);
    gpio_pull_up(gpio);

    picoro::gpio_subscribe(options.ctx, gpio, *this);
  }

  Result handle_events(std::span<const picoro::GPIOEvent> events) override {
    for (const auto& [when, mask] : events) {
      // std::cout << when << ' ' << mask << '\n';
      const int millis = absolute_time_diff_us(previous, when) / 1000;
      if (is_nil_time(previous) || millis > 50) {
        // Assuming button connects GPIO to ground.
        if (state == up && (mask & GPIO_IRQ_EDGE_FALL)) {
          state = down;
        } else if (state == down && (mask & GPIO_IRQ_EDGE_RISE)) {
          state = up;
          // Consider this a button press.
          if (auto coro = continuation) {
            pending = false;
            continuation = std::coroutine_handle<>();
            coro.resume();
          } else {
            pending = true;
          }
        }
      }
      previous = when;
    }
    return keep_me;
  }

  bool await_ready() {
    return std::exchange(pending, false);
  }
  void await_suspend(std::coroutine_handle<> then) {
    continuation = then;
  }
  void await_resume() {
  }
};
