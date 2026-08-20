#ifndef CPPHARE_TERMINAL
#define CPPHARE_TERMINAL

class Terminal {
private:
  int fd;

public:
  Terminal();
  void Read();
  void Write();
};

#endif // !CPPHARE_TERMINAL
