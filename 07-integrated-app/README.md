# Phase 07: End-to-End Integrated Tick-to-Trade Engine (`07-integrated-app`)

Final tick-to-trade binary (`hft_trader`) wiring all modules (`01`–`06`) with both `--dual-thread` (ingress `feed_thread_` $\rightarrow$ `ZeroCopySPSC<IngressMdEvent, 4096>` $\rightarrow$ `hot_thread_`) and zero-hop `--single-thread` modes, plus cold background logging (`AsyncLogger`).

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`AppConfig`** | [`engine_config.hpp`](include/hft/app/engine_config.hpp) | Combines feed, book, strategy, risk, OMS, `CoreTopology`, starting equity, `pin_threads`, and `single_thread`. |
| **`IngressMdEvent`** | [`tick_to_trade_node.hpp`](include/hft/app/tick_to_trade_node.hpp) | `128B` (`alignas(64)`) trivially-copyable event carrying `MdMessage`, `rx_cycles`, and `feed_src` across `ZeroCopySPSC<IngressMdEvent, 4096>` in `--dual-thread` mode. |
| **`TickToTradeNode`** | [`tick_to_trade_node.hpp`](include/hft/app/tick_to_trade_node.hpp) / [`tick_to_trade_node.cpp`](src/tick_to_trade_node.cpp) | Caches `TscClock*`, runs `feed_loop()`/`hot_loop()` or `single_thread_loop()`, calls `apply_validated()` + `last_top_changed()`, reuses `rx_ns` in `oms_.submit_order()`, emits binary `try_log_event()` logs, and records `HdrHistogram` latencies. |
| **`hft_trader`** | [`hft_trader_main.cpp`](app/hft_trader_main.cpp) | Supports embedded `--demo` mode (configurable `--cycles`, `--sleep-us`, `--pin`/`--no-pin`, `--single-thread`/`--dual-thread`) and live external exchange connection mode. |

---

## Optimization Evolution

| Stage | Sample `n` | Mode | p50 (ns) | mean (ns) | p99 (ns) | p99.9 (ns) | p99.99 (ns) | max (ns) | Key Change |
| :--- | ---: | :--- | ---: | ---: | ---: | ---: | ---: | ---: | :--- |
| Baseline polling | 2,500 | `--pin --dual` | 20,671 | 22,173.70 | 58,591 | 68,927 | 70,399 | 70,375 | `poll(1)` + per-spin `oms_.poll_once` + `50 µs` Mach RT |
| Zero-poll recv | 2,500 | `--pin --dual` | 3,459 | 4,938.71 | 42,879 | 185,087 | 185,599 | 185,500 | Direct `::recv()` on `timeout_ms == 0`, RT disabled |
| OMS batch + QoS | 2,500 | `--pin --dual` | 3,333 | 4,472.69 | 30,879 | 80,895 | 129,625 | 129,625 | Deferred OMS poll, `USER_INITIATED` maker, clamped `HdrHistogram` |
| Realistic `n` (optimized) | 70,628 | `--no-pin --dual` | 2,625 | 4,054.25 | 27,807 | 62,015 | 162,815 | 587,458 | All Phase 01–06 opts + top-5 dirty gating (no phantom IOCs) |
| Realistic `n` (optimized) | 65,157 | `--pin --dual` | 2,625 | 4,012.30 | 28,719 | 64,191 | 115,391 | 172,292 | Pinned dual-thread via `ZeroCopySPSC` |
| **Realistic `n` (single-thread)** | **58,627** | **`--pin --single`** | **2,333** | **2,917.59** | **13,295** | **32,639** | **70,847** | **494,167** | **Eliminated cross-core `ZeroCopySPSC` hop on shared P-cores** |

---

## Realistic Demo Summary (`--demo --cycles 20000 --sleep-us 100 --pin --single-thread`)

```text
=== HFT Integrated Demo Summary ===
Cores (pin=on mode=single): feed=0 hot=1 exch=2 maker=3 cold_logger=4
MD accepted=179105 dupes=179105 | Book updates=179105 | Signals=58627 | Orders sent=58627
Risk approved=58627 rejected=0 | Net pos=880 daily_pnl=-2964.80
OMS matched=117254 discrepancies=0
[Tick-To-Trade] n=58627 | min=1542 ns | mean=2917.59 ns | p50=2333 | p90=4001 | p99=13295 | p99.9=32639 | p99.99=70847 | p99.999=494167 | max=494167 ns
```

---

## CLI Usage

```bash
# Built-in high-sample demo (single-thread vs dual-thread)
./build-release/07-integrated-app/hft_trader --demo --cycles 20000 --sleep-us 100 --pin --single-thread
./build-release/07-integrated-app/hft_trader --demo --cycles 20000 --sleep-us 100 --pin --dual-thread
./build-release/07-integrated-app/hft_trader --demo --cycles 20000 --sleep-us 100 --no-pin --dual-thread

# Override thread/core assignments
./build-release/07-integrated-app/hft_trader --demo --cycles 2000 --pin --feed-core 0 --hot-core 1 --logger-core 4

# Connect to standalone SimExchange (Phase 02)
./build-release/02-sim-exchange/sim_exchange --order-port 9001 --dc-port 9002 --feed-a-port 10001 --feed-b-port 10002
./build-release/07-integrated-app/hft_trader --host 127.0.0.1 --order-port 9001 --dc-port 9002 \
  --feed-a-ip 127.0.0.1 --feed-a-port 10001 --feed-b-ip 127.0.0.1 --feed-b-port 10002 \
  --duration-ms 5000 --pin --single-thread

# End-to-end integration test
ctest --test-dir build-release -R test_integrated_e2e --output-on-failure
```
