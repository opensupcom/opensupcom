#pragma once

#include <string>

namespace osc::picture {

/// A string that many things share, such as the name of a blueprint. Good for as long as the picture.
class Name {
public:
    Name() : text_(&nothing()) {}
    explicit Name(const std::string& kept) : text_(&kept) {}
    const std::string& str() const { return *text_; }
    operator const std::string&() const { return *text_; }
    bool empty() const { return text_->empty(); }
    bool operator==(const Name& other) const { return text_ == other.text_ || *text_ == *other.text_; }

private:
    static const std::string& nothing() {
        static const std::string none;
        return none;
    }
    const std::string* text_;
};

} // namespace osc::picture
