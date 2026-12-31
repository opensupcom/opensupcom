// The line that Windows hands to a program. No test starts one.

#include "platform/start_again.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

using osc::platform::windows_command_line;

TEST_CASE("Starting again: every argument is one of its own on Windows", "[platform][start-again]") {
    CHECK(windows_command_line({L"p.exe"}) == LR"("p.exe")");
    CHECK(windows_command_line({L"p.exe", L"a b", L""}) == LR"("p.exe" "a b" "")");
    // As they are, before a letter; doubled before a quotation mark, also the one that ends the argument.
    CHECK(windows_command_line({L"p.exe", LR"(C:\a b\c)", LR"(C:\a b\)"}) == LR"("p.exe" "C:\a b\c" "C:\a b\\")");
    CHECK(windows_command_line({L"p.exe", LR"(say "hi")", LR"(\")"}) == LR"("p.exe" "say \"hi\"" "\\\"")");
}

#ifdef _WIN32
TEST_CASE("Starting again: Windows takes the line apart into the same arguments", "[platform][start-again]") {
    const std::vector<std::wstring> arguments = {
        LR"(C:\Program Files\OpenSupcom\opensupcom.exe)", L"--setup", L"--config", L"C:\\J\u00f6rg \u00c5\\config.json",
        L"--fa-path", LR"(D:\games\)", LR"(\\server\share\)", LR"(a\\b)", LR"(a\\"b)", L"\"", L"\\", L"", L" ", L"\t",
        L"%PATH%", L"^&|<>", L"/nomovie"};
    int count = 0;
    LPWSTR* const parts = CommandLineToArgvW(windows_command_line(arguments).c_str(), &count);
    REQUIRE(parts != nullptr);
    const std::vector<std::wstring> back(parts, parts + count);
    LocalFree(parts);
    CHECK(back == arguments);
}
#endif
