#include "terminal/terminal.hpp"
#include <thread>
#include <unistd.h>

Terminal terminal = Terminal();

void Write() {
  while (true) {
    terminal.Write();
  }
}

void Read() {
  while (true) {
    terminal.Read();
  }
}

int main() {
  std::thread t1(Write);
  std::thread t2(Read);
  t1.join();
  t2.join();

  return 0;
}
