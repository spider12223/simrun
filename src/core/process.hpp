#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace simrun {

struct ChildResult {
  int exit_code = 0;  // only meaningful if it ended by itself
  std::string output;  // everything it wrote to stdout
  bool timed_out = false;
  bool hit_memory_limit = false;
  std::string crash;  // what killed it, empty if it ended by itself
};

// Starts a program, waits for it and enforces the limits. args[0] is the program.
// max_memory_mb = 0 means no limit.
ChildResult run_child(const std::vector<std::string>& args, double timeout_s, std::int64_t max_memory_mb);

std::string own_path();  // this program's own file
int process_id();
void prepare_process();  // no crash pop-ups, and stdout writes bytes unchanged

}  // namespace simrun
