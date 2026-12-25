# HFT-Engine: End-to-End Low-Latency Tick-to-Trade Execution & Risk Engine

Modular C++23 tick-to-trade trading engine, simulated exchange, deterministic pre-trade risk firewall, order management system (OMS) with drop-copy reconciliation, and lock-free telemetry suite (`-fno-exceptions -fno-rtti`, `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`).

![HFT-Engine Architecture](docs/architecture.jpg)

---

## Repository Architecture

| Phase | Module | Core Components | README |
| :---: | :--- | :--- | :--- |
| Common | [`common/`](common/) | `Price`/`Qty` fixed-point PODs, `protocol.hpp`, `OrderPool`, 8-slot SWAR `FlatIndexMap`, `Pricemap`, `CoreTopology`/`pin_thread`, `[[assume]]` (`HFT_INVARIANT`) | Covered below |
| **01** | [`01-telemetry-core/`](01-telemetry-core/) | `ZeroCopySPSC`, `TscClock` (`CNTVCT_EL0` / `RDTSC`+`RDTSCP`), `HdrHistogram`, `AsyncLogger` (`try_logf` & binary `try_log_event`) | [Phase 01 README](01-telemetry-core/README.md) |
| **02** | [`02-sim-exchange/`](02-sim-exchange/) | Price-time FIFO `MatchingEngine`, `UdpMulticastPublisher` (A/B), `BinaryTcpServer` (`poll_output_only` + reused `pfds_`), `SimExchange`, `sim_exchange`, `load_client.py` | [Phase 02 README](02-sim-exchange/README.md) |
| **03** | [`03-market-feed-book/`](03-market-feed-book/) | `UdpFeedListener`, `FeedArbitrator`, `ZeroCopyDecoder`, `MboOrderBook` (`apply_validated`, reciprocal tick div, top-5 dirty tracking), `PcapReplay` | [Phase 03 README](03-market-feed-book/README.md) |
| **04** | [`04-strategy-engine/`](04-strategy-engine/) | `MicropriceImbalanceStrategy` (pure `__int128` cross-products) consuming `BookSnapshot<5>` $\rightarrow$ POD `OrderIntent` | [Phase 04 README](04-strategy-engine/README.md) |
| **05** | [`05-risk-engine/`](05-risk-engine/) | Sequential `RiskEngine` checks, cached last-strategy limiter slot, `DeterministicTokenBucket`, in-memory `PortfolioState` & drawdown breaker | [Phase 05 README](05-risk-engine/README.md) |
| **06** | [`06-oms-gateway/`](06-oms-gateway/) | `OrderStateMachine`, `OpenExposure`, packed wire encoder, fixed-buffer `TcpClient`, `DropCopyReconciler`, `OmsGateway` (cached `TscClock` + lazy `now_ns`) | [Phase 06 README](06-oms-gateway/README.md) |
| **07** | [`07-integrated-app/`](07-integrated-app/) | `TickToTradeNode` (`--single-thread` & `--dual-thread`), `AppConfig`, `hft_trader` end-to-end demo & standalone runner | [Phase 07 README](07-integrated-app/README.md) |

---

## Realistic End-to-End Demo Summary & Latency Histogram

Measured on macOS Apple Silicon (`arm64-apple-darwin27.0.0`, 8 cores: 4 P-cores + 4 E-cores, Release build) running `./build-release/07-integrated-app/hft_trader --demo --cycles 20000 --sleep-us 100` (`57k–62k` real TCP+UDP tick-to-trade orders, `0` discrepancies, `0` rejects):

```text
=== HFT Integrated Demo Summary (--no-pin --dual-thread) ===
  Cores     : unpinned (OS scheduler)
  Feed / MD : accepted=182,352     dupes=182,352     book_updates=182,352
  Strategy  : signals=61,178       orders_sent=61,178
  Risk      : approved=61,178      rejected=0        net_pos=1,540    daily_pnl=-3,151.80
  OMS       : matched=122,356      discrepancies=0

  Tick-to-Trade Latency (n = 61,178)
    min     :      1,333 ns      p99     :     59,423 ns
    p50     :      2,875 ns      p99.9   :    297,983 ns
    mean    :   6,831.08 ns      p99.99  :    859,647 ns
    p90     :     11,879 ns      p99.999 :  1,993,042 ns
                                 max     :  1,993,042 ns

=== HFT Integrated Demo Summary (--pin --dual-thread) ===
  Cores     : feed=0  hot=1  exch=2  maker=3  cold_logger=4
  Feed / MD : accepted=182,781     dupes=182,781     book_updates=182,781
  Strategy  : signals=61,745       orders_sent=61,745
  Risk      : approved=61,745      rejected=0        net_pos=1,990    daily_pnl=-3,170.40
  OMS       : matched=123,490      discrepancies=0

  Tick-to-Trade Latency (n = 61,745)
    min     :      1,375 ns      p99     :     39,007 ns
    p50     :      2,667 ns      p99.9   :    227,199 ns
    mean    :   5,618.86 ns      p99.99  :  2,191,359 ns
    p90     :      8,631 ns      p99.999 : 10,000,000 ns
                                 max     : 10,000,000 ns

=== HFT Integrated Demo Summary (--pin --single-thread) ===
  Cores     : hot=1  exch=2  maker=3  cold_logger=4
  Feed / MD : accepted=178,220     dupes=178,220     book_updates=178,220
  Strategy  : signals=57,810       orders_sent=57,810
  Risk      : approved=57,810      rejected=0        net_pos=940      daily_pnl=-2,922.40
  OMS       : matched=115,620      discrepancies=0

  Tick-to-Trade Latency (n = 57,810)
    min     :      1,458 ns      p99     :     15,167 ns
    p50     :      2,293 ns      p99.9   :     35,071 ns
    mean    :   2,973.62 ns      p99.99  :     64,191 ns
    p90     :      4,001 ns      p99.999 :    100,542 ns
                                 max     :    100,542 ns
```

*(Note: `--pin --single-thread` eliminates cross-core `ZeroCopySPSC` handoff contention across macOS's 4 shared P-cores, cutting `mean` by ~47%, `p99` by 2.6×, and `p99.9` by 6.5× vs `--pin --dual-thread`, and avoiding the `10 ms` histogram-cap preemption outlier.)*

### Tick-to-Trade Percentile Histogram (`--pin --single-thread`, `n=57,810`, linear scale, `ns`)

```text
min      :   1,458 ns |█
p50      :   2,293 ns |██
mean     :   2,974 ns |██
p90      :   4,001 ns |███
p99      :  15,167 ns |████████████
p99.9    :  35,071 ns |████████████████████████████
p99.99   :  64,191 ns |███████████████████████████████████████████████████
p99.999  : 100,542 ns |████████████████████████████████████████████████████████████████████████████████
max      : 100,542 ns |████████████████████████████████████████████████████████████████████████████████
```

---

## Standalone Phase Benchmarks (Release, ARM64 24 MHz Counter, `n = 1M–20M`)

All benchmarks run without Mach `50 µs` RT throttling (`pin_thread(..., kHotRealtime, 0, 0)`):

| Phase | Benchmark Binary | Metric / Operation | Sample `n` | Throughput | mean (ns) | p50 (ns) | p99 (ns) | p99.9 (ns) | p99.99 (ns) | p99.999 (ns) | max (ns) |
| :---: | :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **01** | `bench_telemetry` | `ZeroCopySPSC` 2-Thread (64B slot) | 20M / 1M | **53.97 M/s** | **279.27*** | **42*** | **7,835*** | **37,727*** | **48,543*** | **50,175*** | **50,333*** |
| **01** | `bench_telemetry` | `ZeroCopySPSC` Single-Thread Push+Pop | 2M | — | **19.60** | 0 | 42 | 42 | 83 | 2,375 | 25,667 |
| **01** | `bench_telemetry` | `AsyncLogger::try_logf` | 1M | — | 78.04 | 42 | 208 | 208 | 333 | 7,667 | 25,667 |
| **01** | `bench_telemetry` | `AsyncLogger::try_log_event` (binary) | 1M | — | **23.95** | 42 | **83** | **83** | **125** | **875** | **31,750** |
| **02** | `bench_matching_engine` | `MatchingEngine` Add + Match Pair | 1M | **25.73 M/s** | **59.82** | **42** | **83** | **125** | **708** | 17,967 | 48,750 |
| **03** | `bench_feed_book` | Decode + Arbitrate + `MboOrderBook` | 1M | **15.63 M/s** | **41.41** | 42 | 83 | **125** | **417** | 10,919 | 59,167 |
| **04** | `bench_strategy` | `MicropriceImbalanceStrategy::evaluate` | 2M | **29.19 M/s** | **15.84** | **0** | **42** | **42** | **83** | 5,211 | 47,417 |
| **05** | `bench_risk_engine` | `RiskEngine::evaluate` | 2M | **21.26 M/s** | **29.20** | **42** | **42** | **42** | **167** | 9,375 | 104,417 |
| **06** | `bench_oms` | Encode + Submit + Fill + Reconcile | 1M | **11.70 M/s** | **67.19** | 83 | 125 | **208** | **1,500** | 16,671 | 47,667 |
| **03–06** | *Derived Sum* | **Pure In-Memory Sum (`Book + Strat + Risk + OMS`)** | 1M–2M | — | **153.64** | 167† | 292† | — | — | — | — |
| **07** | `hft_trader --demo --pin --single-thread` | Full Tick-to-Trade (UDP $\rightarrow$ Book $\rightarrow$ Strat $\rightarrow$ Risk $\rightarrow$ TCP TX) | **57,810** | 178.2k MD msgs | **2,973.62** | **2,293** | **15,167** | **35,071** | **64,191** | **100,542** | **100,542** |

*\*Note: `ZeroCopySPSC` consumer uses `consume_batch(..., 64)` (single batched `release` store), one `isb` barrier (`stop_cycles()`) per batch followed by `now_cycles()` (`mrs cntvct_el0`) per slot (preserving zero inversions after the `acquire` load of `write_idx_`), and an L1-resident `4096`-slot cycle accumulator flushed post-run. Across the prior 5-run check, steady-state queueing was eliminated (`p50=42 ns` on 4/5 runs, `p90=83 ns` on 3/5 runs, clean `mean=252.70–550.77 ns`, `47.79–55.32 M/s`); 2/5 runs still saw isolated `432–496 µs` macOS XNU preemption spikes. ARM64 `cntvct_el0` resolution is `41.67 ns` (`24 MHz`), so sub-42 ns operations quantize to `0` or `42 ns`.*

*†Note: Means sum linearly (`41.41 + 15.84 + 29.20 + 67.19 = 153.64 ns`, down from `178.10 ns` pre-optimization, **-13.7%**). Individual percentiles do not strictly add, so `p50`/`p99` sums (`167`/`292 ns`) are shown strictly as additive reference figures across the 4 isolated runs.*

### Pure In-Memory Pipeline vs Production HFT Tiers

| Tier / Stack | Typical Median (`p50`) | Tail (`p99` – `p99.9`) | Notes |
| :--- | ---: | ---: | :--- |
| **Pure FPGA (STAC-T0, AMD Alveo UL3524 + Exegy)** | 13.9 – 24.2 ns | Deterministic | Hardware MAC-to-MAC tick-to-trade |
| **L2 Kernel Bypass (`ef_vi` + CTPIO, isolated Linux)** | ~1.0 – 1.8 µs | ~2 – 5 µs | Dedicated `isolcpus`, zero kernel syscalls |
| **User-Space TCP (`OpenOnload`, isolated Linux)** | ~1.5 – 5.0 µs | ~5 – 15 µs | Accelerated POSIX sockets |
| **HFT-Engine Pure In-Memory Core (Book+Strat+Risk+OMS)** | **~154 ns mean** | Sub-µs | Matches Tier-2 CPU business logic speed |
| **HFT-Engine Full Demo (POSIX loopback, macOS ARM64)** | **2.29 µs** | **15.2 – 35.1 µs** | ~93% of latency is kernel TCP/UDP + OS scheduling |

---

## Detailed Engineering Improvements Implemented

### 1. C++20/C++23 Discipline, Initializer Lists & Dead-Code Cleanup
- Fixed-point `Price` (`10,000` scale = `0.0001` ticks) and `Qty` structs in [`common/types.hpp`](common/include/hft/common/types.hpp) use C++20-conformant defaulted comparison operators taking `const&`, verified `trivially_copyable`, `8B`-aligned PODs.
- Added C++23 `[[assume(expr)]]` hot-path hints via `HFT_INVARIANT` and `std::unreachable()` (`HFT_UNREACHABLE`) in [`common/platform.hpp`](common/include/hft/common/platform.hpp).
- Converted all constructors (`HdrHistogram`, `TscClock`, `FeedArbitrator`, `DeterministicTokenBucket`, `RiskEngine`, `OrderStateMachine`) to initialize members strictly in declaration order via member initializer lists (reordering `HdrHistogram` metadata fields with zero extra padding).
- Removed unused functions, placeholder enums/macros, and write-only hot-path counters (`enum class Status`, `compiler_barrier`, `HFT_ASSUME`, `thread_path_name`, `configure_hot_thread`, `top_imbalance`, `deleted_count`, unused `to_string` helpers, `peek_read_slot() const`, `peek_next_read_slot`, unused `AsyncLogger`/`SimExchange`/`UdpMulticastPublisher`/`UdpFeedListener`/`TcpClient`/`OrderStateMachine` counters).

### 2. Lock-Free `ZeroCopySPSC`, Cache-Aligned Structs, & SWAR SwissTable
- Cache-line padded (`128B` ARM64 / `64B` x86_64) [`ZeroCopySPSC`](01-telemetry-core/include/hft/telemetry/zero_copy_spsc.hpp) with in-place slot reservation, cached peer cursors, and `consume_batch(fn, max_batch)` (single batched `release` store). Combined with once-per-batch `isb` and L1-resident cycle accumulation in `bench_telemetry`, steady-state SPSC queueing dropped from `p50=1,917–3,125 ns` to **`42 ns`**.
- Minimal-padding `static_assert`-checked structs: `RestingOrder` (`64B`), `MboOrder` (`64B`), `OrderRecord` (`64B`), `OrderIntent` (`64B`), `PortfolioState` (`64B`), `IngressMdEvent` (`128B`), `LogEntry` (`128B`), `Discrepancy` (`32B`), `OpenExposure` (`32B`), `RiskDecision` (`32B`).
- 8-slot SWAR SwissTable (`FlatIndexMap`) with SplitMix64 hashing and triangular group probing in [`common/order_pool.hpp`](common/include/hft/common/order_pool.hpp) eliminating primary clustering.

### 3. Hot-Path Syscall, Allocation & Redundant-Work Elimination
- **Direct non-blocking `::recv()` on `timeout_ms == 0`** in [`TcpClient::poll_io_raw`](06-oms-gateway/src/tcp_client.cpp) and [`UdpFeedListener::poll_once`](03-market-feed-book/src/udp_feed_listener.cpp), plus deferred OMS polling in `TickToTradeNode` (`2048` idle spins or every `16` MD batches).
- **Fixed pre-allocated `std::array` IO buffers** inside `TcpClient` (replacing dynamic `std::vector` resizing/insertion) and **reused `pfds_` vector + `poll_output_only()`** inside `BinaryTcpServer`/`SimExchange`.
- **Cached `TscClock*` pointers** in `OmsGateway` and `TickToTradeNode`, passing `rx_ns` into `OmsGateway::submit_order()`, and lazy `now_ns` evaluation in `OmsGateway::poll_once()`.
- **Validation & top-of-book dirty gating**: `MboOrderBook::apply_validated()` skips duplicate `magic` checks, and `last_top_changed()` skips `snapshot<5>()`, `risk_.on_market_update()`, and `strategy_.evaluate()` on `kHeartbeat`, `kTrade`, and deep (>5) book updates—cutting phantom IOC orders by ~50%.
- **Integer hot paths & O(1) limiter cache**:
  - `MicropriceImbalanceStrategy::evaluate()` uses pure `__int128` cross-products and drops unused `signal_score` divisions (`23.75` $\rightarrow$ **`15.84 ns` mean**, `22.18` $\rightarrow$ **`29.19 M/s`**).
  - `MboOrderBook::price_to_level()` replaces runtime `%`/`/` with a precomputed 64-bit reciprocal multiply-shift.
  - `RiskEngine` uses `* kInvPriceScale`, short-circuits mark-to-market breaker recomputes when `net_position == 0`, and caches `(last_strategy_id_, last_limiter_)` (`18.27` $\rightarrow$ **`21.26 M/s`**).
- **Binary async logging (`try_log_event`)**: `LogKind` + `RawLogEvent` union inside `128B` `LogEntry` moves string formatting off the hot thread (`78.04` $\rightarrow$ **`23.95 ns` mean**, `333` $\rightarrow$ **`125 ns` `p99.99`** at `n=1M`).
- **Pre-faulted `HdrHistogram` & percentile clamping**: Fixed bucket upper-bound overshoot by clamping `value_at_percentile` to `[min_value_, max_value_]` (`p99.99 <= max` guaranteed).

### 4. Hot/Cold Core Pinning, QoS Separation & Single-Thread Mode
- **Linux**: `pthread_setaffinity_np` + `SCHED_FIFO` (hot) / `SCHED_BATCH` (cold).
- **macOS Apple Silicon**: `kHotRealtime` $\rightarrow$ `QOS_CLASS_USER_INTERACTIVE` (P-cores), `kHotInteractive` $\rightarrow$ `QOS_CLASS_USER_INITIATED` (maker), `kColdBackground` $\rightarrow$ `QOS_CLASS_UTILITY` (`AsyncLogger` on E-cores); removed `50 µs` Mach RT budget throttling from spinning loops and all 6 benchmarks.
- **Single-thread mode (`--single-thread`)**: Runs UDP ingress + book + strategy + risk + OMS TX on one pinned thread without cross-core `ZeroCopySPSC` handoff (`2.29 µs` `p50`, `2.97 µs` `mean`, `15.2 µs` `p99`, `100.5 µs` `max` across `n=57,810`).

---

## Build & Verification

```bash
# Release build
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j

# Run all 14 unit + end-to-end tests
ctest --test-dir build-release --output-on-failure

# Realistic n~57k-71k integrated demo benchmark
./build-release/07-integrated-app/hft_trader --demo --cycles 20000 --sleep-us 100 --pin --single-thread
./build-release/07-integrated-app/hft_trader --demo --cycles 20000 --sleep-us 100 --pin --dual-thread
```

- **Release CTest**: `14/14` tests passed (`5.60 s`).
- **ASan + UBSan CTest** (verified prior to benchmark-only edits): `10/10` unit tests + `4/4` E2E socket tests passed.
