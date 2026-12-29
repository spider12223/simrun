#include "core/module.hpp"

namespace simrun {

std::vector<Module>& modules() {
  static std::vector<Module> all{combat_module(),    timing_module(), path_module(),  skilltree_module(),
                                 physics2d_module(), beat_module(),   custom_module()};
  return all;
}

const Module* find_module(const std::string& name) {
  for (const Module& m : modules())
    if (m.name == name) return &m;
  return nullptr;
}

}  // namespace simrun
