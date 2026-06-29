#pragma once

#include <filesystem>
#include <vector>

#include "sstable.h"
#include "status.h"

namespace lsm {

class VersionSet {
 public:
  static constexpr int kMaxLevels = 7;

  Status Load(const std::filesystem::path& db_path);
  Status Save() const;

  uint64_t NewFileNumber() { return next_file_number_++; }
  void AddTable(TableMeta meta);
  void RemoveTables(const std::vector<uint64_t>& table_numbers);

  const std::vector<std::vector<TableMeta>>& levels() const { return levels_; }
  std::vector<TableMeta> AllTables() const;
  uint64_t MaxSequence() const;
  uint64_t next_file_number() const { return next_file_number_; }

 private:
  std::filesystem::path manifest_path_;
  uint64_t next_file_number_ = 1;
  std::vector<std::vector<TableMeta>> levels_ = std::vector<std::vector<TableMeta>>(kMaxLevels);
};

}  // namespace lsm
