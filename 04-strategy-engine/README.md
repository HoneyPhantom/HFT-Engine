# Phase 04: Trading Strategy & Signals (`04-strategy-engine`)

Deterministic microprice and order-book imbalance alpha engine consuming `BookSnapshot<5>` POD state and emitting compact `OrderIntent` execution requests.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`StrategyConfig`** | [`microprice_strategy.hpp`](include/hft/strategy/microprice_strategy.hpp) | Configures `imbalance_threshold`, `microprice_edge_ticks`, `ofi_weight`, `tick_size_ticks`, `max_spread_ticks`, `order_qty`, `cooldown_ns`, `depth_levels`, and `OrderType`/`TimeInForce`. |
| **`MicropriceImbalanceStrategy`** | [`microprice_strategy.hpp`](include/hft/strategy/microprice_strategy.hpp) / [`microprice_strategy.cpp`](src/microprice_strategy.cpp) | Evaluates multi-level depth imbalance, microprice edge vs mid-price, and optional OFI adjustments to emit POD `OrderIntent`. |
| **`OrderIntent`** | [`common/strategy_types.hpp`](../common/include/hft/common/strategy_types.hpp) | Compact trivially-copyable struct carrying `price`, `qty`, `symbol_id`, `strategy_id`, `side`, `order_type`, `tif`, and `valid`. |

---

## Signal Logic & Optimizations

1. **Zero-Allocation Hot Evaluation (`HFT_FORCEINLINE`)**:
   - `evaluate(const BookSnapshot<5>& snap, OrderIntent& out)` operates purely on stack POD inputs with branch hints (`[[unlikely]]`) on invalid BBO, excessive spread, or cooldown skips.
2. **Multi-Level Imbalance + Microprice + OFI Combination**:
   - Aggregates top `depth_levels` bid/ask quantities directly from fixed arrays (`snap.bids[i]`, `snap.asks[i]`).
   - Triggers directional buy/sell intents when both normalized volume imbalance clears `imbalance_threshold` and microprice shifts past mid by `microprice_edge_ticks` (optionally weighted by `ofi_weight`).
3. **Cooldown & Spread Guardrails**:
   - Prevents stale or wide-spread triggering without consulting upstream components.

---

## Benchmarks & Tests

Measured in Release build (`bench_strategy`):

```text
[Strategy Evaluate Throughput] 22.18 M evals/sec (triggered=1000000, 0.090 s)
[MicropriceImbalanceStrategy::evaluate] n=2000000 | min=0 ns | mean=23.75 ns | p50=42 | p90=42 | p99=42 | p99.9=42 | p99.99=1000 | p99.999=1875 | max=11000 ns
```

### Run Standalone
```bash
ctest --test-dir build-release -R test_strategy --output-on-failure
./build-release/04-strategy-engine/bench_strategy
```
