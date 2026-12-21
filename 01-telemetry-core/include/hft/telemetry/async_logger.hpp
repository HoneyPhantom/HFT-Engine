#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string_view>
#include <thread>

#include "hft/telemetry/zero_copy_spsc.hpp"

namespace hft::telemetry {

enum class LogLevel : std::uint8_t {
    kTrace = 0,
    kDebug,
    kInfo,
    kWarn,
    kError,
};

struct HFT_ALIGN_CACHELINE LogEntry {
    static constexpr std::size_t kMaxMsgLen = 114;

    std::uint64_t tsc_cycles{0};
    std::uint32_t seq{0};
    LogLevel level{LogLevel::kInfo};
    std::uint8_t msg_len{0};
    char msg[kMaxMsgLen]{};
};

static_assert(sizeof(LogEntry) == 128);
static_assert(alignof(LogEntry) == common::kCacheLineSize);
static_assert(std::is_trivially_copyable_v<LogEntry>);

class AsyncLogger {
public:
    static constexpr std::size_t kQueueCapacity = 8192;

    explicit AsyncLogger(std::FILE* output = stdout,
                         LogLevel min_level = LogLevel::kInfo,
                         bool owns_file = false,
                         int worker_core = 4,
                         bool pin_worker = true) noexcept;
    ~AsyncLogger();

    AsyncLogger(const AsyncLogger&) = delete;
    AsyncLogger& operator=(const AsyncLogger&) = delete;

    void start() noexcept;
    void stop() noexcept;
    void flush() noexcept;

    [[nodiscard]] bool try_log(LogLevel level, std::string_view message) noexcept;

    [[gnu::format(printf, 3, 4)]]
    bool try_logf(LogLevel level, const char* fmt, ...) noexcept;

    void set_min_level(LogLevel level) noexcept {
        min_level_.store(level, std::memory_order_relaxed);
    }

    void set_worker_core(int core_id, bool enable_pin = true) noexcept {
        worker_core_ = core_id;
        pin_worker_ = enable_pin;
    }

    [[nodiscard]] int worker_core() const noexcept { return worker_core_; }

    [[nodiscard]] std::uint64_t logged_count() const noexcept {
        return logged_count_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint64_t dropped_count() const noexcept {
        return dropped_count_.load(std::memory_order_relaxed);
    }

private:
    void worker_loop() noexcept;
    std::size_t drain_batch() noexcept;
    void write_entry(const LogEntry& entry) noexcept;

    std::FILE* output_{stdout};
    std::uint64_t start_cycles_{0};
    std::unique_ptr<ZeroCopySPSC<LogEntry, kQueueCapacity>> ring_;
    std::atomic<std::uint64_t> logged_count_{0};
    std::atomic<std::uint64_t> dropped_count_{0};
    std::thread worker_;
    std::uint32_t next_seq_{0};
    int worker_core_{4};
    std::atomic<LogLevel> min_level_{LogLevel::kInfo};
    std::atomic<bool> running_{false};
    bool owns_file_{false};
    bool pin_worker_{true};
};

}  // namespace hft::telemetry
