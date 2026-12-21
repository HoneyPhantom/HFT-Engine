# Phase 07: End-to-End Integrated Tick-to-Trade Engine (`07-integrated-app`)

Final tick-to-trade binary (`hft_trader`) wiring all modules (`01`–`06`) across dedicated ingress (`feed_thread_`), hot strategy/risk/OMS execution (`hot_thread_`), and cold background logging (`AsyncLogger`) cores.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`AppConfig`** | [`engine_config.hpp`](include/hft/app/engine_config.hpp) | Combines feed, book, strategy, risk, OMS, `CoreTopology`, starting equity, and `pin_threads`. |
| **`IngressMdEvent`** | [`tick_to_trade_node.hpp`](include/hft/app/tick_to_trade_node.hpp) | `128B` (`alignas(64)`) trivially-copyable event carrying `MdMessage`, `rx_cycles`, and `feed_src` across `ZeroCopySPSC<IngressMdEvent, 4096>`. |
| **`TickToTradeNode`** | [`tick_to_trade_node.hpp`](include/hft/app/tick_to_trade_node.hpp) / [`tick_to_trade_node.cpp`](src/tick_to_trade_node.cpp) | Runs `feed_loop()` (UDP A/B $\rightarrow$ `ZeroCopySPSC`), `hot_loop()` (`MboOrderBook` $\rightarrow$ `MicropriceImbalanceStrategy` $\rightarrow$ `RiskEngine` $\rightarrow$ `OmsGateway`), and records tick-to-trade `HdrHistogram` latencies. |
| **`hft_trader`** | [`hft_trader_main.cpp`](app/hft_trader_main.cpp) | Supports embedded full-pipeline `--demo` mode (spawning `SimExchange` + maker + `TickToTradeNode`) and live external exchange connection mode. |

---

## Optimization Evolution & Latency Gains

| Stage | `--no-pin` p50 | `--pin` p50 | `--pin` mean | `--pin` p99 | `--pin` p99.9 | `--pin` max | Notes |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | :--- |
| Baseline polling (`poll(1)` + per-spin `oms_.poll_once` + 50µs Mach RT) | 20,303 ns | 20,671 ns | 22,173.70 ns | 58,591 ns | 68,927 ns | 70,375 ns | RT capped tail to 70µs, `poll()` inflated p50 to ~20µs |
| Eliminated `poll()` syscalls on `timeout_ms == 0` & disabled RT spin throttling | 3,501 ns | 3,459 ns | 4,938.71 ns | 42,879 ns | 185,087 ns | 185,500 ns | Median 6× faster; frequent `oms_.poll_once` & equal P-core QoS raised tails |
| **Batched OMS idle polling + QoS tiering (`USER_INITIATED` maker) + clamped `HdrHistogram`** | **3,459 ns** | **3,333 ns** | **4,472.69 ns** | **30,879 ns** | **80,895 ns** | **129,625 ns** | `p99.9` down to 35.9–80.9 µs; `p99.99 <= max` verified |

*(Note: Individual `--pin` runs on macOS saw `p99.9` as low as `35,903 ns` and `max = 42,208 ns` cleanly without background preemption.)*

---

## Demo Summary & Histogram (`--demo --cycles 250 --pin`)

```text
=== HFT Integrated Demo Summary ===
Cores (pin=on): feed=0 hot=1 exch=2 maker=3 cold_logger=4
MD accepted=3750 dupes=3750 | Book updates=3750 | Signals=2500 | Orders sent=2500
Risk approved=2500 rejected=0 | Net pos=0 daily_pnl=-125.00
OMS matched=5000 discrepancies=0
[Tick-To-Trade] n=2500 | min=1500 ns | mean=4472.69 ns | p50=3333 | p90=6167 | p99=30879 | p99.9=80895 | p99.99=129625 | p99.999=129625 | max=129625 ns
```

---

## CLI Usage

```bash
# Built-in full-pipeline demo (pinned vs unpinned)
./build-release/07-integrated-app/hft_trader --demo --cycles 250 --pin
./build-release/07-integrated-app/hft_trader --demo --cycles 250 --no-pin

# Override thread/core assignments
./build-release/07-integrated-app/hft_trader --demo --cycles 250 --pin --feed-core 0 --hot-core 1 --logger-core 4

# Connect to standalone SimExchange (Phase 02)
./build-release/02-sim-exchange/sim_exchange --order-port 9001 --dc-port 9002 --feed-a-port 10001 --feed-b-port 10002
./build-release/07-integrated-app/hft_trader --host 127.0.0.1 --order-port 9001 --dc-port 9002 \
  --feed-a-ip 127.0.0.1 --feed-a-port 10001 --feed-b-ip 127.0.0.1 --feed-b-port 10002 --duration-ms 5000 --pin

# End-to-end integration test
ctest --test-dir build-release -R test_integrated_e2e --output-on-failure
```
