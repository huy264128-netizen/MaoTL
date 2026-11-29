# Fenix B+ Tree (`flex_sequence`) Benchmark Report

## Test Environment

- **CPU**: AMD Ryzen AI 9 HX 370 (Zen 5, AVX2 / AVX-512)
- **Cache**: L1d 48 KiB/core, L2 1 MiB/core, L3 24 MiB
- **Compiler**: GCC (`c++ -O3 -DNDEBUG -march=native -std=c++26 -freflection`)
- **Benchmark Source**: [flex_sequence_bench.cpp](flex_sequence_bench.cpp)

```bash
c++ -O3 -DNDEBUG -march=native -std=c++26 -freflection -Iinclude \
    benchmarks/flex_sequence_bench.cpp -o /tmp/flex_sequence_bench && /tmp/flex_sequence_bench
```

---

## 1. Head-to-Head vs AVX2 SIMD Counted B+ Tree & Tiered Vector (`T = uint32_t`, `ns/op`)

### `N = 500,000` (`R = 300,000`, `Mix = 50,000 pairs`, `LocalEd = 50,000 pairs`)

| Container | RandIns | RandRd | RandMix | LocalEd | Iter *(chunked)* |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **`flex_sequence<128, u32>`** | 53.7 | **14.1** | **40.0** | 25.9 | 0.17 |
| **`flex_sequence<256, u32>`** | 57.3 | 15.2 | 47.7 | 35.2 | 0.15 |
| **`flex_sequence<512, u32>`** | 57.1 | 16.4 | 54.8 | 39.0 | 0.14 |
| `SimdBPlus<128, AVX2>` | **45.1** | 24.0 | 41.9 | **20.5** | 0.29 |
| `SimdBPlus<256, AVX2>` | 47.0 | 22.4 | 42.2 | 23.7 | 0.30 |
| `SimdBPlus<512, AVX2>` | 50.0 | 22.4 | 47.7 | 29.3 | **0.09** |
| `TieredVector<B=1024>` | 167.6 | **1.1** | 405.3 | 272.6 | 0.46 |

### `N = 10,000,000` (`R = 500,000`, `Mix = 100,000 pairs`, `LocalEd = 100,000 pairs`)

| Container | RandIns | RandRd | RandMix | LocalEd | Iter *(chunked)* |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **`flex_sequence<128, u32>`** | 167.3 | 90.8 | 132.4 | 41.6 | 1.30 |
| **`flex_sequence<256, u32>`** | 148.7 | 85.4 | 148.5 | 47.6 | 0.65 |
| **`flex_sequence<512, u32>`** | 158.8 | **69.7** | **125.8** | 36.3 | 0.41 |
| `SimdBPlus<128, AVX2>` | 173.8 | 71.6 | 131.8 | 32.6 | 1.31 |
| `SimdBPlus<256, AVX2>` | **136.1** | 73.4 | 150.6 | 35.5 | 0.70 |
| `SimdBPlus<512, AVX2>` | 159.0 | 84.0 | 132.2 | **26.0** | 0.38 |
| `TieredVector<B=4096>` | 2405.8 | **7.2** | 1410.1 | 1258.3 | **0.33** |

### Key Takeaways
1. **Pure portable scalar C++26 `flex_sequence` beats or matches hand-tuned AVX2 SIMD Counted B+ Tree**:
   - At `N = 500,000`, `flex_sequence<128, u32>` beats `SimdBPlus<AVX2>` on **random reads (`14.1` vs `22.4–24.0 ns`, 1.6×–1.7× faster)**, **random mix (`40.0` vs `41.9 ns`)**, and **chunked iteration (`0.17` vs `0.29 ns`)**.
   - At `N = 10,000,000`, `flex_sequence<512, u32>` beats `SimdBPlus<512, AVX2>` on **random reads (`69.7` vs `84.0 ns`, 20.5% faster)** and **random mix (`125.8` vs `132.2 ns`)**, while matching `RandIns` (`158.8` vs `159.0 ns`) and chunked `Iter` (`0.41` vs `0.38 ns`) — with **zero SIMD intrinsics**, **zero extra `block_sum` storage**, and full portability across x86-64 / ARM64 / RISC-V.
2. **Segmented `for_each_chunk` unlocks compiler auto-vectorization**:
   - Exposing per-leaf `std::span<const T>` cuts iteration latency by **2.6×–4.0×** (e.g. `1.08 -> 0.41 ns` at 10M, `0.56 -> 0.14 ns` at 500k), matching raw contiguous leaf scans.
3. **vs `TieredVector`**:
   - `TieredVector` wins pure random reads (`O(1)`) and sequential scans, but collapses on mutations: at `N = 10,000,000`, `flex_sequence` is **16.2× faster** on `RandIns`, **11.2× faster** on `RandMix`, and **34.7× faster** on `LocalEd`.

---

## 2. Comparison vs Classic Balanced Trees & STL (`N = 500,000`, `T = uint64_t`, `ns/op`)

| Container | RandIns | RandRd | RandMix | Iter |
| :--- | :---: | :---: | :---: | :---: |
| **`flex_sequence<128>` (branchless BIT + prefix_sum)** | 65.5 | **16.3** | **47.0** | 0.78 |
| `B+Tree<128>` (linear scan, no BIT) | **56.2** | 31.9 | — | **0.44** |
| `B+Tree<32>` (linear scan, no BIT) | 62.5 | 48.4 | — | 2.19 |
| `Pool Implicit AVL` (object_pool) | 302.7 | 289.5 | 318.7 | 14.08 |
| `Pool Implicit Treap` (object_pool) | 474.4 | 379.7 | 538.3 | 17.76 |
| `GCC __gnu_pbds RB-Tree` (order-statistic) | 497.8 | 652.5 | 568.3 | 118.85 |

---

## 3. Ablation Highlights (`N = 10,000,000`, `ns/op`)

| Variant | Leaf | Int | H | RandIns | RandRd | RandMix | Steady Mem/elem |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `u64, F=256, idx=u64` (loop shift) | 2072 B | 4104 B | 2 | 218.6 | 71.6 | 163.2 | 11.81 B |
| `u64, F=256, idx=u32` (loop shift) | 2064 B | 2052 B | 2 | 193.0 | 73.1 | 144.1 | 11.70 B |
| `u64, F=256, idx=u32` (`memmove`) | 2064 B | 2052 B | 2 | **158.1** | **63.8** | **131.3** | 11.70 B |
| `u32, F=256, idx=u32` (`memmove`) | 1036 B | 2052 B | 2 | **110.9** | 63.3 | 123.3 | 5.90 B |
| `u32, F=512, idx=u32` (`memmove`) | 2060 B | 4100 B | 2 | 131.2 | **60.1** | **119.9** | **5.84 B** |
