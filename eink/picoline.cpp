#include <picoline.h>

#include <pico/stdlib.h>
#include <pico/time.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <utility>

namespace picoline {
namespace {

constexpr char key_interrupt = 0x03;
constexpr char key_backspace = 0x08;
constexpr char key_kill = 0x15;
constexpr char key_escape = 0x1b;
constexpr char key_delete = 0x7f;

bool is_printable(char byte) {
  return byte >= 0x20 && byte <= 0x7e;
}

bool is_control_sequence_final(char byte) {
  return byte >= 0x40 && byte <= 0x7e;
}

}  // namespace

Editor::Editor(const char* prompt)
: prompt(prompt) {}

void Editor::erasePrompt() {
  std::printf("\r\x1b[K");
  prompt_drawn = false;
}

void Editor::drawPrompt() {
  std::printf("%s%.*s", prompt, static_cast<int>(edit_length), edit_buffer);
  const std::size_t tail = edit_length - cursor;
  if (tail > 0) {
    std::printf("\x1b[%uD", static_cast<unsigned>(tail));
  }
  prompt_drawn = true;
}

bool Editor::promptDrawn() const {
  return prompt_drawn;
}

void Editor::redrawAfterCursor() const {
  const std::size_t tail = edit_length - cursor;
  std::printf("%.*s \x1b[%uD", static_cast<int>(tail), edit_buffer + cursor,
              static_cast<unsigned>(tail + 1));
}

void Editor::insert(char byte) {
  if (edit_length + 1 >= max_line_length) {
    return;
  }
  std::memmove(edit_buffer + cursor + 1, edit_buffer + cursor, edit_length - cursor);
  edit_buffer[cursor] = byte;
  ++edit_length;
  ++cursor;

  std::putchar(byte);
  redrawAfterCursor();
}

void Editor::eraseBeforeCursor() {
  if (cursor == 0) {
    return;
  }
  std::memmove(edit_buffer + cursor - 1, edit_buffer + cursor, edit_length - cursor);
  --edit_length;
  --cursor;

  std::putchar('\b');
  redrawAfterCursor();
}

void Editor::discardInput() {
  edit_length = 0;
  cursor = 0;
  escape = Escape::none;
}

void Editor::submit() {
  std::putchar('\n');
  prompt_drawn = false;
  std::memcpy(line_buffer, edit_buffer, edit_length);
  line_length = edit_length;
  line_ready = true;
  edit_length = 0;
  cursor = 0;
}

bool Editor::hasLine() const {
  return line_ready;
}

std::string_view Editor::line() const {
  return std::string_view(line_buffer, line_length);
}

void Editor::releaseLine() {
  line_length = 0;
  line_ready = false;
}

void Editor::applyControlSequence(char final_byte) {
  switch (final_byte) {
    case 'D':
      if (cursor > 0) {
        --cursor;
        std::printf("\x1b[D");
      }
      break;
    case 'C':
      if (cursor < edit_length) {
        ++cursor;
        std::printf("\x1b[C");
      }
      break;
    case 'H':
      cursor = 0;
      erasePrompt();
      drawPrompt();
      break;
    case 'F':
      cursor = edit_length;
      erasePrompt();
      drawPrompt();
      break;
    default:
      break;
  }
}

void Editor::feed(char byte) {
  switch (escape) {
    case Escape::introducer:
      escape = (byte == '[' || byte == 'O') ? Escape::control_sequence : Escape::none;
      return;
    case Escape::control_sequence:
      if (is_control_sequence_final(byte)) {
        applyControlSequence(byte);
        escape = Escape::none;
      }
      return;
    case Escape::none:
      break;
  }

  const bool after_return = skip_line_feed;
  skip_line_feed = false;

  if (byte == '\n' && after_return) {
    return;
  }

  if (byte == key_escape) {
    escape = Escape::introducer;
  } else if (byte == '\r' || byte == '\n') {
    skip_line_feed = byte == '\r';
    submit();
  } else if (byte == key_delete || byte == key_backspace) {
    eraseBeforeCursor();
  } else if (byte == key_kill) {
    discardInput();
    erasePrompt();
    drawPrompt();
  } else if (byte == key_interrupt) {
    std::printf("^C\n");
    discardInput();
    drawPrompt();
  } else if (is_printable(byte)) {
    insert(byte);
  }
}

Console::PromptGuard::PromptGuard(Editor& editor)
: editor(editor), redraw(editor.promptDrawn()) {
  if (redraw) {
    editor.erasePrompt();
  }
}

Console::PromptGuard::~PromptGuard() {
  if (redraw) {
    editor.drawPrompt();
  }
  std::fflush(stdout);
}

Console::Console(Options options)
: editor(options.prompt), on_command(std::move(options.on_command)) {}

Console::PromptGuard Console::hidePrompt() {
  return PromptGuard(editor);
}

int Console::printf(const char* format, ...) {
  const auto guard = hidePrompt();
  std::va_list args;
  va_start(args, format);
  const int result = std::vprintf(format, args);
  va_end(args);
  return result;
}

void Console::onCharsAvailable(void* console) {
  static_cast<Console*>(console)->receiveFromStdin();
}

void Console::runEditor(async_context_t* ctx, async_when_pending_worker_t* worker) {
  static_cast<Console*>(worker->user_data)->feedEditor(ctx, worker);
}

void Console::runCommand(async_context_t*, async_when_pending_worker_t* worker) {
  static_cast<Console*>(worker->user_data)->dispatch();
}

bool Console::begin(async_context_t* ctx) {
  context = ctx;
  critical_section_init(&lock);

  editor_worker.do_work = runEditor;
  editor_worker.user_data = this;
  command_worker.do_work = runCommand;
  command_worker.user_data = this;

  if (!async_context_add_when_pending_worker(ctx, &editor_worker) ||
      !async_context_add_when_pending_worker(ctx, &command_worker)) {
    return false;
  }

  stdio_set_chars_available_callback(onCharsAvailable, this);

  editor.drawPrompt();
  std::fflush(stdout);
  return true;
}

void Console::receiveFromStdin() {
  char chunk[32];
  const int rc = stdio_get_until(chunk, sizeof chunk, get_absolute_time());
  if (rc <= 0) {
    return;
  }

  critical_section_enter_blocking(&lock);
  for (int i = 0; i < rc; ++i) {
    if (input_filled == input_capacity) {
      input_overflowed = true;
      break;
    }
    input[input_filled++] = chunk[i];
  }
  critical_section_exit(&lock);

  async_context_set_work_pending(context, &editor_worker);
}

void Console::feedEditor(async_context_t* ctx, async_when_pending_worker_t* worker) {
  for (;;) {
    if (editor.hasLine()) {
      async_context_set_work_pending(ctx, &command_worker);
      async_context_set_work_pending(ctx, worker);
      break;
    }

    char byte = 0;
    bool have = false;
    bool overflowed = false;

    critical_section_enter_blocking(&lock);
    if (input_read < input_filled) {
      byte = input[input_read++];
      have = true;
    } else {
      input_read = 0;
      input_filled = 0;
      overflowed = input_overflowed;
      input_overflowed = false;
    }
    critical_section_exit(&lock);

    if (have) {
      editor.feed(byte);
      continue;
    }

    if (overflowed) {
      editor.erasePrompt();
      std::printf("input too long; discarded\n");
      editor.discardInput();
      editor.drawPrompt();
    }
    break;
  }

  std::fflush(stdout);
}

void Console::dispatch() {
  if (!editor.hasLine()) {
    return;
  }

  const std::string_view line = editor.line();
  if (!line.empty() && on_command) {
    on_command(*this, line);
  }

  editor.releaseLine();
  editor.drawPrompt();
  std::fflush(stdout);
}

}  // namespace picoline
