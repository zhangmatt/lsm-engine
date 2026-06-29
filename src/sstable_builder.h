#pragma once

#include <filesystem>
#include <vector>

#include "sstable.h"

namespace lsm {

class SSTableBuilder {
 public:
  static Status Build(const std::filesystem::path& file_path, const std::vector<Entry>& entries,
                      size_t block_size, uint32_t bloom_bits_per_key, TableMeta* meta) {
    return SSTable::Build(file_path, entries, block_size, bloom_bits_per_key, meta);
  }
};

}  // namespace lsm
