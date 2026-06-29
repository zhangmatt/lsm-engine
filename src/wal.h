#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "status.h"
#include "types.h"

namespace lsm {

class WAL {
 public:
  WAL() = default;
  ~WAL();

  WAL(const WAL&) = delete;
  WAL& operator=(const WAL&) = delete;

  Status Open(const std::filesystem::path& path, bool sync_writes);
  Status Append(const Entry& entry);
  Status Reset();
  Status Close();

  static Status Replay(const std::filesystem::path& path, std::vector<Entry>* entries,
                       uint64_t* max_sequence, uint64_t* valid_bytes = nullptr);
  static Status Truncate(const std::filesystem::path& path, uint64_t size);

 private:
  std::filesystem::path path_;
  bool sync_writes_ = true;
  int fd_ = -1;
};

}  // namespace lsm
