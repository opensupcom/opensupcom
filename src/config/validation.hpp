#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "config/value_source.hpp"

// What is wrong with the settings, for a message in the terminal and for the setup screen
// alike.

namespace osc::config {

enum class Severity {
    Info,
    Warning,  // usable, but the user should know. Never blocks Continue.
    Error,    // not usable. Blocks the field it names.
};

// `code` is for programs and tests, `message` for people; its words may change.
struct FieldDiagnosis {
    std::string field;    // canonical key, e.g. "content.faPath"
    Severity severity = Severity::Error;
    std::string code;     // e.g. "fa_root_missing_system_files"
    std::string message;  // human, localization-ready

    // Where the value came from, because that says what to do about it.
    ValueSource source = ValueSource::Unset;
    std::string origin;
};

class ValidationReport {
public:
    void add(FieldDiagnosis diagnosis);

    // Warnings do not count.
    bool ok() const;

    bool has_code(std::string_view code) const;

    // In the order they were added.
    std::vector<const FieldDiagnosis*> for_field(std::string_view field) const;

    const std::vector<FieldDiagnosis>& all() const { return diagnoses_; }

    // One line for each error, for a terminal. Empty if there is none.
    std::string summary() const;

private:
    std::vector<FieldDiagnosis> diagnoses_;
};

}  // namespace osc::config
