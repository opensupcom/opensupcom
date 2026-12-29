#include "platform/notice.hpp"

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#elif defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#endif

namespace osc::platform {

#if defined(__APPLE__)

void tell_player(const std::string& title, const std::string& text) {
    const auto string = [](const std::string& s) {
        return CFStringCreateWithCString(nullptr, s.c_str(), kCFStringEncodingUTF8);
    };
    CFStringRef head = string(title), body = string(text);
    if (head && body) {
        CFOptionFlags answer = 0;
        CFUserNotificationDisplayAlert(0, kCFUserNotificationStopAlertLevel, nullptr, nullptr,
                                       nullptr, head, body, nullptr, nullptr, nullptr, &answer);
    }
    if (head) CFRelease(head);
    if (body) CFRelease(body);
}

#elif defined(_WIN32)

void tell_player(const std::string& title, const std::string& text) {
    const auto wide = [](const std::string& s) {
        std::wstring w(static_cast<size_t>(MultiByteToWideChar(
                           CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(),
                            static_cast<int>(w.size()));
        return w;
    };
    MessageBoxW(nullptr, wide(text).c_str(), wide(title).c_str(), MB_OK | MB_ICONERROR);
}

#else

void tell_player(const std::string&, const std::string&) {}

#endif

#if !defined(__APPLE__) // trash_mac.mm
bool move_to_trash(const std::filesystem::path&) { return false; }
#endif

} // namespace osc::platform
