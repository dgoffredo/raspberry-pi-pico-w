#include "button.h"

#include <cstdio>
#include <iterator>

Button button {
  .worker = {
    .next = nullptr, // private to the async_context's linked list
    .do_work = &Button::do_work,
    .work_pending = false,
    .user_data = nullptr, // will cast instead
  },
  .ctx = nullptr, // initialized in `main()`
  .gpio = 15,
  .event_count = 0,
  .events = {},
  .previous = nil_time,
  .next_write = 0,
  .next_read = 0,
  .state = Button::up,
  .on_press = {} // installed in `main()`
};

void Button::do_work(async_context_t*, async_when_pending_worker_t* worker) {
  auto& button = *reinterpret_cast<Button*>(worker);
  std::printf("Button event %d with masks:", button.event_count);
  absolute_time_t time = button.previous;
  for (
      int i = 0;
      button.next_read != button.next_write;
      button.next_read = (button.next_read + 1) % std::size(button.events), ++i) {
    auto new_time = button.events[button.next_read].when;
    int millis = absolute_time_diff_us(time, new_time) / 1000;
    auto mask = button.events[button.next_read].mask;
    if (is_nil_time(time) || millis > 50) {
      std::printf(" [%d %lu]", millis, mask);
      // GPIO_IRQ_EDGE_FALL = 0x4u, GPIO_IRQ_EDGE_RISE = 0x8u
      // Assuming button connects GPIO to ground.
      if (button.state == Button::up && (mask & 4)) {
        button.state = Button::down;
      } else if (button.state == Button::down && (mask & 8)) {
        button.state = Button::up;
        // Consider this a button press.
        std::printf("!");
        if (button.on_press) {
          button.on_press();
        }
      }
    }
    time = new_time;
  }
  button.previous = time;
  std::printf("\n");
}

void gpio_irq_handler(uint gpio, uint32_t event_mask) {
  static int event_count = 0;
  if (gpio != button.gpio) {
    return;
  }

  button.event_count = ++event_count;
  button.events[button.next_write] = Button::Event{
    .when = get_absolute_time(),
    .mask = event_mask
  };
  button.next_write = (button.next_write + 1) % std::size(button.events);

  async_context_set_work_pending(button.ctx, &button.worker);
}
