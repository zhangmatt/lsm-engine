#pragma once

#include <cstddef>
#include <list>
#include <string>
#include <unordered_map>

namespace lsm {

class LRUCache {
 public:
  explicit LRUCache(size_t capacity_bytes = 0) : capacity_bytes_(capacity_bytes) {}

  void SetCapacity(size_t capacity_bytes);
  bool Get(const std::string& key, std::string* value);
  void Insert(std::string key, std::string value);
  void Clear();

 private:
  struct Entry {
    std::string key;
    std::string value;
    size_t charge = 0;
  };

  using ListIt = std::list<Entry>::iterator;

  void Evict();

  size_t capacity_bytes_ = 0;
  size_t used_bytes_ = 0;
  std::list<Entry> lru_;
  std::unordered_map<std::string, ListIt> index_;
};

}  // namespace lsm
