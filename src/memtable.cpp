#include "memtable.h"

#include <utility>

namespace lsm {

MemTable::Node::Node(int height) : next(static_cast<size_t>(height), nullptr) {}

MemTable::Node::Node(Entry entry_value, int height)
    : entry(std::move(entry_value)), next(static_cast<size_t>(height), nullptr) {}

MemTable::MemTable() : head_(new Node(kMaxHeight)), rng_(0x5eed1234U) {}

MemTable::~MemTable() { Clear(); delete head_; }

void MemTable::Put(uint64_t sequence, std::string key, std::string value) {
  Entry entry{std::move(key), std::move(value), sequence, ValueType::kValue};
  Apply(std::move(entry));
}

void MemTable::Delete(uint64_t sequence, std::string key) {
  Entry entry{std::move(key), std::string(), sequence, ValueType::kDeletion};
  Apply(std::move(entry));
}

void MemTable::Apply(Entry entry) {
  std::array<Node*, kMaxHeight> prev{};
  Node* existing = FindGreaterOrEqual(entry.key, &prev);
  approximate_bytes_ += entry.ApproximateBytes();

  if (existing != nullptr && existing->entry.key == entry.key) {
    existing->entry = std::move(entry);
    return;
  }

  int node_height = RandomHeight();
  if (node_height > height_) {
    for (int i = height_; i < node_height; ++i) {
      prev[static_cast<size_t>(i)] = head_;
    }
    height_ = node_height;
  }

  Node* node = new Node(std::move(entry), node_height);
  for (int i = 0; i < node_height; ++i) {
    node->next[static_cast<size_t>(i)] = prev[static_cast<size_t>(i)]->next[static_cast<size_t>(i)];
    prev[static_cast<size_t>(i)]->next[static_cast<size_t>(i)] = node;
  }
  ++size_;
}

bool MemTable::Get(const std::string& key, Entry* entry) const {
  Node* node = FindGreaterOrEqual(key, nullptr);
  if (node == nullptr || node->entry.key != key) {
    return false;
  }
  *entry = node->entry;
  return true;
}

std::vector<Entry> MemTable::Entries() const {
  std::vector<Entry> entries;
  entries.reserve(size_);
  for (Node* node = head_->next[0]; node != nullptr; node = node->next[0]) {
    entries.push_back(node->entry);
  }
  return entries;
}

std::vector<Entry> MemTable::Scan(const std::string& start, const std::string& limit) const {
  std::vector<Entry> entries;
  for (Node* node = FindGreaterOrEqual(start, nullptr); node != nullptr; node = node->next[0]) {
    if (!limit.empty() && node->entry.key >= limit) {
      break;
    }
    entries.push_back(node->entry);
  }
  return entries;
}

void MemTable::Clear() {
  Node* node = head_->next[0];
  while (node != nullptr) {
    Node* next = node->next[0];
    delete node;
    node = next;
  }
  for (Node*& next : head_->next) {
    next = nullptr;
  }
  height_ = 1;
  size_ = 0;
  approximate_bytes_ = 0;
}

int MemTable::RandomHeight() {
  int height = 1;
  while (height < kMaxHeight && (rng_() & 0x3U) == 0) {
    ++height;
  }
  return height;
}

MemTable::Node* MemTable::FindGreaterOrEqual(
    const std::string& key, std::array<Node*, kMaxHeight>* prev) const {
  Node* node = head_;
  int level = height_ - 1;
  while (level >= 0) {
    Node* next = node->next[static_cast<size_t>(level)];
    if (next != nullptr && next->entry.key < key) {
      node = next;
    } else {
      if (prev != nullptr) {
        (*prev)[static_cast<size_t>(level)] = node;
      }
      --level;
    }
  }
  return node->next[0];
}

}  // namespace lsm
