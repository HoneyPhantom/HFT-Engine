# Phase 02: Simulated Exchange & Matching Engine (`02-sim-exchange`)

Deterministic price-time FIFO matching engine with A/B redundant UDP multicast market data publishing, binary TCP order entry, and an independent TCP drop-copy feed.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`MatchingEngine`** | [`matching_engine.hpp`](include/hft/exchange/matching_engine.hpp) / [`matching_engine.cpp`](src/matching_engine.cpp) | Price-time priority matching (`kMaxPriceLevels = 4096`), fills, partial fills, cancels, replaces, IOC/DAY handling, and MD/Exec event emission. |
| **`OrderPool` & `FlatIndexMap`** | [`order_pool.hpp`](include/hft/exchange/order_pool.hpp) / [`common/order_pool.hpp`](../common/include/hft/common/order_pool.hpp) | Pre-allocated free-list pool of `64B` `RestingOrder` objects indexed by an 8-slot SWAR SwissTable (`FlatIndexMap`). |
| **`PriceMap`** | [`pricemap.hpp`](include/hft/exchange/pricemap.hpp) / [`common/pricemap.hpp`](../common/include/hft/common/pricemap.hpp) | O(1) flat price-tick-to-level array with bitset-backed BBO discovery. |
| **`UdpMulticastPublisher`** | [`udp_multicast_pub.hpp`](include/hft/exchange/udp_multicast_pub.hpp) / [`udp_multicast_pub.cpp`](src/udp_multicast_pub.cpp) | Publishes identical `MdMessage` frames onto independent Feed A and Feed B UDP channels. |
| **`BinaryTcpServer`** | [`tcp_server.hpp`](include/hft/exchange/tcp_server.hpp) / [`tcp_server.cpp`](src/tcp_server.cpp) | Non-blocking binary TCP server driving both Order Gateway (`9001` default) and Drop-Copy (`9002` default) feeds. |
| **`SimExchange` & `sim_exchange`** | [`sim_exchange.hpp`](include/hft/exchange/sim_exchange.hpp) / [`sim_exchange_main.cpp`](app/sim_exchange_main.cpp) | Event loop wiring TCP gateways, `MatchingEngine`, and A/B UDP feed publisher; supports core pinning via `SimExchangeConfig::pin_worker`. |
| **`load_client.py`** | [`scripts/load_client.py`](scripts/load_client.py) | Synthetic Python load generator for validating fills, partial fills, cancels, rejects, and drop-copy parity. |

---

## Key Optimizations & Improvements

1. **Minimal-Padding Cache-Aligned Struct Layout**:
   - `RestingOrder` is laid out descending by member alignment (`std::int64_t` $\rightarrow$ `uint32_t` $\rightarrow$ `uint8_t`) and statically asserted `sizeof(RestingOrder) == 64 && alignof(RestingOrder) == 64`, `trivially_copyable`.
   - `PriceLevel` (`total_qty`, intrusive `head`/`tail` indices) is packed to `16B`.
   - `ClientOrderKey` (`cl_order_id` + `client_id`) is tightly packed (`12B`, `#pragma pack(push, 4)`).
2. **Eliminated Primary Clustering with 8-Slot SWAR SwissTable (`FlatIndexMap`)**:
   - Upgraded order lookup table from linear probing to an 8-slot SIMD/SWAR control-byte table (`kEmpty`, `kDeleted`, 7-bit `h2` fingerprint) using **triangular group probing** and SplitMix64 (`ClientOrderKeyHasher`) hashing—preventing lookup degradation under dense sequential client order IDs and frequent cancels/fills.
3. **Intrusive Union Free-List (`OrderPool<RestingOrder>`)**:
   - Zero heap allocations on add/cancel/fill; free slots reuse object memory in-place via `union Slot`.
4. **Thread & Core Pinning Tuning**:
   - `SimExchange::start()` pins its worker thread to `cfg_.worker_core` (`ThreadPath::kHotRealtime`) with `0, 0` Mach RT budget parameters so the exchange thread stays on P-cores without RT-budget throttling during continuous TCP/UDP load.

---

## Benchmarks & Tests

Measured in Release build (`bench_matching_engine`):

```text
[MatchingEngine Add+Match Throughput] 21.37 M orders/sec (0.094 s)
[MatchingEngine Add+Match Pair] n=1000000 | min=0 ns | mean=71.76 ns | p50=83 | p90=83 | p99=125 | p99.9=542 | p99.99=1583 | p99.999=10583 | max=19750 ns
```

### Run Standalone
```bash
# Unit & E2E tests
ctest --test-dir build-release -R "test_matching_engine|test_exchange_e2e" --output-on-failure

# Microbenchmark
./build-release/02-sim-exchange/bench_matching_engine

# Standalone exchange + synthetic Python load script
./build-release/02-sim-exchange/sim_exchange --order-port 9001 --dc-port 9002 --feed-a-port 10001 --feed-b-port 10002
python3 02-sim-exchange/scripts/load_client.py
```
