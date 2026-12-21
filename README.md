# HFT-Engine: End-to-End Low-Latency Tick-to-Trade Execution & Risk Engine

Modular C++23 tick-to-trade trading engine, simulated exchange, deterministic pre-trade risk firewall, order management system (OMS) with drop-copy reconciliation, and lock-free telemetry suite (`-fno-exceptions -fno-rtti`, `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`).

![HFT-Engine Architecture](docs/architecture.jpg)

---

## Repository Architecture

| Phase | Module | Core Components | README |
| :---: | :--- | :--- | :--- |
| Common | [`common/`](common/) | `Price`/`Qty` fixed-point PODs, `protocol.hpp`, `OrderPool`, 8-slot SWAR `FlatIndexMap`, `PriceMap`, `CoreTopology`/`pin_thread`, `[[assume]]` (`HFT_INVARIANT`) | Covered below |
| **01** | [`01-telemetry-core/`](01-telemetry-core/) | `ZeroCopySPSC`, `TscClock` (`CNTVCT_EL0` / `RDTSC`+`RDTSCP`), `HdrHistogram`, `AsyncLogger` | [Phase 01 README](01-telemetry-core/README.md) |
| **02** | [`02-sim-exchange/`](02-sim-exchange/) | Price-time FIFO `MatchingEngine`, `UdpMulticastPublisher` (A/B), `BinaryTcpServer` (Order + Drop-Copy), `SimExchange`, `sim_exchange`, `load_client.py` | [Phase 02 README](02-sim-exchange/README.md) |
| **03** | [`03-market-feed-book/`](03-market-feed-book/) | `UdpFeedListener`, `FeedArbitrator`, `ZeroCopyDecoder`, `MboOrderBook`, `PcapReplay` | [Phase 03 README](03-market-feed-book/README.md) |
| **04** | [`04-strategy-engine/`](04-strategy-engine/) | `MicropriceImbalanceStrategy` consuming `BookSnapshot<5>` $\rightarrow$ POD `OrderIntent` | [Phase 04 README](04-strategy-engine/README.md) |
| **05** | [`05-risk-engine/`](05-risk-engine/) | Sequential `RiskEngine` checks, `DeterministicTokenBucket`, in-memory `PortfolioState` & drawdown breaker | [Phase 05 README](05-risk-engine/README.md) |
| **06** | [`06-oms-gateway/`](06-oms-gateway/) | `OrderStateMachine`, `OpenExposure`, packed wire encoder, `TcpClient`, `DropCopyReconciler`, `OmsGateway` | [Phase 06 README](06-oms-gateway/README.md) |
| **07** | [`07-integrated-app/`](07-integrated-app/) | `TickToTradeNode`, `AppConfig`, `hft_trader` end-to-end demo & standalone runner | [Phase 07 README](07-integrated-app/README.md) |

---

## Live Demo Summary & Latency Histogram

Measured on macOS Apple Silicon (`arm64-apple-darwin27.0.0`, 8 cores: 4 P-cores + 4 E-cores, Release build) running `./build-release/07-integrated-app/hft_trader --demo --cycles 250`:

```text
=== HFT Integrated Demo Summary (--no-pin) ===
Cores (pin=off): feed=0 hot=1 exch=2 maker=3 cold_logger=4
MD accepted=3750 dupes=3750 | Book updates=3750 | Signals=2500 | Orders sent=2500
Risk approved=2500 rejected=0 | Net pos=0 daily_pnl=-125.00
OMS matched=5000 discrepancies=0
[Tick-To-Trade] n=2500 | min=1875 ns | mean=4837.41 ns | p50=3459 | p90=6459 | p99=32671 | p99.9=86591 | p99.99=158333 | p99.999=158333 | max=158333 ns

=== HFT Integrated Demo Summary (--pin) ===
Cores (pin=on): feed=0 hot=1 exch=2 maker=3 cold_logger=4
MD accepted=3750 dupes=3750 | Book updates=3750 | Signals=2500 | Orders sent=2500
Risk approved=2500 rejected=0 | Net pos=0 daily_pnl=-125.00
OMS matched=5000 discrepancies=0
[Tick-To-Trade] n=2500 | min=1500 ns | mean=4472.69 ns | p50=3333 | p90=6167 | p99=30879 | p99.9=80895 | p99.99=129625 | p99.999=129625 | max=129625 ns
```

### Tick-to-Trade Percentile Comparison (`--pin`, `n=2500`, `ns`)

```text
min      :   1,500 ns |█
p50      :   3,333 ns |██
mean     :   4,473 ns |███
p90      :   6,167 ns |████
p99      :  30,879 ns |███████████████████
p99.9    :  80,895 ns |██████████████████████████████████████████████████
p99.99   : 129,625 ns |████████████████████████████████████████████████████████████████████████████████
p99.999  : 129,625 ns |████████████████████████████████████████████████████████████████████████████████
max      : 129,625 ns |████████████████████████████████████████████████████████████████████████████████
```

---

## Standalone Phase Benchmarks (Release, ARM64 24 MHz Counter)

All individual phase benchmarks run zero-allocation hot paths under CTest/Release:

| Phase | Benchmark Binary | Metric / Operation | Throughput | p50 (ns) | p99 (ns) | p99.9 (ns) | p99.99 (ns) | max (ns) |
| :---: | :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| **01** | `bench_telemetry` | `ZeroCopySPSC` 2-Thread (64B slot) | **53.54 M msgs/s** | 7,375* | 44,735* | 51,295* | 52,607* | 52,667* |
| **01** | `bench_telemetry` | `ZeroCopySPSC` Single-Thread Push+Pop | — | 0 | 42 | 42 | 792 | 5,292 |
| **01** | `bench_telemetry` | `AsyncLogger::try_logf` | — | 42 | 208 | 792 | 1,917 | 5,250 |
| **02** | `bench_matching_engine` | `MatchingEngine` Add + Match | **21.37 M orders/s** | 83 | 125 | 542 | 1,583 | 19,750 |
| **03** | `bench_feed_book` | Decode + Arbitrate + `MboOrderBook` | **15.43 M msgs/s** | 42 | 83 | 167 | 1,083 | 30,625 |
| **04** | `bench_strategy` | `MicropriceImbalanceStrategy::evaluate` | **22.18 M evals/s** | 42 | 42 | 42 | 1,000 | 11,000 |
| **05** | `bench_risk_engine` | `RiskEngine::evaluate` | **18.27 M checks/s** | 42 | 83 | 83 | 1,167 | 18,000 |
| **06** | `bench_oms` | Encode + Submit + Fill + Reconcile | **10.00 M orders/s** | 83 | 125 | 625 | 1,625 | 23,417 |
| **07** | `hft_trader --demo --pin` | Full Tick-to-Trade (UDP $\rightarrow$ Book $\rightarrow$ Strat $\rightarrow$ Risk $\rightarrow$ TCP TX) | 2,500 orders | **3,333** | **30,879** | **80,895** | **129,625** | **129,625** |

*\*Note: `ZeroCopySPSC` 2-thread benchmark measures queued burst one-way latency (`20M` messages saturating the ring); ARM64 `cntvct_el0` resolution is `41.67 ns` (`24 MHz`), so sub-42 ns operations quantize to `0` or `42 ns`.*

---

## Detailed Engineering Improvements Implemented

### 1. C++20/C++23 Fixed-Point & Compile-Time Hot-Path Invariants
- Fixed-point `Price` (`10,000` scale = `0.0001` ticks) and `Qty` structs in [`common/types.hpp`](common/include/hft/common/types.hpp) use C++20-conformant defaulted comparison operators taking `const&` (`operator==`, `operator<=>`), verified `trivially_copyable`, `8B`-aligned PODs.
- Added C++23 `[[assume(expr)]]` hot-path hints via `HFT_ASSUME` / `HFT_INVARIANT` and `std::unreachable()` (`HFT_UNREACHABLE`) in [`common/platform.hpp`](common/include/hft/common/platform.hpp): zero runtime overhead under `NDEBUG` while aborting cleanly with exact file/line diagnostics in Debug/RelWithDebInfo builds.

### 2. Lock-Free `ZeroCopySPSC` Ring Buffer & Cache-Line Separation
- Replaced generic queue usage across [`AsyncLogger`](01-telemetry-core/include/hft/telemetry/async_logger.hpp) and [`TickToTradeNode`](07-integrated-app/include/hft/app/tick_to_trade_node.hpp) with [`ZeroCopySPSC`](01-telemetry-core/include/hft/telemetry/zero_copy_spsc.hpp):
  - In-place slot reservation (`get_write_slot` / `commit_write`, `peek_read_slot` / `commit_read`) eliminates extra stack copies.
  - Producer/consumer atomic indices (`write_idx_`, `read_idx_`) and cached peer indices (`cached_read_idx_`, `cached_write_idx_`) are padded to architecture cache-line width (`kCacheLineSize = 128` on ARM64 / `64` on x86_64) to prevent false sharing.
  - Enforces power-of-2 capacity, nothrow move/default constructibility, and lock-free `std::atomic<std::size_t>` at compile time.

### 3. Cache-Aligned Order Structs, `OrderPool`, & 8-Slot SWAR SwissTable (`FlatIndexMap`)
- Ordered fields across [`RestingOrder`](02-sim-exchange/include/hft/exchange/matching_engine.hpp) (`64B`), [`MboOrder`](03-market-feed-book/include/hft/feed/order_book.hpp) (`64B`), [`IngressMdEvent`](07-integrated-app/include/hft/app/tick_to_trade_node.hpp) (`128B`), and [`Discrepancy`](06-oms-gateway/include/hft/oms/drop_copy_reconciler.hpp) (`32B`) with `static_assert` size/alignment verification to fit strictly within cache lines and avoid mid-struct padding bloat.
- Replaced linear-probing hash lookups in [`common/order_pool.hpp`](common/include/hft/common/order_pool.hpp) with an **8-slot SWAR SwissTable (`FlatIndexMap`)** using SplitMix64 hashes, 7-bit `h2` control fingerprints, and **triangular group probing** to eliminate primary clustering on sequential order IDs, paired with an intrusive union free-list `OrderPool<T>`.

### 4. End-to-End Spike Elimination (`241 µs` $\rightarrow$ `~19–30 µs` earlier, then `20.6 µs` $\rightarrow$ `3.33 µs` `p50` in Demo)
- **Zero dynamic allocation & page pre-faulting**: Pre-faulted [`HdrHistogram`](01-telemetry-core/src/hdr_histogram.cpp) count arrays (`512`-stride touch at construction) and pre-allocated `IngressMdEvent` ring buffers (`ZeroCopySPSC<IngressMdEvent, 4096>`).
- **Direct non-blocking socket reads (`timeout_ms == 0`)**: Bypassed redundant `::poll(..., 0)` syscalls before `::recv()` in [`TcpClient::poll_io_raw`](06-oms-gateway/src/tcp_client.cpp) (when TX queue is empty) and [`UdpFeedListener::poll_once`](03-market-feed-book/src/udp_feed_listener.cpp).
- **Ingress & Hot Loop Redesign in [`TickToTradeNode`](07-integrated-app/src/tick_to_trade_node.cpp)**:
  - `feed_loop()` spins `step_feed(0)` 128 times with `cpu_relax()` before backing off to `step_feed(1)` (`1 ms` `::poll`).
  - `hot_loop()` drains `md_ring_` continuously and defers `oms_.poll_once(0, &cb)` to idle periods (`2048` idle spins or every `16` consecutive `md_batches`), keeping back-to-back market-data bursts free of kernel `::recv()` interruptions.
  - Dropped integrated demo median `p50` from **`20,671 ns` $\rightarrow$ `3,333 ns` (~6.2× faster)** and `--pin` `p99.9` from **`185–200 µs` $\rightarrow$ `35–80 µs`**.

### 5. Hot/Cold Core Pinning & Apple Silicon QoS Tuning
- Added [`CoreTopology`](common/include/hft/common/thread_utils.hpp) and `pin_thread`:
  - **Linux**: CPU affinity (`pthread_setaffinity_np`) + `SCHED_FIFO` (priority 50) for `kHotRealtime` and `SCHED_BATCH` for `kColdBackground`.
  - **macOS Apple Silicon**: `THREAD_AFFINITY_POLICY` is unsupported (`KERN_NOT_SUPPORTED`) on ARM64, so `pin_thread` routes threads via QoS tiers: `kHotRealtime` $\rightarrow$ `QOS_CLASS_USER_INTERACTIVE` (P-cores), `kHotInteractive` (`maker`) $\rightarrow$ `QOS_CLASS_USER_INITIATED` (preventing load-generator contention on P-cores), `kColdBackground` (`AsyncLogger`) $\rightarrow$ `QOS_CLASS_UTILITY` (E-cores).
  - Removed fixed `50 µs` `THREAD_TIME_CONSTRAINT_POLICY` throttling from unbounded busy-spin hot loops (`0, 0`), eliminating XNU RT-budget demotions while retaining P-core vs E-core isolation.

### 6. Risk Engine Hardening & HdrHistogram Percentile Clamping
- Upgraded [`RiskEngine`](05-risk-engine/include/hft/risk/risk_engine.hpp) to deterministic sequential checks with cache-aligned per-strategy `StrategyLimiterSlot` token buckets (`DeterministicTokenBucket`, exact integer nanosecond scaling), stale-feed / price-collar protection, and real-time mark-to-market daily drawdown circuit breakers.
- Fixed [`HdrHistogram::value_at_percentile`](01-telemetry-core/src/hdr_histogram.cpp#L155-L159) by clamping equivalent bucket bounds to `[min_value_, max_value_]`, preventing quantized logarithmic bucket ceilings from exceeding recorded `max()` (`p99.99 <= max` guaranteed).

---

## Build & Verification

```bash
# Release build
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j

# Run all 14 unit + end-to-end tests
ctest --test-dir build-release --output-on-failure

# Run ASan + UBSan verification build
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DHFT_ENABLE_SANITIZERS=ON
cmake --build build-asan -j
ctest --test-dir build-asan --output-on-failure

# Run integrated tick-to-trade demo
./build-release/07-integrated-app/hft_trader --demo --cycles 250 --pin
```

### Verification Status
- **Release CTest**: `14/14` tests passed (`100%`).
- **ASan + UBSan CTest**: `10/10` unit tests + `4/4` E2E socket tests passed (`100%`).
