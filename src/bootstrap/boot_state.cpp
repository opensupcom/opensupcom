#include "bootstrap/boot_state.hpp"

namespace osc::bootstrap {

const char* boot_state_name(BootState state) {
    switch (state) {
        case BootState::Resolving:   return "resolving";
        case BootState::Configuring: return "configuring";
        case BootState::Validated:   return "validated";
        case BootState::NormalBoot:  return "normal-boot";
    }
    return "unknown";
}

}  // namespace osc::bootstrap
