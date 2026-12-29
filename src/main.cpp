#include "cli.hpp"
#include "core/module.hpp"

#ifdef SIMRUN_FAULTY
simrun::Module faulty_module();
#endif

int main(int argc, char** argv) {
#ifdef SIMRUN_FAULTY
  simrun::modules().push_back(faulty_module());
#endif
  return simrun::run_command_line(argc, argv);
}
