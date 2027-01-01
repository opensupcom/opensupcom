#include "core/match_thread.hpp"

#include "core/check.hpp"

#include <spdlog/spdlog.h>

#include <cfenv>
#include <stdexcept>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <process.h>
#else
#include <pthread.h>
#ifdef __APPLE__
#include <pthread/qos.h>
#endif
#endif

namespace osc {
namespace {

/// The main thread has 8 MB on a Mac and on Linux, and a new one 512 KB on a Mac: scripts that call each
/// other deeply need as much here as there. It is only set aside, not used.
constexpr size_t kStack = 16u << 20;

} // namespace

struct MatchThread::Native {
#ifdef _WIN32
    HANDLE thread = nullptr;
#else
    pthread_t thread{};
#endif
    std::fenv_t numbers{}; ///< how the thread that made this one rounds
};

MatchThread::MatchThread() : native_(std::make_unique<Native>()) {
    std::fegetenv(&native_->numbers);
#ifdef _WIN32
    native_->thread = reinterpret_cast<HANDLE>(_beginthreadex(
        nullptr, static_cast<unsigned>(kStack),
        [](void* self) -> unsigned {
            static_cast<MatchThread*>(self)->run();
            return 0;
        },
        this, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
    const bool begun = native_->thread != nullptr;
#else
    pthread_attr_t options;
    pthread_attr_init(&options);
    pthread_attr_setstacksize(&options, kStack);
#ifdef __APPLE__
    // As the main thread, or the system may put it on a slow core.
    pthread_attr_set_qos_class_np(&options, QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    const bool begun = pthread_create(&native_->thread, &options,
                                      [](void* self) -> void* {
                                          static_cast<MatchThread*>(self)->run();
                                          return nullptr;
                                      },
                                      this) == 0;
    pthread_attr_destroy(&options);
#endif
    if (!begun) throw std::runtime_error("the system gives no thread for the match");
}

MatchThread::~MatchThread() {
    {
        const std::lock_guard lock(mutex_);
        ends_ = true;
    }
    wake_.notify_one();
#ifdef _WIN32
    WaitForSingleObject(native_->thread, INFINITE);
    CloseHandle(native_->thread);
#else
    pthread_join(native_->thread, nullptr);
#endif
}

void MatchThread::run() {
    here_ = true;
    std::fesetenv(&native_->numbers);
#ifdef __APPLE__
    pthread_setname_np("match");
#elif defined(__linux__)
    pthread_setname_np(pthread_self(), "match");
#endif
    std::unique_lock lock(mutex_);
    while (true) {
        wake_.wait(lock, [this] { return work_ || ends_; });
        if (!work_) return; // not before what was begun is over
        const auto work = std::exchange(work_, nullptr);
        lock.unlock();
        std::exception_ptr fault;
        try {
            work();
        } catch (const std::exception& e) {
            spdlog::error("The match has a fault: {}", e.what());
            fault = std::current_exception();
        } catch (...) {
            spdlog::error("The match has a fault without a name");
            fault = std::current_exception();
        }
        lock.lock();
        if (fault) fault_ = fault;
        works_.store(false, std::memory_order_release);
        works_.notify_all();
    }
}

void MatchThread::start(std::function<void()> work) {
    OSC_CHECK(match_rests(), "two beats of a match at once");
    works_.store(true, std::memory_order_release); // before the first question of the thread that starts it
    {
        const std::lock_guard lock(mutex_);
        work_ = std::move(work);
    }
    wake_.notify_one();
}

void MatchThread::wait() const { works_.wait(true, std::memory_order_acquire); }

bool MatchThread::wait_for(std::chrono::microseconds time) const {
    const auto until = std::chrono::steady_clock::now() + time;
    while (!match_rests()) {
        if (std::chrono::steady_clock::now() >= until) return false;
        std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
    return true;
}

void MatchThread::finish() {
    wait();
    std::exception_ptr fault;
    {
        const std::lock_guard lock(mutex_);
        fault = std::exchange(fault_, nullptr);
    }
    if (fault) std::rethrow_exception(fault);
}

void MatchThread::wait_at_the_door(const char* who) {
    if (++intrusions_ <= 10) spdlog::error("{} asks the match while a beat of it is calculated. It waits for the end.", who);
    works_.wait(true, std::memory_order_acquire);
}

} // namespace osc
