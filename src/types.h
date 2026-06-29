#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace lsm {

enum class ValueType : uint8_t {
  kValue = 1,
  kDeletion = 2,
};

struct Entry {
  std::string key;
  std::string value;
  uint64_t sequence = 0;
  ValueType type = ValueType::kValue;

  bool deleted() const { return type == ValueType::kDeletion; }
  size_t ApproximateBytes() const {
    return key.size() + value.size() + sizeof(sequence) + sizeof(type) + 32;
  }
};

struct KeyValue {
  std::string key;
  std::string value;
};

struct ReadStats {
  uint64_t table_checks = 0;
  uint64_t key_range_misses = 0;
  uint64_t bloom_misses = 0;
  uint64_t data_block_reads = 0;
};

}  // namespace lsm
