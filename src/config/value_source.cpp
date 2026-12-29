#include "config/value_source.hpp"

namespace osc::config {

const char* source_name(ValueSource source) {
    switch (source) {
        case ValueSource::CommandLine:     return "command-line";
        case ValueSource::Environment:     return "environment";
        case ValueSource::ConfigFile:      return "config.json";
        case ValueSource::Discovery:       return "auto-discovery";
        case ValueSource::CompiledDefault: return "default";
        case ValueSource::Unset:           break;
    }
    return "unset";
}

}  // namespace osc::config
