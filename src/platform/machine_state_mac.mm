#include "platform/system_facts.hpp"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#include <IOKit/ps/IOPowerSources.h>

namespace osc::platform {

MachineState machine_state() {
    using Heat = MachineState::Heat;
    MachineState state;
    @autoreleasepool {
        NSProcessInfo* process = [NSProcessInfo processInfo];
        switch (process.thermalState) {
        case NSProcessInfoThermalStateNominal: break;
        case NSProcessInfoThermalStateFair: state.heat = Heat::Warm; break;
        case NSProcessInfoThermalStateSerious: state.heat = Heat::Hot; break;
        case NSProcessInfoThermalStateCritical: state.heat = Heat::Critical; break;
        }
        if (@available(macOS 12.0, *)) state.low_power = process.lowPowerModeEnabled == YES;
    }
    // A computer without a battery has unlimited time as well.
    state.on_battery = IOPSGetTimeRemainingEstimate() != kIOPSTimeRemainingUnlimited;
    return state;
}

bool option_key_down() { return (NSEvent.modifierFlags & NSEventModifierFlagOption) != 0; }

} // namespace osc::platform
