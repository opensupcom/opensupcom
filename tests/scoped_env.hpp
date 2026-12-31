#pragma once
// A variable of the environment, for one test.

#include <cstdlib>
#include <string>

namespace osc::test {

/// For as long as it lives, and then as it was before. Null takes it away.
class ScopedEnv {
public:
    ScopedEnv(const char* name, const char* value) : name_(name) {
        if (const char* previous = std::getenv(name)) {
            had_ = true;
            previous_ = previous;
        }
        apply(value);
    }
    ~ScopedEnv() { apply(had_ ? previous_.c_str() : nullptr); }

    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

private:
    void apply(const char* value) {
#ifdef _WIN32
        _putenv_s(name_, value ? value : "");
#else
        if (value) {
            ::setenv(name_, value, 1);
        } else {
            ::unsetenv(name_);
        }
#endif
    }

    const char* name_;
    bool had_ = false;
    std::string previous_;
};

} // namespace osc::test
