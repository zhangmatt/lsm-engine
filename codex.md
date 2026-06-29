# codex.md — LSM-Tree Storage Engine

## Project Goal
Build a persistent, embeddable key-value storage engine in modern C++ based on the **Log-Structured Merge-tree (LSM-tree)** design, mirroring the core architecture of LevelDB/RocksDB. It must support durable writes, fast point lookups, range scans, and crash recovery. This is the cleanest of the four projects — aim for a polished, fully-working engine.

## Why This Project (and the storage-systems story)
LSM-trees are the storage substrate behind Bigtable, Cassandra, RocksDB, and Spanner's lower layers. Building one demonstrates understanding of the write/read/space amplification tradeoffs that define modern storage. This is the project to point GCP storage / Bigtable-adjacent managers at.

## Tech Stack
- **Language:** C++20
- **Build:** CMake (>=3.20)
- **Dependencies:** keep minimal — std library; optionally `crc32c` and a hashing lib for bloom filters; GoogleTest for tests; Google Benchmark for perf
- **Persistence:** files on local disk (WAL + SSTable files + MANIFEST)
- **No external DB.** This *is* the database.

## Repository Structure
```
lsm-engine/
  src/
    memtable.{h,cpp}        # in-memory sorted structure (skiplist)
    wal.{h,cpp}             # write-ahead log: append + replay
    sstable.{h,cpp}         # immutable on-disk sorted table (block format)
    sstable_builder.{h,cpp} # flush memtable -> SSTable
    bloom_filter.{h,cpp}    # per-SSTable bloom filter
    compaction.{h,cpp}      # leveled compaction
    version_set.{h,cpp}     # tracks live SSTables per level (MANIFEST)
    db.{h,cpp}              # public API: Open/Put/Get/Delete/Scan/Close
    comparator.{h,cpp}
    cache.{h,cpp}           # optional block cache (LRU)
  test/
    db_test.cpp
    recovery_test.cpp       # crash mid-write, reopen, verify
    compaction_test.cpp
  bench/db_bench.cpp        # write/read throughput, measure amplification
  CMakeLists.txt
  README.md
```

## Core Architecture
- **Write path:** Put → append to WAL (durability) → insert into active memtable (skiplist). When memtable exceeds a size threshold, it becomes immutable and a background thread flushes it to a Level-0 SSTable; a fresh memtable takes new writes.
- **Read path:** check active memtable → immutable memtable(s) → L0 SSTables (newest first) → L1..Ln via binary search, gated by bloom filters to skip tables that can't contain the key.
- **Delete:** write a tombstone record; space is reclaimed during compaction.
- **Compaction:** leveled compaction merges overlapping SSTables from Lᵢ into Lᵢ₊₁, discarding overwritten keys and expired tombstones.
- **Recovery:** on Open, replay the WAL into a fresh memtable; load the MANIFEST to reconstruct which SSTables are live per level.

## Implementation Phases (BUILD IN THIS ORDER)

### Phase 1 — In-Memory Memtable + WAL
- Skiplist-backed sorted memtable supporting Put/Get/Delete (tombstone) and ordered iteration.
- WAL: append each mutation with a length prefix + CRC; implement replay.
- DB::Open replays WAL into memtable; DB::Put writes WAL then memtable.
- **Acceptance test:** Put then crash (don't flush) then reopen → value recovered from WAL.

### Phase 2 — SSTable Flush + Read Path
- Define SSTable on-disk format: sorted data blocks + an index block + a footer.
- Flush an immutable memtable to an L0 SSTable.
- Get falls through memtable → L0 SSTables (newest→oldest) with binary search in the index.
- **Acceptance test:** write enough to trigger a flush; values still readable after flush.

### Phase 3 — Bloom Filters
- Build a bloom filter per SSTable; consult it before touching the table on a Get.
- **Acceptance test:** measure and show reduced disk reads for absent keys (bench).

### Phase 4 — Leveled Compaction
- Background compaction thread; size-tiered trigger for L0→L1, leveled for L1+.
- Merge overlapping ranges, drop overwritten values and obsolete tombstones.
- MANIFEST/version_set tracks live files; compaction is atomic from readers' view.
- **Acceptance test:** overwrite a key many times; after compaction only the latest survives and space shrinks.

### Phase 5 — Range Scans + Block Cache
- Merging iterator across memtable + all levels for ordered Scan(start, end).
- Optional LRU block cache for hot data blocks.
- **Acceptance test:** Scan returns keys in sorted order with correct latest values.

### Phase 6 — Benchmark Amplification
- db_bench: measure write throughput, read throughput, and report write/read/space amplification under different value sizes and workloads.

## Key Design Decisions & Interview Defense
- **Why LSM over a B-tree?** LSM turns random writes into sequential writes (WAL + sequential SSTable flushes), giving far higher write throughput; the cost is read amplification (must check multiple levels) and space amplification — mitigated by bloom filters and compaction. B-trees are read-optimized / write-amplifying. Be able to draw the amplification tradeoff triangle.
- **Why a skiplist for the memtable?** Sorted, supports concurrent reads with simple synchronization, O(log n) insert/lookup, and easy ordered iteration for flushing — same choice LevelDB makes.
- **Why a WAL if the memtable is in RAM?** Durability. The memtable isn't persisted until flush; the WAL makes an acknowledged write crash-safe before that.
- **What does compaction actually buy you?** Bounds read amplification (fewer overlapping tables), reclaims space from overwrites/tombstones, and keeps levels size-bounded. Explain leveled vs. tiered and the write-amp/space-amp tradeoff between them.
- **How do bloom filters help and what's the cost?** They let Get skip SSTables that definitely don't contain a key (no false negatives); the cost is a small false-positive rate and per-table memory. Explain the bits-per-key vs. FP-rate relationship.
- **Crash consistency:** WAL replay + atomic MANIFEST updates. Walk through "crash during flush" and "crash during compaction" and why neither loses acknowledged data.

## Definition of Done
- Open/Put/Get/Delete/Scan/Close all work and survive process restarts.
- Compaction reclaims space; bloom filters measurably cut reads.
- db_bench reports amplification numbers in the README.
- You can whiteboard the write path and the read path and explain the amplification tradeoffs.