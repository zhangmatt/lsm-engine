# LSM Engine

A persistent key-value storage engine in C++20, built from the storage primitives behind LevelDB/RocksDB: WAL, skiplist memtable, SSTables, bloom filters, MANIFEST recovery, range scans, and compaction.

This project is deliberately C++-main. The hard parts are implemented directly: binary file formats, crash consistency, recovery, compaction, and read/write amplification tradeoffs. There is no external database underneath it.

## What This Project Really Says

- Durable writes: every mutation is appended to a checksummed write-ahead log before it reaches memory.
- Ordered in-memory state: the active memtable is a skiplist, so flushes and scans are naturally sorted.
- Persistent tables: immutable SSTables store sorted data blocks, an index block, a bloom filter, and a fixed footer.
- Recovery: `Open()` loads the MANIFEST, replays `active.wal`, and truncates a torn WAL tail safely.
- Reads: lookups check memtable, Level-0 tables newest-first, then lower levels, using bloom filters to skip misses.
- Deletes and compaction: tombstones hide deleted keys and are reclaimed when tables are merged.
- Verification: unit tests cover WAL recovery, torn writes, flush/reopen, deletes, scans, compaction, and bloom-filter behavior.

## Build

```sh
make
make test
make bench
```

No external database or third-party runtime dependency is required. Tests use a small in-repo runner so the project builds from a fresh checkout.

## API

```cpp
#include "db.h"

lsm::Options options;
options.memtable_bytes = 4 * 1024 * 1024;

std::unique_ptr<lsm::DB> db;
auto status = lsm::DB::Open("/tmp/example.lsm", options, &db);
if (!status.ok()) return;

db->Put("key", "value");

std::string value;
if (db->Get("key", &value).ok()) {
  // value == "value"
}

db->Delete("key");
auto rows = db->Scan("a", "z");
db->Close();
```

## Benchmark Snapshot

Recent local run of `make bench`:

```text
writes: ~86k ops/s
point reads: ~556k ops/s
space amplification: 1.15x
bloom-filter skips: 19840
```

The benchmark reports write throughput, point-read throughput, absent-key behavior, table counts, disk usage, live bytes, and amplification proxies.

## Code Map

- `src/db.*`: public API and write/read orchestration
- `src/wal.*`: checksummed WAL append, replay, and torn-tail truncation
- `src/memtable.*`: skiplist-backed sorted memtable
- `src/sstable.*`: immutable table format, index, bloom filter, point/range reads
- `src/version_set.*`: MANIFEST persistence and live-table tracking
- `src/compaction.*`: latest-version merge and tombstone reclamation
- `test/db_test.cpp`: acceptance tests for the storage engine
- `bench/db_bench.cpp`: throughput and amplification benchmark
