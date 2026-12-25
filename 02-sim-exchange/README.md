# Phase 02: Simulated Exchange & Matching Engine (`02-sim-exchange`)

Deterministic price-time FIFO matching engine with A/B redundant UDP multicast market data publishing, binary TCP order entry, and an independent TCP drop-copy feed.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`MatchingEngine`** | [`matching_engine.hpp`](include/hft/exchange/matching_engine.hpp) / [`matching_engine.cpp`](src/matching_engine.cpp) | Price-time priority matching (`kMaxPriceLevels = 4096`), fills, partial fills, cancels, replaces, IOC/DAY handling, and MD/Exec event emission. |
| **`OrderPool` & `FlatIndexMap`** | [`order_pool.hpp`](include/hft/exchange/order_pool.hpp) / [`common/order_pool.hpp`](../common/include/hft/common/order_pool.hpp) | Pre-allocated free-list pool of `64B` `RestingOrder` objects indexed by an 8-slot SWAR SwissTable (`FlatIndexMap`). |
| **`Pricemap`** | [`pricemap.hpp`](include/hft/exchange/pricemap.hpp) / [`common/pricemap.hpp`](../common/include/hft/common/pricemap.hpp) | O(1) flat price-tick-to-level array with bitset-backed BBO discovery. |
| **`UdpMulticastPublisher`** | [`udp_multicast_pub.hpp`](include/hft/exchange/udp_multicast_pub.hpp) / [`udp_multicast_pub.cpp`](src/udp_multicast_pub.cpp) | Publishes identical `MdMessage` frames onto independent Feed A and Feed B UDP channels. |
| **`BinaryTcpServer`** | [`tcp_server.hpp`](include/hft/exchange/tcp_server.hpp) / [`tcp_server.cpp`](src/tcp_server.cpp) | Non-blocking binary TCP server with reusable `pfds_` buffer and `poll_output_only()` fast path for output-only drop-copy clients. |
| **`SimExchange` & `sim_exchange`** | [`sim_exchange.hpp`](include/hft/exchange/sim_exchange.hpp) / [`sim_exchange_main.cpp`](app/sim_exchange_main.cpp) | Event loop wiring TCP gateways, `MatchingEngine`, and A/B UDP feed publisher; supports core pinning via `SimExchangeConfig::pin_worker`. |
| **`load_client.py`** | [`scripts/load_client.py`](scripts/load_client.py) | Synthetic Python load generator for validating fills, partial fills, cancels, rejects, and drop-copy parity. |

---

## Key Optimizations & Improvements

1. **Minimal-Padding Cache-Aligned Structs**: `RestingOrder` (`64B`), `PriceLevel` (`16B`), and packed `ClientOrderKey` (`12B`).
2. **8-Slot SWAR SwissTable (`FlatIndexMap`)**: Triangular group probing with SplitMix64 hashing eliminates primary clustering on sequential order IDs.
3. **Reusable `pfds_` & `poll_output_only()`**: Eliminated per-call `std::vector<pollfd>` heap allocations in `BinaryTcpServer::poll_io()` and bypassed unnecessary `::poll()` syscalls on `drop_copy_server_` in `SimExchange::poll_once()`.
4. **Dead-Code & Counter Cleanup**: Removed unused `exec_count`, `md_seq`, `client_count`, `messages_processed_`, and `sent_a`/`sent_b`/`errors_a`/`errors_b` write-only counters from hot paths.
5. **Unthrottled Pinning**: Both `SimExchange::start()` and `bench_matching_engine` use `pin_thread(..., kHotRealtime, 0, 0)` without Mach `50 µs` RT throttling.

---

## Benchmarks & Tests

Measured in Release build (`bench_matching_engine`, `n = 1,000,000`):

```text
[MatchingEngine Add+Match Throughput] 25.73 M orders/sec (0.078 s)
[MatchingEngine Add+Match Pair] n=1000000 | min=0 ns | mean=59.82 ns | p50=42 | p90=83 | p99=83 | p99.9=125 | p99.99=708 | p99.999=17967 | max=48750 ns
```

### Run Standalone
```bash
ctest --test-dir build-release -R "test_matching_engine|test_exchange_e2e" --output-on-failure
./build-release/02-sim-exchange/bench_matching_engine
./build-release/02-sim-exchange/sim_exchange --order-port 9001 --dc-port 9002 --feed-a-port 10001 --feed-b-port 10002
python3 02-sim-exchange/scripts/load_client.py
```
