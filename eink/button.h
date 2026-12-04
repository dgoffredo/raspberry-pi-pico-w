#pragma once

#include <battery.h>
#include <picoro/gpio.h>

#include <coroutine>

// A push button between a GPIO and ground. `co_await` it for the next press,
// which is counted on release.
//
// Presses are dropped while `battery` says the battery is empty. The device is
// shut down then, showing a banner that says so, and a press would otherwise
// reach whoever awaits the button, who would replace the banner, refresh the
// panel, and maybe write flash -- on a cell that has nothing left for any of
// that. A press still wakes the chip, because the pin is still a dormant wake
// source, but only for as long as it takes to ignore it.
class Button : public picoro::GPIOSubscriber {
public:
  const unsigned gpio;
  const battery::Monitor& battery;
  absolute_time_t previous;
  enum { up, down } state;
  bool pending;
  std::coroutine_handle<> continuation;

  struct Options {
    async_context_t* ctx;
    unsigned gpio_pin;
    const battery::Monitor& battery;
  };

  explicit Button(Options options);

  Result handle_events(std::span<const picoro::GPIOEvent> events) override;

  bool await_ready();
  void await_suspend(std::coroutine_handle<> then);
  void await_resume() {}
};
