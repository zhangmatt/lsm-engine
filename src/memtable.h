#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "types.h"

namespace lsm {

class MemTable {
 public:
  MemTable();
  ~MemTable();

  MemTable(const MemTable&) = delete;
  MemTable& operator=(const MemTable&) = delete;

  void Put(uint64_t sequence, std::string key, std::string value);
  void Delete(uint64_t sequence, std::string key);
  void Apply(Entry entry);

  bool Get(const std::string& key, Entry* entry) const;
  std::vector<Entry> Entries() const;
  std::vector<Entry> Scan(const std::string& start, const std::string& limit) const;

  size_t ApproximateBytes() const { return approximate_bytes_; }
  bool empty() const { return size_ == 0; }
  size_t size() const { return size_; }
  void Clear();

 private:
  struct Node {
    explicit Node(int height);
    Node(Entry entry, int height);

    Entry entry;
    std::vector<Node*> next;
  };

  static constexpr int kMaxHeight = 16;

  int RandomHeight();
  Node* FindGreaterOrEqual(const std::string& key, std::array<Node*, kMaxHeight>* prev) const;

  Node* head_;
  int height_ = 1;
  size_t size_ = 0;
  size_t approximate_bytes_ = 0;
  mutable std::mt19937 rng_;
};

}  // namespace lsm
