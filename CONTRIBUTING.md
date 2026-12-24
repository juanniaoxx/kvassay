# Contributing to kvassay

Thanks for taking the time to improve the project. Issues and pull requests are
welcome. This repository is a small, measurement-driven storage project, so a
change that includes a clear problem statement, a focused fix and evidence is
worth more than a large refactor.

## Development setup

The server uses Linux `epoll`; build and run tests on Linux. The repository's
macOS helper starts an Ubuntu development container with the toolchain,
`redis-cli`, `nc` and jemalloc:

```bash
./scripts/linux_dev.sh up
./scripts/linux_dev.sh build
./scripts/linux_dev.sh test
```

On Linux, the equivalent commands are:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Tests need `redis-cli` and `nc` for the real-process integration cases. They
exit with code 77 when those tools are unavailable. CMake fetches GoogleTest at
configure time; `-DKVCORE_BUILD_TESTS=OFF` builds without that network access.

## Where to change things

| Module | Location | Contract |
| --- | --- | --- |
| Base and protocol | `include/kvcore/base`, `include/kvcore/protocol`, `src/core/protocol` | `Status`, command names, incremental RESP decoding |
| Network | `include/kvcore/net`, `src/core/net` | epoll ET loop, accept loop, connection buffering |
| Storage | `include/kvcore/storage`, `src/core/storage` | dict, expiry, sampled LRU |
| Persistence | `include/kvcore/persistence`, `src/core/persistence` | checksummed WAL, group commit, replay |
| Server | `include/kvcore/server`, `src/server` | command dispatch and component wiring |
| Benchmarks | `tests/bench`, `scripts/run_bench.sh`, `scripts/bench_matrix.sh`, `benchmarks/` | load generation, raw samples, reproducible report |

Keep public headers self-contained and document new public declarations. Prefer
returning `Status` for expected failures instead of throwing. Add a unit test
next to the owning module; protocol and storage regressions should be
reproducible with `FakeClock` or an in-memory `InputBuffer`.

## Pull requests

1. Create a branch from `main`.
2. Keep one logical module per commit, for example `feat(storage): ...`,
   `fix(net): ...`, or `test(persistence): ...`.
3. Run `ctest --test-dir build --output-on-failure` and make sure the suite is
   green. Do not silence a failure with a skip unless the required external
   tool is genuinely unavailable.
4. If the change affects throughput, latency, memory or durability, add the raw
   benchmark output under `benchmarks/results/` and update
   `benchmarks/REPORT.md` with the machine, command and variance.
5. Explain the tradeoff in the pull request: what got faster, what got more
   expensive, and when the decision should be revisited.

By contributing you agree that your contribution is licensed under the MIT
License in [LICENSE](LICENSE).
