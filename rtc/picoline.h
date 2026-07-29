#pragma once

#include <pico/async_context.h>
#include <pico/critical_section.h>

#include <cstddef>
#include <string_view>

namespace picoline {

inline constexpr std::size_t max_line_length = 128;

class Editor {
public:
  explicit Editor(const char *prompt);

  void feed(char byte);
  void discard_input();

  bool has_line() const;
  std::string_view line() const;
  void release_line();

  void draw_prompt() const;
  void erase_prompt() const;

private:
  enum class Escape { none, introducer, control_sequence };

  void insert(char byte);
  void erase_before_cursor();
  void submit();
  void redraw_after_cursor() const;
  void apply_control_sequence(char final_byte);

  const char *prompt_;

  char edit_[max_line_length];
  std::size_t edit_length_ = 0;
  std::size_t cursor_ = 0;
  Escape escape_ = Escape::none;
  bool skip_line_feed_ = false;

  char line_[max_line_length];
  std::size_t line_length_ = 0;
  bool line_ready_ = false;
};

class Console {
public:
  using CommandHandler = void (*)(std::string_view);

  Console(const char *prompt, CommandHandler on_command);

  bool begin(async_context_t *context);

  class PromptGuard {
  public:
    explicit PromptGuard(const Editor &editor);
    ~PromptGuard();

    PromptGuard(const PromptGuard &) = delete;
    PromptGuard &operator=(const PromptGuard &) = delete;

  private:
    const Editor &editor_;
  };

  [[nodiscard]] PromptGuard hide_prompt() const;

private:
  static constexpr std::size_t input_capacity = 128;

  static void on_chars_available(void *console);
  static void run_editor(async_context_t *context,
                         async_when_pending_worker_t *worker);
  static void run_command(async_context_t *context,
                          async_when_pending_worker_t *worker);

  void receive_from_stdin();
  void edit(async_context_t *context, async_when_pending_worker_t *worker);
  void dispatch();

  Editor editor_;
  CommandHandler on_command_;
  async_context_t *context_ = nullptr;
  async_when_pending_worker_t editor_worker_ = {};
  async_when_pending_worker_t command_worker_ = {};

  critical_section_t lock_ = {};
  char input_[input_capacity];
  std::size_t input_filled_ = 0;
  std::size_t input_read_ = 0;
  bool input_overflowed_ = false;
};

} // namespace picoline
