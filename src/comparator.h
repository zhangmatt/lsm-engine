#pragma once

#include <string_view>

namespace lsm {

class BytewiseComparator {
 public:
  int Compare(std::string_view a, std::string_view b) const {
    if (a < b) {
      return -1;
    }
    if (b < a) {
      return 1;
    }
    return 0;
  }
};

}  // namespace lsm
