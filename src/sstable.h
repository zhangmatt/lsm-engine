#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "bloom_filter.h"
#include "status.h"
#include "types.h"

namespace lsm {

struct TableMeta {
  int level = 0;
  uint64_t number = 0;
  std::string file_name;
  std::string smallest_key;
  std::string largest_key;
  uint64_t min_sequence = 0;
  uint64_t max_sequence = 0;
  uint64_t file_size = 0;
  uint64_t entry_count = 0;
};

class SSTable {
 public:
  struct BlockIndex {
    std::string first_key;
    std::string last_key;
    uint64_t offset = 0;
    uint64_t size = 0;
    uint32_t count = 0;
  };

  static Status Build(const std::filesystem::path& file_path, const std::vector<Entry>& entries,
                      size_t block_size, uint32_t bloom_bits_per_key, TableMeta* meta);

  static Status Open(const std::filesystem::path& db_path, TableMeta meta,
                     std::shared_ptr<SSTable>* table);

  Status Get(const std::string& key, Entry* entry, ReadStats* stats) const;
  Status Scan(const std::string& start, const std::string& limit,
              std::vector<Entry>* entries, ReadStats* stats = nullptr) const;
  Status ReadAllEntries(std::vector<Entry>* entries) const;

  const TableMeta& meta() const { return meta_; }

 private:
  explicit SSTable(std::filesystem::path file_path, TableMeta meta)
      : file_path_(std::move(file_path)), meta_(std::move(meta)) {}

  Status Load();
  Status ReadBlock(size_t block_index, std::vector<Entry>* entries, ReadStats* stats) const;

  std::filesystem::path file_path_;
  TableMeta meta_;
  BloomFilter filter_;
  std::vector<BlockIndex> index_;
  std::string file_data_;
};

}  // namespace lsm
