# Phase 06: OMS, Wire Gateway & Drop-Copy Reconciler (`06-oms-gateway`)

Order lifecycle state machine, real-time open-exposure tracker, binary TCP wire gateway with fixed pre-allocated IO buffers, and independent drop-copy reconciler.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`OrderStateMachine`** | [`order_state_machine.hpp`](include/hft/oms/order_state_machine.hpp) / [`order_state_machine.cpp`](src/order_state_machine.cpp) | Explicit lifecycle (`PendingNew` $\rightarrow$ `Open`/`PartialFill` $\rightarrow$ `Filled`/`Canceled`/`Rejected`), `OrderPool` + SWAR `FlatIndexMap`, out-of-order fill handling, and live `OpenExposure` tracking. |
| **`DropCopyReconciler`** | [`drop_copy_reconciler.hpp`](include/hft/oms/drop_copy_reconciler.hpp) / [`drop_copy_reconciler.cpp`](src/drop_copy_reconciler.cpp) | Cross-checks primary execution reports against the independent drop-copy TCP feed, detecting `FieldMismatch`, `MissingDropCopy`, `MissingPrimary`, and duplicates. |
| **`WireEncoder`** | [`wire_encoder.hpp`](include/hft/oms/wire_encoder.hpp) | Encodes packed binary `ClientOrderMsg` frames (`New`, `Cancel`, `Replace`) for `MatchingEngine` / `SimExchange`. |
| **`TcpClient`** | [`tcp_client.hpp`](include/hft/oms/tcp_client.hpp) / [`tcp_client.cpp`](src/tcp_client.cpp) | Non-blocking TCP client (`O_NONBLOCK`, `TCP_NODELAY`, `SO_NOSIGPIPE`/`MSG_NOSIGNAL`) with fixed pre-allocated `std::array` RX (`64 KiB`) / TX (`256 KiB`) buffers and zero-poll `::recv()` on `timeout_ms == 0`. |
| **`OmsGateway`** | [`oms_gateway.hpp`](include/hft/oms/oms_gateway.hpp) / [`oms_gateway.cpp`](src/oms_gateway.cpp) | Coordinates Order + Drop-Copy TCP sessions, caches `TscClock*`, accepts caller-provided `client_ts_ns`, and lazily queries `now_ns()` in `poll_once()`. |

---

## Key Optimizations & Improvements

1. **Direct Non-Blocking `::recv()` & Fixed Pre-Allocated IO Buffers (`TcpClient`)**: Skips `::poll()` on `timeout_ms == 0` when TX is empty, and replaces dynamic `std::vector` resizing/insertion with fixed `std::array` buffers inside `std::unique_ptr<Buffers>` allocated once in `TcpClient::TcpClient()`.
2. **Cached `TscClock*`, Timestamp Reuse & Lazy `poll_once()` Clock**: `OmsGateway::submit_order()` accepts an optional `client_ts_ns` (reusing `rx_ns` from `TickToTradeNode`), and `poll_once()` defers `clock_->now_ns()` until a frame arrives or timeout auditing runs.
3. **Member Initializer Lists & Cleanup**: `OrderStateMachine` initializes `exposure_{.symbol_id = symbol_id}` in its initializer list; removed unused `to_string(DiscrepancyType)`, `is_drop_copy_connected`, `tx_pending_bytes`, `reconnect_count_`, `orders_submitted_`, `reports_applied_`, and `unknown_reports_`.
4. **Unthrottled Benchmarks**: `bench_oms` uses `pin_thread(..., kHotRealtime, 0, 0)`.

---

## Benchmarks & Tests

Measured in Release build (`bench_oms`, `n = 1,000,000`):

```text
[OMS Encode+Submit+Fill+Reconcile Throughput] 11.70 M orders/sec (0.085 s)
[OMS Full Lifecycle+Reconcile] n=1000000 | min=0 ns | mean=67.19 ns | p50=83 | p90=83 | p99=125 | p99.9=208 | p99.99=1500 | p99.999=16671 | max=47667 ns
```

*(Up from `10.00 M/s` and `78.28 ns` mean.)*

### Run Standalone
```bash
ctest --test-dir build-release -R "test_oms_unit|test_oms_e2e" --output-on-failure
./build-release/06-oms-gateway/bench_oms
```
