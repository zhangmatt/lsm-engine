#pragma once

#include <map>
#include <vector>

#include "types.h"

namespace lsm {

class Compactor {
 public:
  static std::vector<Entry> KeepLatestAndDropDeletes(const std::vector<Entry>& entries);
  static void MergeLatest(const std::vector<Entry>& entries, std::map<std::string, Entry>* latest);
};

}  // namespace lsm
