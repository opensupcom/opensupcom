#include "alloc_probe.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <new>
#include <thread>

namespace {
// Not thread_local: the first use of a thread_local allocates, and note() runs
// inside the allocator.
std::atomic<bool> g_active{false};
std::thread::id g_thread;
std::size_t g_largest = 0;

bool note(std::size_t size) {
    if (!g_active.load(std::memory_order_acquire) ||
        std::this_thread::get_id() != g_thread)
        return true;
    g_largest = std::max(g_largest, size);
    return size <= osc::test::AllocProbe::kRefused;
}
} // namespace

#ifdef OSC_SANITIZERS
// AddressSanitizer has its own operator new; replacing it would lose its
// checks, and it offers a hook instead.
extern "C" int __sanitizer_install_malloc_and_free_hooks(
    void (*malloc_hook)(const volatile void*, std::size_t),
    void (*free_hook)(const volatile void*));

namespace {
const int g_hooked = __sanitizer_install_malloc_and_free_hooks(
    [](const volatile void*, std::size_t size) { note(size); },
    [](const volatile void*) {});
} // namespace
#else
void* operator new(std::size_t size) {
    if (note(size))
        if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
#endif

namespace osc::test {

AllocProbe::AllocProbe() {
    g_thread = std::this_thread::get_id();
    g_largest = 0;
    g_active.store(true, std::memory_order_release);
}

AllocProbe::~AllocProbe() { g_active.store(false, std::memory_order_release); }

std::size_t AllocProbe::largest() const { return g_largest; }

} // namespace osc::test
