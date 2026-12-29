// A module that misbehaves on purpose, only in the simrun_faulty test program.
#include "core/module.hpp"

#include <cstdlib>
#include <thread>

static volatile int* volatile nowhere = nullptr;
static volatile int sink = 0;

// Recursion that the compiler cannot turn into a loop.
static int recurse(int depth) {
  if (depth < 0) return 0;  // never true in practice, but keeps compilers from refusing endless recursion
  volatile char block[4096];
  block[0] = static_cast<char>(depth);
  return recurse(depth + 1) + block[0];
}

simrun::Module faulty_module() {
  using namespace simrun;
  Module m;
  m.name = "faulty";
  m.summary = "Crashes, hangs or eats memory on purpose.";
  m.fields = {text("mode", "What to do wrong.").choices({"crash", "abort", "overflow", "hang", "eat", "throw", "exit"})};
  m.run = [](Job& job) -> json {
    std::string mode = job.cfg["mode"];
    if (mode == "crash") sink = *nowhere;
    if (mode == "abort") std::abort();
    if (mode == "overflow") sink = recurse(0);
    if (mode == "hang") std::this_thread::sleep_for(std::chrono::hours(1));
    if (mode == "throw") throw std::runtime_error("something broke");
    if (mode == "exit") std::_Exit(0);
    std::vector<std::vector<char>> hoard;
    if (mode == "eat")
      while (true) hoard.emplace_back(1 << 20, 'x');
    return json::object();
  };
  return m;
}
