#include "config/validation.hpp"

#include <algorithm>

namespace osc::config {

void ValidationReport::add(FieldDiagnosis diagnosis) {
    diagnoses_.push_back(std::move(diagnosis));
}

bool ValidationReport::ok() const {
    return std::none_of(diagnoses_.begin(), diagnoses_.end(),
                        [](const FieldDiagnosis& d) {
                            return d.severity == Severity::Error;
                        });
}

bool ValidationReport::has_code(std::string_view code) const {
    return std::any_of(
        diagnoses_.begin(), diagnoses_.end(),
        [code](const FieldDiagnosis& d) { return d.code == code; });
}

std::vector<const FieldDiagnosis*> ValidationReport::for_field(
    std::string_view field) const {
    std::vector<const FieldDiagnosis*> hits;
    for (const auto& d : diagnoses_) {
        if (d.field == field) hits.push_back(&d);
    }
    return hits;
}

std::string ValidationReport::summary() const {
    std::string out;
    for (const auto& d : diagnoses_) {
        if (d.severity != Severity::Error) continue;
        if (!out.empty()) out += '\n';

        // First where it came from, because that is what has to be changed.
        if (!d.origin.empty()) {
            out += d.origin;
            out += " (";
            out += source_name(d.source);
            out += "): ";
        } else if (!d.field.empty()) {
            out += d.field;
            out += ": ";
        }
        out += d.message;
    }
    return out;
}

}  // namespace osc::config
