#include "cache.h"

namespace lsm {

void LRUCache::SetCapacity(size_t capacity_bytes) {
  capacity_bytes_ = capacity_bytes;
  Evict();
}

bool LRUCache::Get(const std::string& key, std::string* value) {
  auto it = index_.find(key);
  if (it == index_.end()) {
    return false;
  }
  lru_.splice(lru_.begin(), lru_, it->second);
  *value = it->second->value;
  return true;
}

void LRUCache::Insert(std::string key, std::string value) {
  if (capacity_bytes_ == 0) {
    return;
  }
  auto it = index_.find(key);
  if (it != index_.end()) {
    used_bytes_ -= it->second->charge;
    lru_.erase(it->second);
    index_.erase(it);
  }

  size_t charge = key.size() + value.size();
  lru_.push_front(Entry{std::move(key), std::move(value), charge});
  used_bytes_ += charge;
  index_[lru_.front().key] = lru_.begin();
  Evict();
}

void LRUCache::Clear() {
  lru_.clear();
  index_.clear();
  used_bytes_ = 0;
}

void LRUCache::Evict() {
  while (capacity_bytes_ > 0 && used_bytes_ > capacity_bytes_ && !lru_.empty()) {
    auto& victim = lru_.back();
    used_bytes_ -= victim.charge;
    index_.erase(victim.key);
    lru_.pop_back();
  }
  if (capacity_bytes_ == 0) {
    Clear();
  }
}

}  // namespace lsm
