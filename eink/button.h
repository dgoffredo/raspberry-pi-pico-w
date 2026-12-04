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

  explicit Button(Options options);

  Result handle_events(std::span<const picoro::GPIOEvent> events) override;

  bool await_ready();
  void await_suspend(std::coroutine_handle<> then);
  void await_resume() {}
};
