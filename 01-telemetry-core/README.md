# Phase 01: Telemetry & Low-Latency Core (`01-telemetry-core`)

Lock-free IPC, cycle-accurate timing, pre-faulted percentile histograms, and non-blocking text + binary logging shared across every HFT-Engine phase.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`ZeroCopySPSC<T, Cap>`** | [`zero_copy_spsc.hpp`](include/hft/telemetry/zero_copy_spsc.hpp) | Cache-line padded (`128B` ARM64 / `64B` x86_64) SPSC ring buffer with zero-copy slot reservation (`get_write_slot`/`commit_write`, `peek_read_slot`/`commit_read`, `consume_batch`). |
| **`TscClock`** | [`tsc_clock.hpp`](include/hft/telemetry/tsc_clock.hpp) / [`tsc_clock.cpp`](src/tsc_clock.cpp) | Reads `cntvct_el0` / `cntfrq_el0` (`24 MHz` on ARM64) or calibrated `RDTSC`/`RDTSCP` (x86_64) with 128-bit shift multipliers; members initialized directly via initializer list helpers. |
| **`HdrHistogram`** | [`hdr_histogram.hpp`](include/hft/telemetry/hdr_histogram.hpp) / [`hdr_histogram.cpp`](src/hdr_histogram.cpp) | Pre-allocated & page-prefaulted logarithmic latency histogram (`1 ns`–`10 ms`, 3 significant digits) computing `p50`–`p99.999`, `min`, `max`, `mean`. |
| **`AsyncLogger`** | [`async_logger.hpp`](include/hft/telemetry/async_logger.hpp) / [`async_logger.cpp`](src/async_logger.cpp) | Lock-free `try_log`, `try_logf`, and zero-`vsnprintf` binary `try_log_event` (`LogKind`/`RawLogEvent` union inside `128B` `LogEntry`) drained on `cold_logger_core`. |

---

## Key Optimizations & Improvements

1. **`ZeroCopySPSC` Architecture & `consume_batch`**: Direct in-place read/write slot pointers, cached peer cursors (`cached_read_idx_`, `cached_write_idx_`), `kCacheLineSize` alignment (`128B` ARM64 / `64B` x86_64), compile-time lock-free checks, and `consume_batch(fn, max_batch)` (single `release` store per batch). Removed unused `peek_read_slot() const` and `peek_next_read_slot()`.
2. **Zero-Queueing Latency Consumer**: `bench_spsc_oneway_latency` drains via `consume_batch(..., 64)`, issuing one `isb` (`stop_cycles()`) per batch followed by `now_cycles()` (`mrs cntvct_el0`) per slot (architecturally ordered after the `acquire` load of `write_idx_`, zero inversions) and accumulating raw cycles `< 4096` in an L1-resident array flushed post-run — dropping `p50` from `1,917–3,125 ns` to **`42 ns`** and `p90` from `6,043–48,543 ns` to **`83 ns`** (`mean=252.70–550.77 ns` in non-preempted runs).
3. **Zero-`vsnprintf` Binary Event Logging (`try_log_event`)**: Hot callers enqueue a compact `RawLogEvent` tagged with `LogKind` (`kOrderSent`, `kRiskReject`, `kDiscrepancy`) inside the existing `128B` `LogEntry`; string formatting executes strictly on the cold background thread (**3.3× faster mean** at `n=1M`).
4. **Member Initializer Lists & Dead-Code Cleanup**: `HdrHistogram` metadata fields reordered in topological dependency order (zero extra padding) so all members initialize in the initializer list; `TscClock` uses shared `measure_freq_hz`/`compute_mul`/`compute_inv_mul` helpers; removed unused `set_min_level`, `set_worker_core`, and `worker_core`.
5. **Pre-Faulted `HdrHistogram` & Percentile Clamping**: Page-prefaulted at construction; `value_at_percentile` clamps bucket bounds to `[min_value_, max_value_]` so `min <= p50 <= ... <= p99.999 <= max`.
6. **Cold-Core `AsyncLogger` & Unthrottled Benchmarks**: Worker thread pinned with `ThreadPath::kColdBackground`; `bench_telemetry` pins hot threads with `pin_thread(..., kHotRealtime, 0, 0)` (no `50 µs` Mach RT throttling).

---

## Benchmarks & Tests

Measured in Release build on ARM64 (`24 MHz` `cntfrq_el0`, 8 cores, `n = 1M–20M`):

```text
TscClock freq: 24000000 Hz (cores=8)
[ZeroCopySPSC 2-Thread Throughput (64B slot)] 53.97 M msgs/sec (20000000 msgs in 0.371 s)
[ZeroCopySPSC One-Way Latency] n=1000000 | min=0 ns | mean=279.27 ns | p50=42 | p90=83 | p99=7835 | p99.9=37727 | p99.99=48543 | p99.999=50175 | max=50333 ns
[ZeroCopySPSC Single-Thread Push+Pop] n=2000000 | min=0 ns | mean=19.60 ns | p50=0 | p90=42 | p99=42 | p99.9=42 | p99.99=83 | p99.999=2375 | max=25667 ns
[AsyncLogger try_logf] n=1000000 | min=0 ns | mean=78.04 ns | p50=42 | p90=167 | p99=208 | p99.9=208 | p99.99=333 | p99.999=7667 | max=25667 ns
[AsyncLogger try_log_event] n=1000000 | min=0 ns | mean=23.95 ns | p50=42 | p90=42 | p99=83 | p99.9=83 | p99.99=125 | p99.999=875 | max=31750 ns
```

### Run Standalone
```bash
./build-release/01-telemetry-core/bench_telemetry
ctest --test-dir build-release -R "test_zero_copy_spsc|test_tsc_clock|test_hdr_histogram|test_async_logger" --output-on-failure
```
