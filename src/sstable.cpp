#include "sstable.h"

#include <algorithm>
#include <limits>
#include <map>

#include "util.h"

namespace lsm {
namespace {

std::string EncodeEntry(const Entry& entry) {
  std::string encoded;
  encoded.push_back(static_cast<char>(entry.type));
  util::AppendFixed64(&encoded, entry.sequence);
  util::AppendFixed32(&encoded, static_cast<uint32_t>(entry.key.size()));
  util::AppendFixed32(&encoded, static_cast<uint32_t>(entry.value.size()));
  encoded.append(entry.key);
  encoded.append(entry.value);
  return encoded;
}

Status DecodeOneEntry(const char** ptr, const char* limit, Entry* entry) {
  if (*ptr == limit) {
    return Status::Corruption("missing entry header");
  }
  uint8_t raw_type = static_cast<uint8_t>(*(*ptr)++);
  if (raw_type != static_cast<uint8_t>(ValueType::kValue) &&
      raw_type != static_cast<uint8_t>(ValueType::kDeletion)) {
    return Status::Corruption("unknown SSTable value type");
  }
  uint64_t sequence = 0;
  uint32_t key_size = 0;
  uint32_t value_size = 0;
  if (!util::ReadFixed64(ptr, limit, &sequence) ||
      !util::ReadFixed32(ptr, limit, &key_size) ||
      !util::ReadFixed32(ptr, limit, &value_size)) {
    return Status::Corruption("truncated SSTable entry header");
  }
  if (static_cast<size_t>(limit - *ptr) < static_cast<size_t>(key_size) + value_size) {
    return Status::Corruption("truncated SSTable entry payload");
  }
  entry->type = static_cast<ValueType>(raw_type);
  entry->sequence = sequence;
  entry->key.assign(*ptr, *ptr + key_size);
  *ptr += key_size;
  entry->value.assign(*ptr, *ptr + value_size);
  *ptr += value_size;
  return Status::OK();
}

Status DecodeEntries(std::string_view data, std::vector<Entry>* entries) {
  entries->clear();
  const char* ptr = data.data();
  const char* limit = ptr + data.size();
  while (ptr < limit) {
    Entry entry;
    Status status = DecodeOneEntry(&ptr, limit, &entry);
    if (!status.ok()) {
      return status;
    }
    entries->push_back(std::move(entry));
  }
  return Status::OK();
}

std::string EncodeIndex(const std::vector<SSTable::BlockIndex>& index) {
  std::string encoded;
  util::AppendFixed32(&encoded, static_cast<uint32_t>(index.size()));
  for (const auto& block : index) {
    util::AppendFixed32(&encoded, static_cast<uint32_t>(block.first_key.size()));
    encoded.append(block.first_key);
    util::AppendFixed32(&encoded, static_cast<uint32_t>(block.last_key.size()));
    encoded.append(block.last_key);
    util::AppendFixed64(&encoded, block.offset);
    util::AppendFixed64(&encoded, block.size);
    util::AppendFixed32(&encoded, block.count);
  }
  return encoded;
}

Status DecodeIndex(std::string_view data, std::vector<SSTable::BlockIndex>* index) {
  index->clear();
  const char* ptr = data.data();
  const char* limit = ptr + data.size();
  uint32_t block_count = 0;
  if (!util::ReadFixed32(&ptr, limit, &block_count)) {
    return Status::Corruption("truncated SSTable index header");
  }
  index->reserve(block_count);
  for (uint32_t i = 0; i < block_count; ++i) {
    uint32_t first_size = 0;
    uint32_t last_size = 0;
    SSTable::BlockIndex block;
    if (!util::ReadFixed32(&ptr, limit, &first_size) ||
        static_cast<size_t>(limit - ptr) < first_size) {
      return Status::Corruption("truncated SSTable index first key");
    }
    block.first_key.assign(ptr, ptr + first_size);
    ptr += first_size;
    if (!util::ReadFixed32(&ptr, limit, &last_size) ||
        static_cast<size_t>(limit - ptr) < last_size) {
      return Status::Corruption("truncated SSTable index last key");
    }
    block.last_key.assign(ptr, ptr + last_size);
    ptr += last_size;
    uint32_t count = 0;
    if (!util::ReadFixed64(&ptr, limit, &block.offset) ||
        !util::ReadFixed64(&ptr, limit, &block.size) ||
        !util::ReadFixed32(&ptr, limit, &count)) {
      return Status::Corruption("truncated SSTable index block metadata");
    }
    block.count = count;
    index->push_back(std::move(block));
  }
  if (ptr != limit) {
    return Status::Corruption("trailing bytes in SSTable index");
  }
  return Status::OK();
}

bool RangeOverlaps(const std::string& block_first, const std::string& block_last,
                   const std::string& start, const std::string& limit) {
  if (!limit.empty() && block_first >= limit) {
    return false;
  }
  if (!start.empty() && block_last < start) {
    return false;
  }
  return true;
}

}  // namespace

Status SSTable::Build(const std::filesystem::path& file_path, const std::vector<Entry>& entries,
                      size_t block_size, uint32_t bloom_bits_per_key, TableMeta* meta) {
  if (entries.empty()) {
    return Status::InvalidArgument("cannot build an empty SSTable");
  }
  if (block_size == 0) {
    return Status::InvalidArgument("SSTable block size must be positive");
  }

  std::map<std::string, Entry> latest;
  for (const Entry& entry : entries) {
    auto it = latest.find(entry.key);
    if (it == latest.end() || entry.sequence >= it->second.sequence) {
      latest[entry.key] = entry;
    }
  }

  std::vector<Entry> sorted;
  sorted.reserve(latest.size());
  for (auto& [_, entry] : latest) {
    sorted.push_back(std::move(entry));
  }

  std::string file;
  std::string current_block;
  std::string current_first_key;
  std::string current_last_key;
  uint32_t current_count = 0;
  std::vector<BlockIndex> index;

  auto finish_block = [&] {
    if (current_block.empty()) {
      return;
    }
    BlockIndex block;
    block.first_key = current_first_key;
    block.last_key = current_last_key;
    block.offset = file.size();
    block.size = current_block.size();
    block.count = current_count;
    file.append(current_block);
    index.push_back(std::move(block));
    current_block.clear();
    current_first_key.clear();
    current_last_key.clear();
    current_count = 0;
  };

  std::vector<std::string> keys;
  keys.reserve(sorted.size());
  uint64_t min_sequence = std::numeric_limits<uint64_t>::max();
  uint64_t max_sequence = 0;

  for (const Entry& entry : sorted) {
    std::string encoded = EncodeEntry(entry);
    if (!current_block.empty() && current_block.size() + encoded.size() > block_size) {
      finish_block();
    }
    if (current_block.empty()) {
      current_first_key = entry.key;
    }
    current_last_key = entry.key;
    current_block.append(encoded);
    ++current_count;
    keys.push_back(entry.key);
    min_sequence = std::min(min_sequence, entry.sequence);
    max_sequence = std::max(max_sequence, entry.sequence);
  }
  finish_block();

  BloomFilter filter;
  filter.Build(keys, bloom_bits_per_key);
  std::string filter_block = filter.Serialize();
  uint64_t filter_offset = file.size();
  file.append(filter_block);

  std::string index_block = EncodeIndex(index);
  uint64_t index_offset = file.size();
  file.append(index_block);

  util::AppendFixed64(&file, index_offset);
  util::AppendFixed64(&file, index_block.size());
  util::AppendFixed64(&file, filter_offset);
  util::AppendFixed64(&file, filter_block.size());
  util::AppendFixed64(&file, min_sequence);
  util::AppendFixed64(&file, max_sequence);
  util::AppendFixed64(&file, sorted.size());
  util::AppendFixed64(&file, util::kSSTableMagic);

  Status status = util::WriteFileAtomic(file_path, file);
  if (!status.ok()) {
    return status;
  }

  meta->smallest_key = sorted.front().key;
  meta->largest_key = sorted.back().key;
  meta->min_sequence = min_sequence;
  meta->max_sequence = max_sequence;
  meta->file_size = file.size();
  meta->entry_count = sorted.size();
  return Status::OK();
}

Status SSTable::Open(const std::filesystem::path& db_path, TableMeta meta,
                     std::shared_ptr<SSTable>* table) {
  std::filesystem::path file_path = db_path / meta.file_name;
  auto opened = std::shared_ptr<SSTable>(new SSTable(std::move(file_path), std::move(meta)));
  Status status = opened->Load();
  if (!status.ok()) {
    return status;
  }
  *table = std::move(opened);
  return Status::OK();
}

Status SSTable::Get(const std::string& key, Entry* entry, ReadStats* stats) const {
  if (stats != nullptr) {
    ++stats->table_checks;
  }
  if (key < meta_.smallest_key || key > meta_.largest_key) {
    if (stats != nullptr) {
      ++stats->key_range_misses;
    }
    return Status::NotFound("key outside SSTable range");
  }
  if (!filter_.MayContain(key)) {
    if (stats != nullptr) {
      ++stats->bloom_misses;
    }
    return Status::NotFound("bloom filter miss");
  }

  auto it = std::lower_bound(index_.begin(), index_.end(), key,
                             [](const BlockIndex& block, const std::string& target) {
                               return block.last_key < target;
                             });
  if (it == index_.end() || key < it->first_key) {
    return Status::NotFound("key not indexed");
  }

  std::vector<Entry> block_entries;
  Status status = ReadBlock(static_cast<size_t>(it - index_.begin()), &block_entries, stats);
  if (!status.ok()) {
    return status;
  }
  auto entry_it = std::lower_bound(block_entries.begin(), block_entries.end(), key,
                                   [](const Entry& candidate, const std::string& target) {
                                     return candidate.key < target;
                                   });
  if (entry_it == block_entries.end() || entry_it->key != key) {
    return Status::NotFound("key absent from SSTable block");
  }
  *entry = *entry_it;
  return Status::OK();
}

Status SSTable::Scan(const std::string& start, const std::string& limit,
                     std::vector<Entry>* entries, ReadStats* stats) const {
  for (size_t i = 0; i < index_.size(); ++i) {
    const BlockIndex& block = index_[i];
    if (!RangeOverlaps(block.first_key, block.last_key, start, limit)) {
      continue;
    }
    std::vector<Entry> block_entries;
    Status status = ReadBlock(i, &block_entries, stats);
    if (!status.ok()) {
      return status;
    }
    for (Entry& entry : block_entries) {
      if (!start.empty() && entry.key < start) {
        continue;
      }
      if (!limit.empty() && entry.key >= limit) {
        continue;
      }
      entries->push_back(std::move(entry));
    }
  }
  return Status::OK();
}

Status SSTable::ReadAllEntries(std::vector<Entry>* entries) const {
  entries->clear();
  return Scan(std::string(), std::string(), entries);
}

Status SSTable::Load() {
  Status status = util::ReadFile(file_path_, &file_data_);
  if (!status.ok()) {
    return status;
  }
  if (file_data_.size() < util::kFooterSize) {
    return Status::Corruption("SSTable is smaller than its footer");
  }

  const char* ptr = file_data_.data() + file_data_.size() - util::kFooterSize;
  const char* limit = file_data_.data() + file_data_.size();
  uint64_t index_offset = 0;
  uint64_t index_size = 0;
  uint64_t filter_offset = 0;
  uint64_t filter_size = 0;
  uint64_t min_sequence = 0;
  uint64_t max_sequence = 0;
  uint64_t entry_count = 0;
  uint64_t magic = 0;
  if (!util::ReadFixed64(&ptr, limit, &index_offset) ||
      !util::ReadFixed64(&ptr, limit, &index_size) ||
      !util::ReadFixed64(&ptr, limit, &filter_offset) ||
      !util::ReadFixed64(&ptr, limit, &filter_size) ||
      !util::ReadFixed64(&ptr, limit, &min_sequence) ||
      !util::ReadFixed64(&ptr, limit, &max_sequence) ||
      !util::ReadFixed64(&ptr, limit, &entry_count) ||
      !util::ReadFixed64(&ptr, limit, &magic)) {
    return Status::Corruption("truncated SSTable footer");
  }
  if (magic != util::kSSTableMagic) {
    return Status::Corruption("bad SSTable magic");
  }
  const uint64_t body_size = file_data_.size() - util::kFooterSize;
  if (index_offset + index_size > body_size || filter_offset + filter_size > body_size) {
    return Status::Corruption("SSTable footer points outside file");
  }

  status = BloomFilter::Deserialize(
      std::string_view(file_data_.data() + filter_offset, static_cast<size_t>(filter_size)),
      &filter_);
  if (!status.ok()) {
    return status;
  }
  status = DecodeIndex(
      std::string_view(file_data_.data() + index_offset, static_cast<size_t>(index_size)),
      &index_);
  if (!status.ok()) {
    return status;
  }
  if (index_.empty() || entry_count == 0) {
    return Status::Corruption("SSTable contains no indexed entries");
  }
  meta_.min_sequence = min_sequence;
  meta_.max_sequence = max_sequence;
  meta_.entry_count = entry_count;
  meta_.file_size = file_data_.size();
  meta_.smallest_key = index_.front().first_key;
  meta_.largest_key = index_.back().last_key;
  return Status::OK();
}

Status SSTable::ReadBlock(size_t block_index, std::vector<Entry>* entries,
                          ReadStats* stats) const {
  if (block_index >= index_.size()) {
    return Status::InvalidArgument("SSTable block index out of bounds");
  }
  const BlockIndex& block = index_[block_index];
  if (block.offset + block.size > file_data_.size()) {
    return Status::Corruption("SSTable block points outside file");
  }
  if (stats != nullptr) {
    ++stats->data_block_reads;
  }
  Status status = DecodeEntries(std::string_view(file_data_.data() + block.offset,
                                                 static_cast<size_t>(block.size)),
                                entries);
  if (!status.ok()) {
    return status;
  }
  if (entries->size() != block.count) {
    return Status::Corruption("SSTable block entry count mismatch");
  }
  return Status::OK();
}

}  // namespace lsm
