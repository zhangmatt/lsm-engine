#include "version_set.h"

#include <algorithm>
#include <sstream>
#include <unordered_set>

#include "util.h"

namespace lsm {

Status VersionSet::Load(const std::filesystem::path& db_path) {
  Status status = util::EnsureDirectory(db_path);
  if (!status.ok()) {
    return status;
  }

  manifest_path_ = db_path / "MANIFEST";
  next_file_number_ = 1;
  levels_.assign(kMaxLevels, {});

  std::string data;
  status = util::ReadFile(manifest_path_, &data);
  if (status.IsNotFound()) {
    return Save();
  }
  if (!status.ok()) {
    return status;
  }

  std::istringstream input(data);
  std::string tag;
  int line_number = 0;
  bool saw_header = false;
  while (input >> tag) {
    ++line_number;
    if (tag == "LSM_MANIFEST") {
      int version = 0;
      input >> version;
      if (version != 1) {
        return Status::Corruption("unsupported MANIFEST version");
      }
      saw_header = true;
    } else if (tag == "NEXT") {
      input >> next_file_number_;
      if (next_file_number_ == 0) {
        return Status::Corruption("invalid next file number in MANIFEST");
      }
    } else if (tag == "TABLE") {
      TableMeta meta;
      std::string smallest_hex;
      std::string largest_hex;
      input >> meta.level >> meta.number >> meta.file_name >> smallest_hex >> largest_hex >>
          meta.min_sequence >> meta.max_sequence >> meta.file_size >> meta.entry_count;
      if (!input || meta.level < 0 || meta.level >= kMaxLevels || meta.number == 0) {
        return Status::Corruption("malformed MANIFEST TABLE line " + std::to_string(line_number));
      }
      status = util::HexDecode(smallest_hex, &meta.smallest_key);
      if (!status.ok()) {
        return status;
      }
      status = util::HexDecode(largest_hex, &meta.largest_key);
      if (!status.ok()) {
        return status;
      }
      levels_[static_cast<size_t>(meta.level)].push_back(std::move(meta));
    } else {
      return Status::Corruption("unknown MANIFEST record: " + tag);
    }
  }

  if (!saw_header) {
    return Status::Corruption("MANIFEST missing header");
  }

  uint64_t max_number = 0;
  for (auto& level : levels_) {
    std::sort(level.begin(), level.end(), [](const TableMeta& a, const TableMeta& b) {
      return a.number < b.number;
    });
    for (const TableMeta& table : level) {
      max_number = std::max(max_number, table.number);
    }
  }
  next_file_number_ = std::max(next_file_number_, max_number + 1);
  return Status::OK();
}

Status VersionSet::Save() const {
  std::ostringstream output;
  output << "LSM_MANIFEST 1\n";
  output << "NEXT " << next_file_number_ << "\n";
  for (const auto& level : levels_) {
    for (const TableMeta& meta : level) {
      output << "TABLE " << meta.level << ' ' << meta.number << ' ' << meta.file_name << ' '
             << util::HexEncode(meta.smallest_key) << ' '
             << util::HexEncode(meta.largest_key) << ' ' << meta.min_sequence << ' '
             << meta.max_sequence << ' ' << meta.file_size << ' ' << meta.entry_count << "\n";
    }
  }
  return util::WriteFileAtomic(manifest_path_, output.str());
}

void VersionSet::AddTable(TableMeta meta) {
  if (meta.level < 0) {
    meta.level = 0;
  }
  if (meta.level >= kMaxLevels) {
    meta.level = kMaxLevels - 1;
  }
  auto& level = levels_[static_cast<size_t>(meta.level)];
  level.push_back(std::move(meta));
  std::sort(level.begin(), level.end(), [](const TableMeta& a, const TableMeta& b) {
    return a.number < b.number;
  });
}

void VersionSet::RemoveTables(const std::vector<uint64_t>& table_numbers) {
  std::unordered_set<uint64_t> remove(table_numbers.begin(), table_numbers.end());
  for (auto& level : levels_) {
    level.erase(std::remove_if(level.begin(), level.end(),
                               [&](const TableMeta& meta) {
                                 return remove.find(meta.number) != remove.end();
                               }),
                level.end());
  }
}

std::vector<TableMeta> VersionSet::AllTables() const {
  std::vector<TableMeta> tables;
  for (const auto& level : levels_) {
    tables.insert(tables.end(), level.begin(), level.end());
  }
  return tables;
}

uint64_t VersionSet::MaxSequence() const {
  uint64_t max_sequence = 0;
  for (const auto& level : levels_) {
    for (const TableMeta& meta : level) {
      max_sequence = std::max(max_sequence, meta.max_sequence);
    }
  }
  return max_sequence;
}

}  // namespace lsm
