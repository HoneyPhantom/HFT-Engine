# Phase 04: Trading Strategy & Signals (`04-strategy-engine`)

Deterministic microprice and order-book imbalance alpha engine consuming `BookSnapshot<5>` POD state and emitting compact `OrderIntent` execution requests using pure integer hot-path arithmetic.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`StrategyConfig`** | [`microprice_strategy.hpp`](include/hft/strategy/microprice_strategy.hpp) | Configures `imbalance_threshold`, `microprice_edge_ticks`, `ofi_weight`, `tick_size_ticks`, `max_spread_ticks`, `order_qty`, `cooldown_ns`, `depth_levels`, and `OrderType`/`TimeInForce`. |
| **`MicropriceImbalanceStrategy`** | [`microprice_strategy.hpp`](include/hft/strategy/microprice_strategy.hpp) / [`microprice_strategy.cpp`](src/microprice_strategy.cpp) | Precomputes scaled integer thresholds (`imb_num_`, `two_edge_num_`, `ofi_weight_num_`, `kFracScale = 1e6`) in the initializer list and evaluates multi-level imbalance, microprice edge, and OFI via `__int128` cross-products. |
| **`OrderIntent`** | [`common/strategy_types.hpp`](../common/include/hft/common/strategy_types.hpp) | `64B` trivially-copyable POD struct carrying `price`, `qty`, `symbol_id`, `strategy_id`, `side`, `order_type`, `tif`, and `valid`. |

---

## Signal Logic & Optimizations

1. **Zero-Allocation Pure Integer Hot Path (`HFT_FORCEINLINE`)**: Replaced `int64 -> double` conversions with `__int128` cross-products and guarded the `ofi_delta` term when `ofi_weight_num_ == 0`.
2. **Removed Unused Divisions**: Dropped the two `1.0 / ...` divisions previously computed for `out.signal_score` (`out.signal_score = 0.0`).
3. **Branch-Hinted Guardrails**: Invalid BBO, wide-spread, and zero-depth checks marked `[[unlikely]]`; `bench_strategy` runs unthrottled via `pin_thread(..., kHotRealtime, 0, 0)`.

---

## Benchmarks & Tests

Measured in Release build (`bench_strategy`, `n = 2,000,000`):

```text
[Strategy Evaluate Throughput] 29.19 M evals/sec (triggered=1000000, 0.069 s)
[MicropriceImbalanceStrategy::evaluate] n=2000000 | min=0 ns | mean=15.84 ns | p50=0 | p90=42 | p99=42 | p99.9=42 | p99.99=83 | p99.999=5211 | max=47417 ns
```

*(Up from `22.18 M/s`, `23.75 ns` mean, and `42 ns` `p50` before integer cross-product optimization.)*

### Run Standalone
```bash
ctest --test-dir build-release -R test_strategy --output-on-failure
./build-release/04-strategy-engine/bench_strategy
```
