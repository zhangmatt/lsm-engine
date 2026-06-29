#include "db.h"

#include <algorithm>
#include <map>
#include <utility>

#include "compaction.h"
#include "sstable_builder.h"
#include "util.h"

namespace lsm {
namespace {

Status ClosedStatus() { return Status::InvalidArgument("DB is closed"); }

void MergeLatest(const std::vector<Entry>& entries, std::map<std::string, Entry>* latest) {
  Compactor::MergeLatest(entries, latest);
}

}  // namespace

DB::DB(std::filesystem::path path, Options options)
    : path_(std::move(path)), options_(options) {
  if (options_.block_size == 0) {
    options_.block_size = 4096;
  }
  if (options_.bloom_bits_per_key == 0) {
    options_.bloom_bits_per_key = 10;
  }
  if (options_.level0_compaction_trigger == 0) {
    options_.level0_compaction_trigger = 1;
  }
}

DB::~DB() {
  // Destruction intentionally does not flush: dropping a DB instance is a useful
  // crash simulation. Call Close() for a graceful shutdown.
  (void)wal_.Close();
}

Status DB::Open(const std::string& path, const Options& options, std::unique_ptr<DB>* db) {
  if (path.empty()) {
    return Status::InvalidArgument("DB path is empty");
  }
  auto opened = std::unique_ptr<DB>(new DB(path, options));
  Status status = opened->Initialize();
  if (!status.ok()) {
    return status;
  }
  *db = std::move(opened);
  return Status::OK();
}

Status DB::Initialize() {
  Status status = util::EnsureDirectory(path_);
  if (!status.ok()) {
    return status;
  }
  status = version_.Load(path_);
  if (!status.ok()) {
    return status;
  }

  std::lock_guard<std::mutex> lock(mutex_);
  status = ReloadTablesLocked();
  if (!status.ok()) {
    return status;
  }

  std::vector<Entry> wal_entries;
  uint64_t max_wal_sequence = 0;
  uint64_t valid_wal_bytes = 0;
  status = WAL::Replay(WalPath(), &wal_entries, &max_wal_sequence, &valid_wal_bytes);
  if (!status.ok()) {
    return status;
  }
  uint64_t current_wal_bytes = util::FileSize(WalPath());
  if (current_wal_bytes > valid_wal_bytes) {
    status = WAL::Truncate(WalPath(), valid_wal_bytes);
    if (!status.ok()) {
      return status;
    }
  }
  for (Entry& entry : wal_entries) {
    memtable_.Apply(std::move(entry));
  }
  next_sequence_ = std::max(version_.MaxSequence(), max_wal_sequence);

  status = wal_.Open(WalPath(), options_.sync_writes);
  if (!status.ok()) {
    return status;
  }
  closed_ = false;
  return Status::OK();
}

Status DB::Put(std::string key, std::string value) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (closed_) {
    return ClosedStatus();
  }

  Entry entry{std::move(key), std::move(value), ++next_sequence_, ValueType::kValue};
  Status status = wal_.Append(entry);
  if (!status.ok()) {
    return status;
  }
  memtable_.Apply(std::move(entry));
  if (memtable_.ApproximateBytes() >= options_.memtable_bytes) {
    status = FlushMemTableLocked();
    if (!status.ok()) {
      return status;
    }
    return MaybeCompactLocked();
  }
  return Status::OK();
}

Status DB::Delete(std::string key) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (closed_) {
    return ClosedStatus();
  }

  Entry entry{std::move(key), std::string(), ++next_sequence_, ValueType::kDeletion};
  Status status = wal_.Append(entry);
  if (!status.ok()) {
    return status;
  }
  memtable_.Apply(std::move(entry));
  if (memtable_.ApproximateBytes() >= options_.memtable_bytes) {
    status = FlushMemTableLocked();
    if (!status.ok()) {
      return status;
    }
    return MaybeCompactLocked();
  }
  return Status::OK();
}

Status DB::Get(const std::string& key, std::string* value) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (closed_) {
    return ClosedStatus();
  }

  Entry entry;
  if (memtable_.Get(key, &entry)) {
    if (entry.deleted()) {
      return Status::NotFound("deleted");
    }
    *value = entry.value;
    return Status::OK();
  }

  if (!tables_.empty()) {
    const auto& level0 = tables_[0];
    for (auto it = level0.rbegin(); it != level0.rend(); ++it) {
      Status status = (*it)->Get(key, &entry, &stats_);
      if (status.ok()) {
        if (entry.deleted()) {
          return Status::NotFound("deleted");
        }
        *value = entry.value;
        return Status::OK();
      }
      if (!status.IsNotFound()) {
        return status;
      }
    }
  }

  for (size_t level = 1; level < tables_.size(); ++level) {
    for (const auto& table : tables_[level]) {
      Status status = table->Get(key, &entry, &stats_);
      if (status.ok()) {
        if (entry.deleted()) {
          return Status::NotFound("deleted");
        }
        *value = entry.value;
        return Status::OK();
      }
      if (!status.IsNotFound()) {
        return status;
      }
    }
  }

  return Status::NotFound("key not found");
}

Status DB::Scan(const std::string& start, const std::string& limit,
                std::vector<KeyValue>* rows) const {
  rows->clear();
  if (!limit.empty() && limit < start) {
    return Status::InvalidArgument("scan limit is smaller than start");
  }

  std::lock_guard<std::mutex> lock(mutex_);
  if (closed_) {
    return ClosedStatus();
  }

  std::map<std::string, Entry> latest;
  MergeLatest(memtable_.Scan(start, limit), &latest);

  for (const auto& level : tables_) {
    for (const auto& table : level) {
      std::vector<Entry> entries;
      Status status = table->Scan(start, limit, &entries, &stats_);
      if (!status.ok()) {
        return status;
      }
      MergeLatest(entries, &latest);
    }
  }

  rows->reserve(latest.size());
  for (auto& [key, entry] : latest) {
    if (!entry.deleted()) {
      rows->push_back(KeyValue{key, entry.value});
    }
  }
  return Status::OK();
}

std::vector<KeyValue> DB::Scan(const std::string& start, const std::string& limit) const {
  std::vector<KeyValue> rows;
  (void)Scan(start, limit, &rows);
  return rows;
}

Status DB::ForceFlush() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (closed_) {
    return ClosedStatus();
  }
  Status status = FlushMemTableLocked();
  if (!status.ok()) {
    return status;
  }
  return MaybeCompactLocked();
}

Status DB::Compact() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (closed_) {
    return ClosedStatus();
  }
  Status status = FlushMemTableLocked();
  if (!status.ok()) {
    return status;
  }
  return CompactTablesLocked();
}

Status DB::Close() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (closed_) {
    return Status::OK();
  }
  Status status = FlushMemTableLocked();
  if (!status.ok()) {
    return status;
  }
  status = wal_.Close();
  if (!status.ok()) {
    return status;
  }
  closed_ = true;
  return Status::OK();
}

size_t DB::TableCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  size_t count = 0;
  for (const auto& level : tables_) {
    count += level.size();
  }
  return count;
}

uint64_t DB::ApproximateDiskUsage() const {
  std::lock_guard<std::mutex> lock(mutex_);
  uint64_t total = util::FileSize(path_ / "MANIFEST") + util::FileSize(WalPath());
  for (const auto& level : version_.levels()) {
    for (const TableMeta& meta : level) {
      total += meta.file_size;
    }
  }
  return total;
}

uint64_t DB::ApproximateLiveBytes() const {
  std::vector<KeyValue> rows;
  Status status = Scan(std::string(), std::string(), &rows);
  if (!status.ok()) {
    return 0;
  }
  uint64_t total = 0;
  for (const KeyValue& row : rows) {
    total += row.key.size() + row.value.size();
  }
  return total;
}

ReadStats DB::stats() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return stats_;
}

void DB::ResetStats() const {
  std::lock_guard<std::mutex> lock(mutex_);
  stats_ = ReadStats{};
}

Status DB::ReloadTablesLocked() {
  tables_.assign(VersionSet::kMaxLevels, {});
  for (const auto& level : version_.levels()) {
    for (const TableMeta& meta : level) {
      std::shared_ptr<SSTable> table;
      Status status = SSTable::Open(path_, meta, &table);
      if (!status.ok()) {
        return status;
      }
      tables_[static_cast<size_t>(meta.level)].push_back(std::move(table));
    }
  }
  for (auto& level : tables_) {
    std::sort(level.begin(), level.end(),
              [](const std::shared_ptr<SSTable>& a, const std::shared_ptr<SSTable>& b) {
                return a->meta().number < b->meta().number;
              });
  }
  return Status::OK();
}

Status DB::FlushMemTableLocked() {
  if (memtable_.empty()) {
    return Status::OK();
  }

  std::vector<Entry> entries = memtable_.Entries();
  VersionSet new_version = version_;
  const uint64_t number = new_version.NewFileNumber();
  TableMeta meta;
  meta.level = 0;
  meta.number = number;
  meta.file_name = util::TableFileName(number, meta.level);

  Status status = SSTableBuilder::Build(path_ / meta.file_name, entries, options_.block_size,
                                        options_.bloom_bits_per_key, &meta);
  if (!status.ok()) {
    return status;
  }
  new_version.AddTable(meta);
  status = new_version.Save();
  if (!status.ok()) {
    (void)util::RemoveFileIfExists(path_ / meta.file_name);
    return status;
  }

  std::shared_ptr<SSTable> table;
  status = SSTable::Open(path_, meta, &table);
  if (!status.ok()) {
    return status;
  }

  version_ = std::move(new_version);
  tables_[0].push_back(std::move(table));
  std::sort(tables_[0].begin(), tables_[0].end(),
            [](const std::shared_ptr<SSTable>& a, const std::shared_ptr<SSTable>& b) {
              return a->meta().number < b->meta().number;
            });
  memtable_.Clear();
  return wal_.Reset();
}

Status DB::MaybeCompactLocked() {
  if (!tables_.empty() && tables_[0].size() >= options_.level0_compaction_trigger) {
    return CompactTablesLocked();
  }
  return Status::OK();
}

Status DB::CompactTablesLocked() {
  std::vector<TableMeta> old_tables = version_.AllTables();
  if (old_tables.empty()) {
    return Status::OK();
  }

  std::vector<Entry> all_entries;
  for (const auto& level : tables_) {
    for (const auto& table : level) {
      std::vector<Entry> entries;
      Status status = table->ReadAllEntries(&entries);
      if (!status.ok()) {
        return status;
      }
      all_entries.insert(all_entries.end(), entries.begin(), entries.end());
    }
  }

  std::vector<Entry> compacted = Compactor::KeepLatestAndDropDeletes(all_entries);
  std::vector<uint64_t> old_numbers;
  old_numbers.reserve(old_tables.size());
  for (const TableMeta& meta : old_tables) {
    old_numbers.push_back(meta.number);
  }

  VersionSet new_version = version_;
  new_version.RemoveTables(old_numbers);

  TableMeta new_meta;
  if (!compacted.empty()) {
    const uint64_t number = new_version.NewFileNumber();
    new_meta.level = 1;
    new_meta.number = number;
    new_meta.file_name = util::TableFileName(number, new_meta.level);
    Status status = SSTableBuilder::Build(path_ / new_meta.file_name, compacted,
                                          options_.block_size, options_.bloom_bits_per_key,
                                          &new_meta);
    if (!status.ok()) {
      return status;
    }
    new_version.AddTable(new_meta);
  }

  Status status = new_version.Save();
  if (!status.ok()) {
    if (!new_meta.file_name.empty()) {
      (void)util::RemoveFileIfExists(path_ / new_meta.file_name);
    }
    return status;
  }

  version_ = std::move(new_version);
  status = ReloadTablesLocked();
  if (!status.ok()) {
    return status;
  }

  for (const TableMeta& meta : old_tables) {
    (void)util::RemoveFileIfExists(path_ / meta.file_name);
  }
  return Status::OK();
}

}  // namespace lsm
