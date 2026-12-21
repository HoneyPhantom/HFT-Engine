# Phase 06: OMS, Wire Gateway & Drop-Copy Reconciler (`06-oms-gateway`)

Order lifecycle state machine, real-time open-exposure tracker, binary TCP wire gateway, and independent drop-copy reconciler.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`OrderStateMachine`** | [`order_state_machine.hpp`](include/hft/oms/order_state_machine.hpp) / [`order_state_machine.cpp`](src/order_state_machine.cpp) | Explicit lifecycle (`PendingNew` $\rightarrow$ `Open`/`PartialFill` $\rightarrow$ `Filled`/`Canceled`/`Rejected`), pre-allocated `OrderPool` + SWAR `FlatIndexMap`, out-of-order fill handling, and live `OpenExposure` tracking. |
| **`DropCopyReconciler`** | [`drop_copy_reconciler.hpp`](include/hft/oms/drop_copy_reconciler.hpp) / [`drop_copy_reconciler.cpp`](src/drop_copy_reconciler.cpp) | Cross-checks primary execution reports against the independent drop-copy TCP feed, detecting `FieldMismatch`, `MissingDropCopy`, `MissingPrimary`, and duplicate reports. |
| **`WireEncoder`** | [`wire_encoder.hpp`](include/hft/oms/wire_encoder.hpp) | Encodes packed binary `ClientOrderMsg` frames (`New`, `Cancel`, `Replace`) for `MatchingEngine` / `SimExchange`. |
| **`TcpClient`** | [`tcp_client.hpp`](include/hft/oms/tcp_client.hpp) / [`tcp_client.cpp`](src/tcp_client.cpp) | Non-blocking TCP client (`O_NONBLOCK`, `TCP_NODELAY`, `SO_NOSIGPIPE`/`MSG_NOSIGNAL`) with immediate direct send path and buffered partial-write drain (`flush_tx()`). |
| **`OmsGateway`** | [`oms_gateway.hpp`](include/hft/oms/oms_gateway.hpp) / [`oms_gateway.cpp`](src/oms_gateway.cpp) | Coordinates Order + Drop-Copy TCP sessions, order ID assignment, reconnects, and `OmsCallbacks` dispatch. |

---

## Key Optimizations & Improvements

1. **Direct Non-Blocking `::recv()` Fast Path in `TcpClient::poll_io_raw`**:
   - When `timeout_ms == 0` and TX buffer is empty (`tx_offset_ == tx_buf_.size()`), skips `::poll()` completely and issues non-blocking `::recv()` directly—eliminating unnecessary kernel poll overhead on hot-loop ticks.
2. **Packed `Discrepancy` & SWAR Order Indexing**:
   - `Discrepancy` is `32B`-aligned; `OrderStateMachine` and `DropCopyReconciler` share `OrderPool` + 8-slot SWAR `FlatIndexMap` (`SplitMix64` hashing, triangular group probing).
3. **Real-Time Open Exposure Feedback**:
   - `OrderStateMachine::exposure()` maintains `open_buy_qty` and `open_sell_qty` synchronously across submits and execution reports so `RiskEngine::evaluate` accounts for all working in-flight exposure.

---

## Benchmarks & Tests

Measured in Release build (`bench_oms`):

```text
[OMS Encode+Submit+Fill+Reconcile Throughput] 10.00 M orders/sec (0.100 s)
[OMS Full Lifecycle+Reconcile] n=1000000 | min=0 ns | mean=78.28 ns | p50=83 | p90=125 | p99=125 | p99.9=625 | p99.99=1625 | p99.999=7459 | max=23417 ns
```

### Run Standalone
```bash
ctest --test-dir build-release -R "test_oms_unit|test_oms_e2e" --output-on-failure
./build-release/06-oms-gateway/bench_oms
```
