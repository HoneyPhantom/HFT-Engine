# Phase 03: Feed Arbitrator & L2/MBO Order Book (`03-market-feed-book`)

Redundant A/B UDP feed listener, sequence-number arbitrator, zero-copy binary parser, PCAP replay reader, and pre-allocated flat-array MBO/L2 order book computing BBO, microprice, and cumulative OFI.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`UdpFeedListener`** | [`udp_feed_listener.hpp`](include/hft/feed/udp_feed_listener.hpp) / [`udp_feed_listener.cpp`](src/udp_feed_listener.cpp) | Binds dual non-blocking UDP sockets (Feed A & Feed B, unicast/multicast), drains batches directly on `timeout_ms == 0`, arbitrates, and invokes `PacketSink`. |
| **`FeedArbitrator`** | [`feed_arbitrator.hpp`](include/hft/feed/feed_arbitrator.hpp) / [`feed_arbitrator.cpp`](src/feed_arbitrator.cpp) | `256`-entry bitset sliding window tracking first-arrival wins (`a_wins`/`b_wins`), duplicates, sequence gaps, and late recoveries; initialized directly via member initializer list. |
| **`ZeroCopyDecoder`** | [`zero_copy_decoder.hpp`](include/hft/feed/zero_copy_decoder.hpp) | Validates magic bytes, `MdMsgType`, `Side`, and `SymbolId` directly from byte spans with zero intermediate allocation. |
| **`MboOrderBook`** | [`order_book.hpp`](include/hft/feed/order_book.hpp) / [`order_book.cpp`](src/order_book.cpp) | `64B` `MboOrder` pool + SWAR `FlatIndexMap` + `Pricemap` (`kMaxBookLevels = 4096`), `apply_validated()`, `last_top_changed()`, reciprocal tick division, BBO, microprice, OFI, and `BookSnapshot<Depth>`. |
| **`PcapReplay`** | [`pcap_replay.hpp`](include/hft/feed/pcap_replay.hpp) / [`pcap_replay.cpp`](src/pcap_replay.cpp) | Deterministic offline `.pcap` UDP payload replay for regression testing and latency profiling. |

---

## Key Optimizations & Improvements

1. **Direct Non-Blocking UDP Drain (`timeout_ms == 0`)**: Bypasses redundant `::poll(pfds, 2, 0)` syscalls on hot spins.
2. **Precomputed Reciprocal Tick Division (`price_to_level`)**: Replaces runtime `% tick_size` and `/ tick_size` with a 64-bit unsigned reciprocal multiply-shift + exact remainder check (with safe fallback for `tick >= 2^26`).
3. **`apply_validated()` & Top-5 Dirty Tracking (`last_top_changed()`)**: Skips redundant `msg.magic` validation after `ZeroCopyDecoder::validate` and flags non-top-5 updates (`kHeartbeat`, `kTrade`, deep levels) so downstream stages skip rebuilding `BookSnapshot<5>` (cutting ~50% phantom IOC orders in the integrated demo).
4. **Dead-Code & Counter Cleanup**: Removed unused `bad_packets_` and `ring_dropped_` write-only counters/getters from `UdpFeedListener`; `FeedArbitrator` initializes directly via member initializer list; `bench_feed_book` runs unthrottled via `pin_thread(..., kHotRealtime, 0, 0)`.

---

## Benchmarks & Tests

Measured in Release build (`bench_feed_book`, `n = 1,000,000`):

```text
[Feed Decode+Arbitrate+BookUpdate Throughput] 15.63 M msgs/sec (0.064 s)
[Feed Decode+Arbitrate+MboBook] n=1000000 | min=0 ns | mean=41.41 ns | p50=42 | p90=42 | p99=83 | p99.9=125 | p99.99=417 | p99.999=10919 | max=59167 ns
```

### Run Standalone
```bash
ctest --test-dir build-release -R "test_arbitrator_and_decoder|test_order_book|test_feed_e2e" --output-on-failure
./build-release/03-market-feed-book/bench_feed_book
```
