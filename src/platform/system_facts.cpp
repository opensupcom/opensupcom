#include "platform/system_facts.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <fstream>

#include <fmt/format.h>

#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#else
#include <pwd.h>
#include <sys/utsname.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
#include <malloc/malloc.h>
#include <sys/sysctl.h>
#endif

namespace osc::platform {
namespace {

#if defined(__APPLE__)
std::string sysctl_text(const char* name) {
    size_t size = 0;
    if (sysctlbyname(name, nullptr, &size, nullptr, 0) != 0 || size == 0) return {};
    std::string text(size, '\0');
    if (sysctlbyname(name, text.data(), &size, nullptr, 0) != 0) return {};
    return text.c_str(); // up to the terminator, which is counted in the size
}

template <typename Number>
Number sysctl_number(const char* name) {
    Number value = 0;
    size_t size = sizeof value;
    return sysctlbyname(name, &value, &size, nullptr, 0) == 0 ? value : Number{0};
}

/// A text of the "product" node in Apple's description of the device.
std::string device_text(const char* key) {
    std::string text;
    const io_registry_entry_t product =
        IORegistryEntryFromPath(kIOMainPortDefault, "IODeviceTree:/product");
    if (product == IO_OBJECT_NULL) return text;
    const CFStringRef name = CFStringCreateWithCString(nullptr, key, kCFStringEncodingUTF8);
    if (const CFTypeRef value = IORegistryEntryCreateCFProperty(product, name, nullptr, 0)) {
        if (CFGetTypeID(value) == CFDataGetTypeID()) {
            const auto data = static_cast<CFDataRef>(value);
            text.assign(reinterpret_cast<const char*>(CFDataGetBytePtr(data)),
                        static_cast<size_t>(CFDataGetLength(data)));
            text = text.c_str(); // the terminator is counted
        }
        CFRelease(value);
    }
    CFRelease(name);
    IOObjectRelease(product);
    return text;
}

int graphics_cores() {
    int cores = 0;
    const io_service_t chip = IOServiceGetMatchingService(
        kIOMainPortDefault, IOServiceMatching("AGXAccelerator")); // which it releases
    if (chip == IO_OBJECT_NULL) return cores;
    if (const CFTypeRef value = IORegistryEntryCreateCFProperty(
            chip, CFSTR("gpu-core-count"), nullptr, 0)) {
        if (CFGetTypeID(value) == CFNumberGetTypeID())
            CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberIntType, &cores);
        CFRelease(value);
    }
    IOObjectRelease(chip);
    return cores;
}
#elif !defined(_WIN32)
/// The value after `key` in a file of lines such as /proc/cpuinfo.
std::string value_in(const char* file, const std::string& key) {
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        if (line.rfind(key, 0) != 0) continue;
        const auto from = line.find_first_not_of(" \t:=\"", key.size());
        if (from == std::string::npos) return {};
        return line.substr(from, line.find_last_not_of(" \t\"") - from + 1);
    }
    return {};
}
#endif

/// Bytes as the size a computer is sold with.
std::string gigabytes(std::uint64_t bytes) {
    return bytes == 0 ? std::string{} : fmt::format("{} GB", (bytes + (1ull << 29)) >> 30);
}

Machine read_machine() {
    Machine m;
#if defined(__APPLE__)
    m.system = fmt::format("macOS {}", sysctl_text("kern.osproductversion"));
    m.chip = sysctl_text("machdep.cpu.brand_string");
    m.memory = gigabytes(sysctl_number<std::uint64_t>("hw.memsize"));
    // "MacBook Air (13-inch, M5)": the chip is told besides. Before Apple's own chips
    // there is only the number of the model.
    m.model = device_text("product-name");
    m.model = m.model.substr(0, m.model.find(" ("));
    if (m.model.empty()) m.model = sysctl_text("hw.model");
    for (int level = 0; level < sysctl_number<int>("hw.nperflevels"); ++level)
        if (const int cores = sysctl_number<int>(
                fmt::format("hw.perflevel{}.physicalcpu", level).c_str()))
            m.cores.push_back(cores);
    if (m.cores.empty()) m.cores = {sysctl_number<int>("hw.physicalcpu")};
    m.graphics_cores = graphics_cores();
#elif defined(_WIN32)
    // GetVersionEx answers with the version the program was made for.
    RTL_OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof version;
    using RtlGetVersion = LONG(WINAPI*)(RTL_OSVERSIONINFOW*);
    if (const auto ask = reinterpret_cast<RtlGetVersion>(reinterpret_cast<void*>(
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))))
        ask(&version);
    char cpu[128] = {};
    DWORD size = sizeof cpu;
    RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                 "ProcessorNameString", RRF_RT_REG_SZ, nullptr, cpu, &size);
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof memory;
    GlobalMemoryStatusEx(&memory);
    m.system = fmt::format("Windows {}.{}.{}", version.dwMajorVersion, version.dwMinorVersion,
                           version.dwBuildNumber);
    m.chip = cpu;
    m.memory = gigabytes(memory.ullTotalPhys);
#else
    const long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGE_SIZE);
    m.system = value_in("/etc/os-release", "PRETTY_NAME");
    m.chip = value_in("/proc/cpuinfo", "model name");
    if (pages > 0 && page > 0) m.memory = gigabytes(std::uint64_t(pages) * std::uint64_t(page));
#endif
    return m;
}

} // namespace

const Machine& machine() {
    static const Machine read = read_machine();
    return read;
}

#if !defined(__APPLE__)
MachineState machine_state() { return {}; } // we do not know how to ask
bool option_key_down() { return false; }
#endif

std::uint64_t process_megabytes() {
#if defined(__APPLE__)
    task_vm_info_data_t info{};
    mach_msg_type_number_t size = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info),
                  &size) == KERN_SUCCESS)
        return info.phys_footprint >> 20;
#elif defined(__linux__)
    std::uint64_t total = 0, resident = 0;
    if (std::ifstream("/proc/self/statm") >> total >> resident)
        return resident * static_cast<std::uint64_t>(sysconf(_SC_PAGESIZE)) >> 20;
#endif
    return 0;
}

std::optional<HeapUse> heap_use() {
#if defined(__APPLE__)
    malloc_statistics_t all{};
    malloc_zone_statistics(nullptr, &all); // of every zone
    return HeapUse{all.size_in_use, all.size_allocated};
#elif defined(_WIN32)
    // Of the whole program. HeapSummary knows the heap alone, but walks through all of it: 0.1 s and more in a match.
    PROCESS_MEMORY_COUNTERS_EX all{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&all), sizeof all)) return {};
    return HeapUse{std::min(all.WorkingSetSize, all.PrivateUsage), all.PrivateUsage};
#elif defined(__linux__)
    // Of the whole program here as well: mallinfo2 walks through the heap, 10 ms of it with 1.4 GB. Without what it shares.
    std::uint64_t total = 0, resident = 0, shared = 0, code = 0, lib = 0, data = 0;
    if (!(std::ifstream("/proc/self/statm") >> total >> resident >> shared >> code >> lib >> data)) return {};
    const auto page = static_cast<std::uint64_t>(sysconf(_SC_PAGESIZE));
    return HeapUse{std::min(resident - shared, data) * page, data * page};
#else
    return {};
#endif
}

std::string system_facts() {
    const Machine& m = machine();
#if defined(__APPLE__)
    std::vector<std::string> facts = {
        fmt::format("{} ({})", m.system, sysctl_text("kern.osversion")),
        sysctl_text("hw.model"), m.chip, m.memory};
    if (sysctl_number<int>("sysctl.proc_translated") == 1) facts.push_back("under Rosetta");
#elif defined(_WIN32)
    const std::vector<std::string> facts = {m.system, m.chip, m.memory};
#else
    utsname kernel{};
    uname(&kernel);
    const std::vector<std::string> facts = {
        m.system, fmt::format("{} {} {}", kernel.sysname, kernel.release, kernel.machine),
        m.chip, m.memory};
#endif
    std::string line;
    for (const auto& fact : facts) {
        if (fact.empty()) continue;
        if (!line.empty()) line += ", ";
        line += fact;
    }
    return line;
}

std::vector<std::string> home_folders() {
    std::vector<std::string> homes;
    const auto add = [&homes](const char* home) {
        if (home != nullptr && *home != '\0' &&
            std::find(homes.begin(), homes.end(), home) == homes.end())
            homes.emplace_back(home);
    };
#if defined(_WIN32)
    add(std::getenv("USERPROFILE"));
#else
    add(std::getenv("HOME"));
    // Foundation goes by these two and not by HOME.
    add(std::getenv("CFFIXED_USER_HOME"));
    if (const passwd* user = getpwuid(getuid())) add(user->pw_dir);
#endif
#if defined(__APPLE__)
    // Foundation leaves /private out of /private/var and /private/tmp.
    for (size_t i = 0, n = homes.size(); i < n; i++)
        if (homes[i].rfind("/private/", 0) == 0) add(homes[i].substr(8).c_str());
#endif
    return homes;
}

} // namespace osc::platform
