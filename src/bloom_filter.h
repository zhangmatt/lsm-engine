#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "status.h"

namespace lsm {

class BloomFilter {
 public:
  void Build(const std::vector<std::string>& keys, uint32_t bits_per_key);
  bool MayContain(const std::string& key) const;

  std::string Serialize() const;
  static Status Deserialize(std::string_view data, BloomFilter* filter);

  uint64_t key_count() const { return key_count_; }
  uint64_t bit_count() const { return bit_count_; }

 private:
  void SetBit(uint64_t bit);
  bool TestBit(uint64_t bit) const;

  uint32_t bits_per_key_ = 0;
  uint32_t hash_count_ = 0;
  uint64_t bit_count_ = 0;
  uint64_t key_count_ = 0;
  std::vector<uint8_t> bits_;
};

}  // namespace lsm
