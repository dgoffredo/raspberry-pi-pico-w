#pragma once

#include <pico/async_context.h>
#include <pico/critical_section.h>

#include <cstddef>
#include <functional>
#include <string_view>

namespace picoline {

inline constexpr std::size_t max_line_length = 128;

class Editor {
public:
  explicit Editor(const char* prompt);

  void feed(char byte);
  void discardInput();

  bool hasLine() const;
  std::string_view line() const;
  void releaseLine();

  void drawPrompt();
  void erasePrompt();
  bool promptDrawn() const;

private:
  enum class Escape { none, introducer, control_sequence };

  void insert(char byte);
  void eraseBeforeCursor();
  void submit();
  void redrawAfterCursor() const;
  void applyControlSequence(char final_byte);

  const char* prompt;

  char edit_buffer[max_line_length];
  std::size_t edit_length = 0;
  std::size_t cursor = 0;
  Escape escape = Escape::none;
  bool skip_line_feed = false;
  bool prompt_drawn = false;

  char line_buffer[max_line_length];
  std::size_t line_length = 0;
  bool line_ready = false;
};

class Console {
public:
  using CommandHandler = std::function<void(Console&, std::string_view)>;

  struct Options {
    const char* prompt;
    CommandHandler on_command;
  };

  explicit Console(Options options);

  bool begin(async_context_t* ctx);

  class PromptGuard {
  public:
    explicit PromptGuard(Editor& editor);
    ~PromptGuard();

    PromptGuard(const PromptGuard&) = delete;
    PromptGuard& operator=(const PromptGuard&) = delete;

  private:
    Editor& editor;
    bool redraw;
  };

  [[nodiscard]] PromptGuard hidePrompt();

  __attribute__((format(printf, 2, 3)))
  int printf(const char* format, ...);

private:
  static constexpr std::size_t input_capacity = 128;

  static void onCharsAvailable(void* console);
  static void runEditor(async_context_t* ctx, async_when_pending_worker_t* worker);
  static void runCommand(async_context_t* ctx, async_when_pending_worker_t* worker);

  void receiveFromStdin();
  void feedEditor(async_context_t* ctx, async_when_pending_worker_t* worker);
  void dispatch();

  Editor editor;
  CommandHandler on_command;
  async_context_t* context = nullptr;
  async_when_pending_worker_t editor_worker = {};
  async_when_pending_worker_t command_worker = {};

  critical_section_t lock = {};
  char input[input_capacity];
  std::size_t input_filled = 0;
  std::size_t input_read = 0;
  bool input_overflowed = false;
};

}  // namespace picoline
