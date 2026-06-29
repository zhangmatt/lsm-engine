#include "bloom_filter.h"

#include <algorithm>

#include "util.h"

namespace lsm {

void BloomFilter::Build(const std::vector<std::string>& keys, uint32_t bits_per_key) {
  bits_per_key_ = std::max<uint32_t>(1, bits_per_key);
  key_count_ = keys.size();
  if (keys.empty()) {
    hash_count_ = 0;
    bit_count_ = 0;
    bits_.clear();
    return;
  }

  hash_count_ = std::clamp<uint32_t>((bits_per_key_ * 69) / 100, 1, 30);
  bit_count_ = std::max<uint64_t>(64, static_cast<uint64_t>(keys.size()) * bits_per_key_);
  bits_.assign(static_cast<size_t>((bit_count_ + 7) / 8), 0);

  for (const std::string& key : keys) {
    uint64_t h1 = util::Hash64(key, 0x9ae16a3b2f90404fULL);
    uint64_t h2 = util::Hash64(key, 0xc3a5c85c97cb3127ULL);
    for (uint32_t i = 0; i < hash_count_; ++i) {
      SetBit((h1 + i * h2) % bit_count_);
    }
  }
}

bool BloomFilter::MayContain(const std::string& key) const {
  if (bit_count_ == 0 || hash_count_ == 0) {
    return false;
  }
  uint64_t h1 = util::Hash64(key, 0x9ae16a3b2f90404fULL);
  uint64_t h2 = util::Hash64(key, 0xc3a5c85c97cb3127ULL);
  for (uint32_t i = 0; i < hash_count_; ++i) {
    if (!TestBit((h1 + i * h2) % bit_count_)) {
      return false;
    }
  }
  return true;
}

std::string BloomFilter::Serialize() const {
  std::string data;
  util::AppendFixed32(&data, bits_per_key_);
  util::AppendFixed32(&data, hash_count_);
  util::AppendFixed64(&data, bit_count_);
  util::AppendFixed64(&data, key_count_);
  util::AppendFixed64(&data, bits_.size());
  data.append(reinterpret_cast<const char*>(bits_.data()), bits_.size());
  return data;
}

Status BloomFilter::Deserialize(std::string_view data, BloomFilter* filter) {
  const char* ptr = data.data();
  const char* limit = ptr + data.size();
  uint32_t bits_per_key = 0;
  uint32_t hash_count = 0;
  uint64_t bit_count = 0;
  uint64_t key_count = 0;
  uint64_t byte_count = 0;
  if (!util::ReadFixed32(&ptr, limit, &bits_per_key) ||
      !util::ReadFixed32(&ptr, limit, &hash_count) ||
      !util::ReadFixed64(&ptr, limit, &bit_count) ||
      !util::ReadFixed64(&ptr, limit, &key_count) ||
      !util::ReadFixed64(&ptr, limit, &byte_count)) {
    return Status::Corruption("truncated bloom filter header");
  }
  if (static_cast<uint64_t>(limit - ptr) != byte_count) {
    return Status::Corruption("bloom filter length mismatch");
  }
  filter->bits_per_key_ = bits_per_key;
  filter->hash_count_ = hash_count;
  filter->bit_count_ = bit_count;
  filter->key_count_ = key_count;
  filter->bits_.assign(reinterpret_cast<const uint8_t*>(ptr),
                       reinterpret_cast<const uint8_t*>(ptr + byte_count));
  return Status::OK();
}

void BloomFilter::SetBit(uint64_t bit) {
  bits_[static_cast<size_t>(bit / 8)] |= static_cast<uint8_t>(1U << (bit % 8));
}

bool BloomFilter::TestBit(uint64_t bit) const {
  return (bits_[static_cast<size_t>(bit / 8)] & static_cast<uint8_t>(1U << (bit % 8))) != 0;
}

}  // namespace lsm
