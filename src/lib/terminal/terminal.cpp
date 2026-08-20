#include "terminal/terminal.hpp"

#include <unistd.h>
#include <util.h>

Terminal::Terminal() {
  pid_t pid = forkpty(&this->fd, nullptr, nullptr, nullptr);
  if (!pid) {
    execl("/bin/zsh", "zsh", nullptr);
    _exit(-1);
  }
}

void Terminal::Write() {
  const size_t buffer_len = 128;
  char buffer[buffer_len];
  size_t n = read(STDIN_FILENO, buffer, buffer_len);
  write(this->fd, buffer, n);
}

void Terminal::Read() {
  const size_t buffer_len = 128;
  char buffer[128];
  size_t n = read(this->fd, buffer, buffer_len);
  write(STDIN_FILENO, buffer, n);
}
