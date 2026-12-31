#!/usr/bin/env python3
"""What audit_file_writes.py has to find, and what it has to leave alone."""
import sys

from audit_file_writes import findings

FOUND = {
    "ofstream": ("std::ofstream out(path);", "std::fstream f;", "std::ofstream(host / \"a\") << 1;", "std::wofstream w;"),
    "fopen": ('std::fopen(path.c_str(), "wb")', 'fopen(p, "r+")', '_wfopen(p, L"ab")', "std::fopen(p, mode)", 'freopen(p, "w", stdout)'),
    "open": ("::open(p, O_WRONLY | O_CREAT, 0600)",),
    "CreateFile": ("CreateFileW(p, GENERIC_WRITE, 0, nullptr,\n CREATE_ALWAYS, 0, 0)",),
    "remove": ("std::filesystem::remove(p, ec);", "fs::remove_all(folder);", "std::remove(path.c_str());", "::unlink(p);",
               "DeleteFileW(p);"),
    "rename": ("fs::rename(a, b, ec);", "::rename(a, b)", "std::rename(a, b)", "MoveFileExW(a, b, 0)"),
    "copy": ("fs::copy_file(a, b, ec)", "std::filesystem::copy(a, b)", "CopyFileW(a, b, FALSE)"),
    "make a folder": ("fs::create_directories(p, ec);", "::mkdir(p, 0700);"),
    "make a link": ("fs::create_symlink(a, b, ec);", "fs::create_hard_link(a, b);"),
    "change a file": ("fs::resize_file(p, 0);", "fs::permissions(p, fs::perms::all, ec);", "fs::last_write_time(p, now, ec);"),
    "temporary file": ("mkstemp(name)", "std::tmpfile()"),
    "log file": ("spdlog::details::file_helper file_;", "spdlog::sinks::rotating_file_sink_mt"),
    "trash": ("[manager trashItemAtURL:url resultingItemURL:nil error:nil]",),
    "Foundation": ("[text writeToFile:path atomically:YES]",),
    "start a program": ("posix_spawn(&pid, p, 0, 0, argv, env)", "::execvp(p, argv);", "popen(command, \"r\")", "system(command)",
                        "CreateProcessW(p, line)"),
}
LEFT = ("std::ifstream in(path);", 'std::fopen(path.c_str(), "rb")', "::open(dir.c_str(), O_RDONLY)", "lua_remove(L, -2);",
        "list.erase(std::remove(list.begin(), list.end(), one), list.end());", "queue.remove(one)", "on_remove(x)",
        "// std::ofstream out;", "/* fs::remove(p) */", "fs::last_write_time(p, ec)", "fs::status(p).permissions()",
        "CreateFileW(p, GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, 0)", "platform::start_again(options)", "spawn(program)",
        "file_system(x)", "operating::system(x)", "l_rename(L)")

wrong = [f"not found as {name}: {code}" for name, codes in FOUND.items() for code in codes if findings(code) != {name: 1}]
wrong += [f"found: {code}: {findings(code)}" for code in LEFT if findings(code)]
print("\n".join(wrong) or f"PASS: {sum(map(len, FOUND.values()))} found, {len(LEFT)} left alone")
sys.exit(1 if wrong else 0)
