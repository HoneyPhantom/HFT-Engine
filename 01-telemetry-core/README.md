# Phase 01: Telemetry & Low-Latency Core (`01-telemetry-core`)

Lock-free IPC, cycle-accurate timing, pre-faulted percentile histograms, and non-blocking logging shared across every HFT-Engine phase.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`ZeroCopySPSC<T, Cap>`** | [`zero_copy_spsc.hpp`](include/hft/telemetry/zero_copy_spsc.hpp) | Cache-line padded (`128B` ARM64 / `64B` x86_64) SPSC ring buffer with zero-copy slot reservation (`get_write_slot`/`commit_write`, `peek_read_slot`/`commit_read`). |
| **`TscClock`** | [`tsc_clock.hpp`](include/hft/telemetry/tsc_clock.hpp) / [`tsc_clock.cpp`](src/tsc_clock.cpp) | Reads `cntvct_el0` / `cntfrq_el0` (`24 MHz` on ARM64) or calibrated `RDTSC`/`RDTSCP` (x86_64) using fixed-point 128-bit shift multipliers for cycle $\leftrightarrow$ nanosecond conversion. |
| **`HdrHistogram`** | [`hdr_histogram.hpp`](include/hft/telemetry/hdr_histogram.hpp) / [`hdr_histogram.cpp`](src/hdr_histogram.cpp) | Pre-allocated & page-prefaulted logarithmic latency histogram (`1 ns`–`10 ms`, 3 significant digits) computing `p50`–`p99.999`, `min`, `max`, `mean`. |
| **`AsyncLogger`** | [`async_logger.hpp`](include/hft/telemetry/async_logger.hpp) / [`async_logger.cpp`](src/async_logger.cpp) | Lock-free formatting/log submission (`try_logf`) drained by a background thread pinned to `cold_logger_core` (`ThreadPath::kColdBackground`). |

---

## Key Optimizations & Improvements

1. **`ZeroCopySPSC` Architecture**:
   - Replaced copying queue semantics with direct in-place read/write slot pointers (`get_write_slot()`, `peek_read_slot()`).
   - Caches peer index counters (`cached_read_idx_`, `cached_write_idx_`) to avoid cross-core cache invalidations on `std::memory_order_acquire` loads when the ring is non-empty/non-full.
   - Compile-time checks validate power-of-2 capacity, nothrow move/default constructibility, and lock-free `std::atomic<std::size_t>`.
2. **Cache-Line Awareness (`kCacheLineSize`)**:
   - Automatically aligns shared atomic cursors and hot slots to `128B` on Apple Silicon/ARM64 (`64B` on x86_64) via `HFT_ALIGN_CACHELINE`.
3. **Compile-Time C++23 Hot-Path Invariants (`HFT_INVARIANT` / `HFT_ASSUME`)**:
   - Hot queue commit paths emit C++23 `[[assume(...)]]` hints in release builds while checking preconditions deterministically in debug builds.
4. **Pre-Faulted `HdrHistogram` & Percentile Clamping Fix**:
   - Constructor touches bucket storage every 512 entries so page faults never occur during live recording.
   - Fixed `value_at_percentile` overshoot bug by clamping bucket upper bounds (`highest_equivalent_value`) to `[min_value_, max_value_]`, guaranteeing `min <= p50 <= ... <= p99.999 <= max`.
5. **Cold-Core `AsyncLogger`**:
   - Background writer thread runs via `pin_thread({worker_core_, ThreadPath::kColdBackground})` so formatting/I/O never competes with P-core hot loops (`QOS_CLASS_UTILITY` on macOS, `SCHED_BATCH` on Linux).

---

## Benchmarks & Tests

Measured in Release build on ARM64 (`24 MHz` `cntfrq_el0`, 8 cores):

```text
TscClock freq: 24000000 Hz (cores=8)
[ZeroCopySPSC 2-Thread Throughput (64B slot)] 53.54 M msgs/sec (20000000 msgs in 0.374 s)
[ZeroCopySPSC One-Way Latency] n=1000000 | min=42 ns | mean=9870.78 ns | p50=7375 | p90=21007 | p99=44735 | p99.9=51295 | p99.99=52607 | p99.999=52639 | max=52667 ns
[ZeroCopySPSC Single-Thread Push+Pop] n=2000000 | min=0 ns | mean=20.22 ns | p50=0 | p90=42 | p99=42 | p99.9=42 | p99.99=792 | p99.999=1417 | max=5292 ns
[AsyncLogger try_logf] n=100000 | min=0 ns | mean=86.54 ns | p50=42 | p90=167 | p99=208 | p99.9=792 | p99.99=1917 | p99.999=4835 | max=5250 ns
```

### Run Standalone
```bash
./build-release/01-telemetry-core/bench_telemetry
ctest --test-dir build-release -R "test_zero_copy_spsc|test_tsc_clock|test_hdr_histogram|test_async_logger" --output-on-failure
```
