#include "compaction.h"

namespace lsm {

void Compactor::MergeLatest(const std::vector<Entry>& entries, std::map<std::string, Entry>* latest) {
  for (const Entry& entry : entries) {
    auto it = latest->find(entry.key);
    if (it == latest->end() || entry.sequence >= it->second.sequence) {
      (*latest)[entry.key] = entry;
    }
  }
}

std::vector<Entry> Compactor::KeepLatestAndDropDeletes(const std::vector<Entry>& entries) {
  std::map<std::string, Entry> latest;
  MergeLatest(entries, &latest);

  std::vector<Entry> compacted;
  compacted.reserve(latest.size());
  for (auto& [_, entry] : latest) {
    if (!entry.deleted()) {
      compacted.push_back(std::move(entry));
    }
  }
  return compacted;
}

}  // namespace lsm
