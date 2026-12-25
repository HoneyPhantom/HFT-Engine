#include "hft/telemetry/async_logger.hpp"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstring>

#include "hft/common/platform.hpp"
#include "hft/common/thread_utils.hpp"
#include "hft/telemetry/tsc_clock.hpp"

namespace hft::telemetry {

namespace {

const char* level_tag(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::kTrace: return "TRACE";
        case LogLevel::kDebug: return "DEBUG";
        case LogLevel::kInfo:  return "INFO ";
        case LogLevel::kWarn:  return "WARN ";
        case LogLevel::kError: return "ERROR";
    }
    HFT_UNREACHABLE();
}

}  // namespace

AsyncLogger::AsyncLogger(std::FILE* output, LogLevel min_level, bool owns_file,
                         int worker_core, bool pin_worker) noexcept
    : output_(output ? output : stdout),
      start_cycles_(TscClock::now_cycles()),
      ring_(std::make_unique<ZeroCopySPSC<LogEntry, kQueueCapacity>>()),
      worker_core_(worker_core),
      min_level_(min_level),
      owns_file_(owns_file && output != nullptr),
      pin_worker_(pin_worker) {
    (void)TscClock::instance();
}

AsyncLogger::~AsyncLogger() {
    stop();
    if (owns_file_ && output_ != nullptr) {
        std::fclose(output_);
        output_ = nullptr;
    }
}

void AsyncLogger::start() noexcept {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    start_cycles_ = TscClock::now_cycles();
    worker_ = std::thread([this]() noexcept { worker_loop(); });
}

void AsyncLogger::stop() noexcept {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    std::fflush(output_);
}

void AsyncLogger::flush() noexcept {
    while (!ring_->empty()) {
        if (!running_.load(std::memory_order_acquire)) {
            drain_batch();
            break;
        }
        std::this_thread::yield();
    }
    std::fflush(output_);
}

bool AsyncLogger::try_log(LogLevel level, std::string_view message) noexcept {
    if (static_cast<std::uint8_t>(level) <
        static_cast<std::uint8_t>(min_level_.load(std::memory_order_relaxed))) {
        return true;
    }
    LogEntry* slot = ring_->get_write_slot();
    if (slot == nullptr) [[unlikely]] {
        dropped_count_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    slot->tsc_cycles = TscClock::now_cycles();
    slot->seq = next_seq_++;
    slot->level = level;
    slot->kind = LogKind::kText;
    const std::size_t copy_len = std::min(message.size(), LogEntry::kMaxMsgLen - 1);
    slot->msg_len = static_cast<std::uint8_t>(copy_len);
    if (copy_len > 0) {
        std::memcpy(slot->payload.msg, message.data(), copy_len);
    }
    slot->payload.msg[copy_len] = '\0';
    ring_->commit_write();
    return true;
}

bool AsyncLogger::try_logf(LogLevel level, const char* fmt, ...) noexcept {
    if (static_cast<std::uint8_t>(level) <
        static_cast<std::uint8_t>(min_level_.load(std::memory_order_relaxed))) {
        return true;
    }
    LogEntry* slot = ring_->get_write_slot();
    if (slot == nullptr) [[unlikely]] {
        dropped_count_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    slot->tsc_cycles = TscClock::now_cycles();
    slot->seq = next_seq_++;
    slot->level = level;
    slot->kind = LogKind::kText;

    va_list args;
    va_start(args, fmt);
    const int written = std::vsnprintf(slot->payload.msg, LogEntry::kMaxMsgLen, fmt, args);
    va_end(args);

    if (written <= 0) {
        slot->msg_len = 0;
        slot->payload.msg[0] = '\0';
    } else {
        const std::size_t bounded =
            std::min(static_cast<std::size_t>(written), LogEntry::kMaxMsgLen - 1);
        slot->msg_len = static_cast<std::uint8_t>(bounded);
        slot->payload.msg[bounded] = '\0';
    }
    ring_->commit_write();
    return true;
}

bool AsyncLogger::try_log_event(LogLevel level, LogKind kind,
                                std::uint64_t a, std::uint64_t b, std::int64_t c,
                                std::uint32_t code, std::uint8_t side) noexcept {
    if (static_cast<std::uint8_t>(level) <
        static_cast<std::uint8_t>(min_level_.load(std::memory_order_relaxed))) {
        return true;
    }
    LogEntry* slot = ring_->get_write_slot();
    if (slot == nullptr) [[unlikely]] {
        dropped_count_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    slot->tsc_cycles = TscClock::now_cycles();
    slot->seq = next_seq_++;
    slot->level = level;
    slot->kind = kind;
    slot->msg_len = 0;
    slot->payload.event = RawLogEvent{a, b, c, code, side};
    ring_->commit_write();
    return true;
}

void AsyncLogger::worker_loop() noexcept {
    if (pin_worker_) {
        (void)common::pin_thread(
            common::ThreadPinConfig{worker_core_, common::ThreadPath::kColdBackground, 0, 0});
    }
    std::uint32_t idle_spins = 0;
    while (running_.load(std::memory_order_acquire)) {
        const std::size_t drained = drain_batch();
        if (drained > 0) {
            idle_spins = 0;
        } else {
            if (idle_spins == 0) {
                std::fflush(output_);
            }
            if (idle_spins < 64) {
                common::cpu_relax();
            } else if (idle_spins < 128) {
                std::this_thread::yield();
            } else {
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
            ++idle_spins;
        }
    }
    while (drain_batch() > 0) {
    }
}

std::size_t AsyncLogger::drain_batch() noexcept {
    constexpr std::size_t kMaxBatch = 64;
    std::size_t count = 0;
    while (count < kMaxBatch) {
        const LogEntry* slot = ring_->peek_read_slot();
        if (slot == nullptr) {
            break;
        }
        write_entry(*slot);
        ring_->commit_read();
        ++count;
    }
    if (count > 0) {
        logged_count_.fetch_add(count, std::memory_order_relaxed);
    }
    return count;
}

void AsyncLogger::write_entry(const LogEntry& entry) noexcept {
    const std::uint64_t delta_cycles =
        entry.tsc_cycles >= start_cycles_ ? (entry.tsc_cycles - start_cycles_) : 0;
    const std::uint64_t elapsed_ns = TscClock::instance().cycles_to_ns(delta_cycles);
    const std::uint64_t secs = elapsed_ns / 1'000'000'000ULL;
    const std::uint64_t sub_ns = elapsed_ns % 1'000'000'000ULL;

    switch (entry.kind) {
        case LogKind::kText:
            std::fprintf(output_, "[+%llu.%09llu] #%u [%s] %.*s\n",
                         static_cast<unsigned long long>(secs),
                         static_cast<unsigned long long>(sub_ns),
                         entry.seq,
                         level_tag(entry.level),
                         static_cast<int>(entry.msg_len),
                         entry.payload.msg);
            break;
        case LogKind::kOrderSent:
            std::fprintf(output_, "[+%llu.%09llu] #%u [%s] order_sent id=%llu side=%s px=%.4f qty=%lld\n",
                         static_cast<unsigned long long>(secs),
                         static_cast<unsigned long long>(sub_ns),
                         entry.seq,
                         level_tag(entry.level),
                         static_cast<unsigned long long>(entry.payload.event.a),
                         entry.payload.event.side == 0 ? "BUY" : "SELL",
                         static_cast<double>(entry.payload.event.b) / 10000.0,
                         static_cast<long long>(entry.payload.event.c));
            break;
        case LogKind::kRiskReject:
            std::fprintf(output_, "[+%llu.%09llu] #%u [%s] risk_reject reason=%u side=%u qty=%lld\n",
                         static_cast<unsigned long long>(secs),
                         static_cast<unsigned long long>(sub_ns),
                         entry.seq,
                         level_tag(entry.level),
                         static_cast<unsigned>(entry.payload.event.code),
                         static_cast<unsigned>(entry.payload.event.side),
                         static_cast<long long>(entry.payload.event.c));
            break;
        case LogKind::kDiscrepancy:
            std::fprintf(output_, "[+%llu.%09llu] #%u [%s] dc_discrepancy type=%u exec_id=%llu cl_id=%llu\n",
                         static_cast<unsigned long long>(secs),
                         static_cast<unsigned long long>(sub_ns),
                         entry.seq,
                         level_tag(entry.level),
                         static_cast<unsigned>(entry.payload.event.code),
                         static_cast<unsigned long long>(entry.payload.event.a),
                         static_cast<unsigned long long>(entry.payload.event.b));
            break;
    }
}

}  // namespace hft::telemetry
