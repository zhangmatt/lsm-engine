#pragma once

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "memtable.h"
#include "sstable.h"
#include "status.h"
#include "types.h"
#include "version_set.h"
#include "wal.h"

namespace lsm {

struct Options {
  size_t memtable_bytes = 4 * 1024 * 1024;
  size_t block_size = 4 * 1024;
  uint32_t bloom_bits_per_key = 10;
  size_t level0_compaction_trigger = 4;
  bool sync_writes = true;
};

class DB {
 public:
  ~DB();

  DB(const DB&) = delete;
  DB& operator=(const DB&) = delete;

  static Status Open(const std::string& path, const Options& options, std::unique_ptr<DB>* db);
  static Status Open(const std::string& path, std::unique_ptr<DB>* db) {
    return Open(path, Options{}, db);
  }

  Status Put(std::string key, std::string value);
  Status Delete(std::string key);
  Status Get(const std::string& key, std::string* value) const;

  Status Scan(const std::string& start, const std::string& limit,
              std::vector<KeyValue>* rows) const;
  std::vector<KeyValue> Scan(const std::string& start, const std::string& limit) const;

  Status ForceFlush();
  Status Compact();
  Status Close();

  size_t TableCount() const;
  uint64_t ApproximateDiskUsage() const;
  uint64_t ApproximateLiveBytes() const;

  ReadStats stats() const;
  void ResetStats() const;

 private:
  DB(std::filesystem::path path, Options options);

  Status Initialize();
  Status ReloadTablesLocked();
  Status FlushMemTableLocked();
  Status MaybeCompactLocked();
  Status CompactTablesLocked();

  std::filesystem::path WalPath() const { return path_ / "active.wal"; }

  std::filesystem::path path_;
  Options options_;
  mutable std::mutex mutex_;
  VersionSet version_;
  MemTable memtable_;
  WAL wal_;
  std::vector<std::vector<std::shared_ptr<SSTable>>> tables_ =
      std::vector<std::vector<std::shared_ptr<SSTable>>>(VersionSet::kMaxLevels);
  uint64_t next_sequence_ = 0;
  bool closed_ = false;
  mutable ReadStats stats_;
};

}  // namespace lsm
