# Phase 03: Feed Arbitrator & L2/MBO Order Book (`03-market-feed-book`)

Redundant A/B UDP feed listener, sequence-number arbitrator, zero-copy binary parser, PCAP replay reader, and pre-allocated flat-array MBO/L2 order book computing BBO, microprice, and cumulative OFI.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`UdpFeedListener`** | [`udp_feed_listener.hpp`](include/hft/feed/udp_feed_listener.hpp) / [`udp_feed_listener.cpp`](src/udp_feed_listener.cpp) | Binds dual non-blocking UDP sockets (Feed A & Feed B, unicast/multicast), drains batches, arbitrates, and invokes `PacketSink`. |
| **`FeedArbitrator`** | [`feed_arbitrator.hpp`](include/hft/feed/feed_arbitrator.hpp) / [`feed_arbitrator.cpp`](src/feed_arbitrator.cpp) | `256`-entry bitset sliding window (`4 x uint64_t`) tracking first-arrival wins (`a_wins`/`b_wins`), duplicates, sequence gaps, and late recoveries. |
| **`ZeroCopyDecoder`** | [`zero_copy_decoder.hpp`](include/hft/feed/zero_copy_decoder.hpp) | Validates magic bytes, `MdMsgType`, `Side`, and `SymbolId` directly from byte spans with zero intermediate allocation. |
| **`MboOrderBook`** | [`order_book.hpp`](include/hft/feed/order_book.hpp) / [`order_book.cpp`](src/order_book.cpp) | `64B`-aligned `MboOrder` pool + SWAR `FlatIndexMap` + `PriceMap` (`kMaxBookLevels = 4096`), maintaining FIFO price levels, BBO, `micro_price()`, `book_imbalance()`, `ofi()`, and `BookSnapshot<Depth>`. |
| **`PcapReplay`** | [`pcap_replay.hpp`](include/hft/feed/pcap_replay.hpp) / [`pcap_replay.cpp`](src/pcap_replay.cpp) | Deterministic offline `.pcap` UDP payload replay for regression testing and latency profiling. |

---

## Key Optimizations & Improvements

1. **Direct Non-Blocking UDP Drain on `timeout_ms == 0`**:
   - Optimized `UdpFeedListener::poll_once(0, sink)` to call `drain_socket(sock_a_)` and `drain_socket(sock_b_)` directly with `O_NONBLOCK` `::recv()`—eliminating a redundant `::poll(pfds, 2, 0)` kernel syscall on every hot spin iteration.
2. **Cache-Aligned MBO Book Structures & SWAR Lookup**:
   - `MboOrder` (`64B`), `BookPriceLevel` (`16B`), `OrderPool`, and 8-slot SWAR `FlatIndexMap` keep order add/modify/delete/execute strictly cache-local and allocation-free.
3. **Branch-Hinted Zero-Copy Validation**:
   - `ZeroCopyDecoder::validate` and `decode_batch` inline via `HFT_FORCEINLINE` with `[[unlikely]]` error branches and `std::memcpy` aliasing-safe struct loads (compiled to single register/vector moves).
4. **Integrated BBO & Order Flow Imbalance (OFI)**:
   - Tracks `cumulative_ofi_` and `last_ofi_delta_` incrementally inside `apply()` so downstream `BookSnapshot<5>` carries ready-to-consume microprice and OFI features without re-scanning book depth.

---

## Benchmarks & Tests

Measured in Release build (`bench_feed_book`):

```text
[Feed Decode+Arbitrate+BookUpdate Throughput] 15.43 M msgs/sec (0.065 s)
[Feed Decode+Arbitrate+MboBook] n=1000000 | min=0 ns | mean=41.85 ns | p50=42 | p90=42 | p99=83 | p99.9=167 | p99.99=1083 | p99.999=6003 | max=30625 ns
```

### Run Standalone
```bash
ctest --test-dir build-release -R "test_arbitrator_and_decoder|test_order_book|test_feed_e2e" --output-on-failure
./build-release/03-market-feed-book/bench_feed_book
```
