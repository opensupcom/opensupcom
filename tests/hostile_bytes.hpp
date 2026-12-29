#pragma once

#include "core/types.hpp"

#include <spdlog/sinks/ringbuffer_sink.h>
#include <spdlog/spdlog.h>

#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace osc::test {

/// A small file built field by field.
struct Bytes {
    std::vector<char> data;

    explicit Bytes(size_t size = 0) : data(size, '\0') {}
    template <typename T>
    Bytes& at(size_t offset, T value) {
        if (data.size() < offset + sizeof(value)) data.resize(offset + sizeof(value));
        std::memcpy(data.data() + offset, &value, sizeof(value));
        return *this;
    }
    Bytes& text(size_t offset, const std::string& value) {
        if (data.size() < offset + value.size()) data.resize(offset + value.size());
        std::memcpy(data.data() + offset, value.data(), value.size());
        return *this;
    }
};

/// The warnings and errors logged while this object lives.
class LogLines {
public:
    explicit LogLines(spdlog::level::level_enum from = spdlog::level::warn)
        : sink_(std::make_shared<spdlog::sinks::ringbuffer_sink_mt>(64)),
          logger_(spdlog::default_logger()), before_(logger_->level()) {
        sink_->set_level(from);
        sink_->set_pattern("%v");
        logger_->sinks().push_back(sink_);
        // After a test that ended its log only warnings pass (osc::log::shutdown).
        if (before_ > from) logger_->set_level(from);
    }
    ~LogLines() {
        logger_->set_level(before_);
        logger_->sinks().pop_back();
    }
    LogLines(const LogLines&) = delete;
    LogLines& operator=(const LogLines&) = delete;

    std::vector<std::string> all() const { return sink_->last_formatted(); }
    /// Lines that contain both strings.
    size_t naming(const std::string& a, const std::string& b = "") const {
        size_t count = 0;
        for (const auto& line : all())
            count += line.find(a) != std::string::npos &&
                     line.find(b) != std::string::npos;
        return count;
    }

private:
    std::shared_ptr<spdlog::sinks::ringbuffer_sink_mt> sink_;
    std::shared_ptr<spdlog::logger> logger_;
    spdlog::level::level_enum before_;
};

} // namespace osc::test
