#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "db.h"

namespace {

std::filesystem::path TestRoot() {
  return std::filesystem::temp_directory_path() / "lsm_engine_tests";
}

std::filesystem::path ResetDir(const std::string& name) {
  auto path = TestRoot() / name;
  std::filesystem::remove_all(path);
  std::filesystem::create_directories(path);
  return path;
}

void Require(bool condition, const std::string& message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void RequireOK(const lsm::Status& status, const std::string& message) {
  if (!status.ok()) {
    throw std::runtime_error(message + ": " + status.ToString());
  }
}

std::string Key(int value) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "k%04d", value);
  return buffer;
}

void TestWalRecovery() {
  auto dir = ResetDir("wal_recovery");
  lsm::Options options;
  options.memtable_bytes = 1 << 20;

  {
    std::unique_ptr<lsm::DB> db;
    RequireOK(lsm::DB::Open(dir.string(), options, &db), "open");
    RequireOK(db->Put("alpha", "one"), "put alpha");
    RequireOK(db->Put("beta", "two"), "put beta");
    db.reset();  // simulate a crash: destructor closes the fd but does not flush.
  }

  std::unique_ptr<lsm::DB> db;
  RequireOK(lsm::DB::Open(dir.string(), options, &db), "reopen");
  std::string value;
  RequireOK(db->Get("alpha", &value), "get alpha");
  Require(value == "one", "alpha value recovered from WAL");
  RequireOK(db->Get("beta", &value), "get beta");
  Require(value == "two", "beta value recovered from WAL");
  RequireOK(db->Close(), "close");
}

void TestWalRecoveryTruncatesTornTail() {
  auto dir = ResetDir("wal_torn_tail");
  lsm::Options options;
  options.memtable_bytes = 1 << 20;

  {
    std::unique_ptr<lsm::DB> db;
    RequireOK(lsm::DB::Open(dir.string(), options, &db), "open");
    RequireOK(db->Put("before", "ok"), "put before");
    db.reset();
  }

  {
    std::ofstream wal(dir / "active.wal", std::ios::binary | std::ios::app);
    wal.put('\x20');
    wal.put('\0');
    wal.put('\0');
    wal.put('\0');
    wal.put('\x01');
  }

  {
    std::unique_ptr<lsm::DB> db;
    RequireOK(lsm::DB::Open(dir.string(), options, &db), "reopen after torn WAL");
    std::string value;
    RequireOK(db->Get("before", &value), "get before");
    Require(value == "ok", "valid record before torn tail survives");
    RequireOK(db->Put("after", "also-ok"), "put after truncating torn tail");
    db.reset();
  }

  std::unique_ptr<lsm::DB> db;
  RequireOK(lsm::DB::Open(dir.string(), options, &db), "reopen after appending new WAL record");
  std::string value;
  RequireOK(db->Get("before", &value), "get before again");
  Require(value == "ok", "before survives second replay");
  RequireOK(db->Get("after", &value), "get after");
  Require(value == "also-ok", "new record after truncated tail is replayed");
  RequireOK(db->Close(), "close");
}

void TestFlushAndReopen() {
  auto dir = ResetDir("flush_reopen");
  lsm::Options options;
  options.memtable_bytes = 256;
  options.level0_compaction_trigger = 100;

  {
    std::unique_ptr<lsm::DB> db;
    RequireOK(lsm::DB::Open(dir.string(), options, &db), "open");
    for (int i = 0; i < 50; ++i) {
      RequireOK(db->Put(Key(i), std::string(32, static_cast<char>('a' + (i % 26)))),
                "put for flush");
    }
    Require(db->TableCount() > 0, "memtable auto-flushed to at least one SSTable");
    RequireOK(db->Close(), "close");
  }

  std::unique_ptr<lsm::DB> db;
  RequireOK(lsm::DB::Open(dir.string(), options, &db), "reopen");
  for (int i = 0; i < 50; ++i) {
    std::string value;
    RequireOK(db->Get(Key(i), &value), "get flushed key");
    Require(value.size() == 32, "flushed value size");
  }
  RequireOK(db->Close(), "close");
}

void TestDeleteAndScan() {
  auto dir = ResetDir("delete_scan");
  lsm::Options options;
  options.level0_compaction_trigger = 100;

  std::unique_ptr<lsm::DB> db;
  RequireOK(lsm::DB::Open(dir.string(), options, &db), "open");
  RequireOK(db->Put("b", "two"), "put b");
  RequireOK(db->Put("a", "one"), "put a");
  RequireOK(db->Put("c", "three"), "put c");
  RequireOK(db->Delete("b"), "delete b");
  RequireOK(db->ForceFlush(), "flush");

  std::string value;
  Require(db->Get("b", &value).IsNotFound(), "deleted key is not found");

  std::vector<lsm::KeyValue> rows;
  RequireOK(db->Scan("a", "d", &rows), "scan");
  Require(rows.size() == 2, "scan returns two live rows");
  Require(rows[0].key == "a" && rows[0].value == "one", "first scan row");
  Require(rows[1].key == "c" && rows[1].value == "three", "second scan row");
  RequireOK(db->Close(), "close");
}

void TestCompactionKeepsLatest() {
  auto dir = ResetDir("compaction_latest");
  lsm::Options options;
  options.level0_compaction_trigger = 100;

  std::unique_ptr<lsm::DB> db;
  RequireOK(lsm::DB::Open(dir.string(), options, &db), "open");
  for (int i = 0; i < 10; ++i) {
    RequireOK(db->Put("key", "v" + std::to_string(i)), "put overwritten key");
    RequireOK(db->ForceFlush(), "flush overwritten key");
  }
  Require(db->TableCount() == 10, "ten L0 tables before manual compaction");
  uint64_t before = db->ApproximateDiskUsage();
  RequireOK(db->Compact(), "compact");
  uint64_t after = db->ApproximateDiskUsage();
  Require(db->TableCount() == 1, "one table after compaction");
  Require(after < before, "compaction shrinks on-disk footprint");

  std::string value;
  RequireOK(db->Get("key", &value), "get compacted latest");
  Require(value == "v9", "latest value survives compaction");
  RequireOK(db->Close(), "close");

  RequireOK(lsm::DB::Open(dir.string(), options, &db), "reopen after compact");
  RequireOK(db->Get("key", &value), "get compacted latest after reopen");
  Require(value == "v9", "latest value survives reopen");
  RequireOK(db->Close(), "close after reopen");
}

void TestBloomFilterSkipsAbsentKeys() {
  auto dir = ResetDir("bloom_absent");
  lsm::Options options;
  options.level0_compaction_trigger = 100;
  options.block_size = 256;
  options.bloom_bits_per_key = 10;

  std::unique_ptr<lsm::DB> db;
  RequireOK(lsm::DB::Open(dir.string(), options, &db), "open");
  for (int i = 0; i < 100; i += 2) {
    RequireOK(db->Put(Key(i), "value"), "put even key");
  }
  RequireOK(db->ForceFlush(), "flush");

  bool saw_bloom_miss = false;
  for (int i = 1; i < 98; i += 2) {
    db->ResetStats();
    std::string value;
    Require(db->Get(Key(i), &value).IsNotFound(), "odd key is absent");
    lsm::ReadStats stats = db->stats();
    if (stats.bloom_misses > 0) {
      Require(stats.data_block_reads == 0, "bloom miss avoided data block read");
      saw_bloom_miss = true;
      break;
    }
  }
  Require(saw_bloom_miss, "bloom filter skipped at least one absent in-range key");
  RequireOK(db->Close(), "close");
}

}  // namespace

int main() {
  const std::vector<std::pair<std::string, std::function<void()>>> tests = {
      {"WAL recovery", TestWalRecovery},
      {"WAL recovery truncates torn tail", TestWalRecoveryTruncatesTornTail},
      {"SSTable flush and reopen", TestFlushAndReopen},
      {"Delete and scan", TestDeleteAndScan},
      {"Compaction keeps latest", TestCompactionKeepsLatest},
      {"Bloom filter skips absent keys", TestBloomFilterSkipsAbsentKeys},
  };

  std::filesystem::remove_all(TestRoot());
  int failures = 0;
  for (const auto& [name, test] : tests) {
    try {
      test();
      std::cout << "[PASS] " << name << "\n";
    } catch (const std::exception& error) {
      ++failures;
      std::cerr << "[FAIL] " << name << ": " << error.what() << "\n";
    }
  }
  std::filesystem::remove_all(TestRoot());
  if (failures != 0) {
    std::cerr << failures << " test(s) failed\n";
    return 1;
  }
  return 0;
}
