#include "picoline.h"

#include <pico/stdlib.h>
#include <pico/time.h>

#include <cstdio>
#include <cstring>

namespace picoline {
namespace {

constexpr char key_interrupt = 0x03;
constexpr char key_backspace = 0x08;
constexpr char key_kill = 0x15;
constexpr char key_escape = 0x1b;
constexpr char key_delete = 0x7f;

bool is_printable(char byte) { return byte >= 0x20 && byte <= 0x7e; }

bool is_control_sequence_final(char byte) {
  return byte >= 0x40 && byte <= 0x7e;
}

} // namespace

Editor::Editor(const char *prompt) : prompt_(prompt) {}

void Editor::erase_prompt() const { std::printf("\r\x1b[K"); }

void Editor::draw_prompt() const {
  std::printf("%s%.*s", prompt_, static_cast<int>(edit_length_), edit_);
  const std::size_t tail = edit_length_ - cursor_;
  if (tail > 0) {
    std::printf("\x1b[%uD", static_cast<unsigned>(tail));
  }
}

void Editor::redraw_after_cursor() const {
  const std::size_t tail = edit_length_ - cursor_;
  std::printf("%.*s \x1b[%uD", static_cast<int>(tail), edit_ + cursor_,
              static_cast<unsigned>(tail + 1));
}

void Editor::insert(char byte) {
  if (edit_length_ + 1 >= max_line_length) {
    return;
  }
  std::memmove(edit_ + cursor_ + 1, edit_ + cursor_, edit_length_ - cursor_);
  edit_[cursor_] = byte;
  ++edit_length_;
  ++cursor_;

  std::putchar(byte);
  redraw_after_cursor();
}

void Editor::erase_before_cursor() {
  if (cursor_ == 0) {
    return;
  }
  std::memmove(edit_ + cursor_ - 1, edit_ + cursor_, edit_length_ - cursor_);
  --edit_length_;
  --cursor_;

  std::putchar('\b');
  redraw_after_cursor();
}

void Editor::discard_input() {
  edit_length_ = 0;
  cursor_ = 0;
  escape_ = Escape::none;
}

void Editor::submit() {
  std::putchar('\n');
  std::memcpy(line_, edit_, edit_length_);
  line_length_ = edit_length_;
  line_ready_ = true;
  edit_length_ = 0;
  cursor_ = 0;
}

bool Editor::has_line() const { return line_ready_; }

std::string_view Editor::line() const {
  return std::string_view(line_, line_length_);
}

void Editor::release_line() {
  line_length_ = 0;
  line_ready_ = false;
}

void Editor::apply_control_sequence(char final_byte) {
  switch (final_byte) {
  case 'D':
    if (cursor_ > 0) {
      --cursor_;
      std::printf("\x1b[D");
    }
    break;
  case 'C':
    if (cursor_ < edit_length_) {
      ++cursor_;
      std::printf("\x1b[C");
    }
    break;
  case 'H':
    cursor_ = 0;
    erase_prompt();
    draw_prompt();
    break;
  case 'F':
    cursor_ = edit_length_;
    erase_prompt();
    draw_prompt();
    break;
  default:
    break;
  }
}

void Editor::feed(char byte) {
  switch (escape_) {
  case Escape::introducer:
    escape_ = (byte == '[' || byte == 'O') ? Escape::control_sequence
                                           : Escape::none;
    return;
  case Escape::control_sequence:
    if (is_control_sequence_final(byte)) {
      apply_control_sequence(byte);
      escape_ = Escape::none;
    }
    return;
  case Escape::none:
    break;
  }

  const bool after_return = skip_line_feed_;
  skip_line_feed_ = false;

  if (byte == '\n' && after_return) {
    return;
  }

  if (byte == key_escape) {
    escape_ = Escape::introducer;
  } else if (byte == '\r' || byte == '\n') {
    skip_line_feed_ = byte == '\r';
    submit();
  } else if (byte == key_delete || byte == key_backspace) {
    erase_before_cursor();
  } else if (byte == key_kill) {
    discard_input();
    erase_prompt();
    draw_prompt();
  } else if (byte == key_interrupt) {
    std::printf("^C\n");
    discard_input();
    draw_prompt();
  } else if (is_printable(byte)) {
    insert(byte);
  }
}

Console::PromptGuard::PromptGuard(const Editor &editor) : editor_(editor) {
  editor_.erase_prompt();
}

Console::PromptGuard::~PromptGuard() {
  editor_.draw_prompt();
  std::fflush(stdout);
}

Console::Console(const char *prompt, CommandHandler on_command)
    : editor_(prompt), on_command_(on_command) {}

Console::PromptGuard Console::hide_prompt() const {
  return PromptGuard(editor_);
}

void Console::on_chars_available(void *console) {
  static_cast<Console *>(console)->receive_from_stdin();
}

void Console::run_editor(async_context_t *context,
                         async_when_pending_worker_t *worker) {
  static_cast<Console *>(worker->user_data)->edit(context, worker);
}

void Console::run_command(async_context_t *, async_when_pending_worker_t *worker) {
  static_cast<Console *>(worker->user_data)->dispatch();
}

bool Console::begin(async_context_t *context) {
  context_ = context;
  critical_section_init(&lock_);

  editor_worker_.do_work = run_editor;
  editor_worker_.user_data = this;
  command_worker_.do_work = run_command;
  command_worker_.user_data = this;

  if (!async_context_add_when_pending_worker(context, &editor_worker_) ||
      !async_context_add_when_pending_worker(context, &command_worker_)) {
    return false;
  }

  stdio_set_chars_available_callback(on_chars_available, this);

  editor_.draw_prompt();
  std::fflush(stdout);
  return true;
}

void Console::receive_from_stdin() {
  char chunk[32];
  const int rc = stdio_get_until(chunk, sizeof chunk, get_absolute_time());
  if (rc <= 0) {
    return;
  }

  critical_section_enter_blocking(&lock_);
  for (int i = 0; i < rc; ++i) {
    if (input_filled_ == input_capacity) {
      input_overflowed_ = true;
      break;
    }
    input_[input_filled_++] = chunk[i];
  }
  critical_section_exit(&lock_);

  async_context_set_work_pending(context_, &editor_worker_);
}

void Console::edit(async_context_t *context,
                   async_when_pending_worker_t *worker) {
  for (;;) {
    if (editor_.has_line()) {
      async_context_set_work_pending(context, &command_worker_);
      async_context_set_work_pending(context, worker);
      break;
    }

    char byte = 0;
    bool have = false;
    bool overflowed = false;

    critical_section_enter_blocking(&lock_);
    if (input_read_ < input_filled_) {
      byte = input_[input_read_++];
      have = true;
    } else {
      input_read_ = 0;
      input_filled_ = 0;
      overflowed = input_overflowed_;
      input_overflowed_ = false;
    }
    critical_section_exit(&lock_);

    if (have) {
      editor_.feed(byte);
      continue;
    }

    if (overflowed) {
      editor_.erase_prompt();
      std::printf("input too long; discarded\n");
      editor_.discard_input();
      editor_.draw_prompt();
    }
    break;
  }

  std::fflush(stdout);
}

void Console::dispatch() {
  if (!editor_.has_line()) {
    return;
  }

  const std::string_view line = editor_.line();
  if (!line.empty() && on_command_) {
    on_command_(line);
  }

  editor_.release_line();
  editor_.draw_prompt();
  std::fflush(stdout);
}

} // namespace picoline
