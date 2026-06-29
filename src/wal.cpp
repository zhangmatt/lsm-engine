#include "wal.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "util.h"

namespace lsm {
namespace {

Status ErrnoStatus(const std::string& operation, const std::filesystem::path& path) {
  return Status::IOError(operation + "(" + path.string() + "): " + std::strerror(errno));
}

bool WriteAll(int fd, const char* data, size_t size) {
  while (size > 0) {
    ssize_t written = ::write(fd, data, size);
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    data += written;
    size -= static_cast<size_t>(written);
  }
  return true;
}

std::string EncodePayload(const Entry& entry) {
  std::string payload;
  payload.push_back(static_cast<char>(entry.type));
  util::AppendFixed64(&payload, entry.sequence);
  util::AppendFixed32(&payload, static_cast<uint32_t>(entry.key.size()));
  util::AppendFixed32(&payload, static_cast<uint32_t>(entry.value.size()));
  payload.append(entry.key);
  payload.append(entry.value);
  return payload;
}

Status DecodePayload(std::string_view payload, Entry* entry) {
  const char* ptr = payload.data();
  const char* limit = ptr + payload.size();
  if (ptr == limit) {
    return Status::Corruption("empty WAL payload");
  }
  uint8_t raw_type = static_cast<uint8_t>(*ptr++);
  if (raw_type != static_cast<uint8_t>(ValueType::kValue) &&
      raw_type != static_cast<uint8_t>(ValueType::kDeletion)) {
    return Status::Corruption("unknown WAL record type");
  }

  uint64_t sequence = 0;
  uint32_t key_size = 0;
  uint32_t value_size = 0;
  if (!util::ReadFixed64(&ptr, limit, &sequence) ||
      !util::ReadFixed32(&ptr, limit, &key_size) ||
      !util::ReadFixed32(&ptr, limit, &value_size)) {
    return Status::Corruption("truncated WAL payload header");
  }
  if (static_cast<size_t>(limit - ptr) != static_cast<size_t>(key_size) + value_size) {
    return Status::Corruption("WAL payload length mismatch");
  }

  entry->type = static_cast<ValueType>(raw_type);
  entry->sequence = sequence;
  entry->key.assign(ptr, ptr + key_size);
  ptr += key_size;
  entry->value.assign(ptr, ptr + value_size);
  return Status::OK();
}

}  // namespace

WAL::~WAL() { (void)Close(); }

Status WAL::Open(const std::filesystem::path& path, bool sync_writes) {
  path_ = path;
  sync_writes_ = sync_writes;
  auto parent = path.parent_path();
  if (!parent.empty()) {
    Status status = util::EnsureDirectory(parent);
    if (!status.ok()) {
      return status;
    }
  }
  fd_ = ::open(path.c_str(), O_CREAT | O_APPEND | O_WRONLY, 0644);
  if (fd_ < 0) {
    return ErrnoStatus("open", path);
  }
  return Status::OK();
}

Status WAL::Append(const Entry& entry) {
  if (fd_ < 0) {
    return Status::IOError("WAL is not open");
  }
  std::string payload = EncodePayload(entry);
  std::string record;
  util::AppendFixed32(&record, static_cast<uint32_t>(payload.size()));
  util::AppendFixed32(&record, util::CRC32(payload));
  record.append(payload);

  if (!WriteAll(fd_, record.data(), record.size())) {
    return ErrnoStatus("write", path_);
  }
  if (sync_writes_ && ::fsync(fd_) != 0) {
    return ErrnoStatus("fsync", path_);
  }
  return Status::OK();
}

Status WAL::Reset() {
  if (fd_ < 0) {
    return Status::OK();
  }
  if (::ftruncate(fd_, 0) != 0) {
    return ErrnoStatus("ftruncate", path_);
  }
  if (::lseek(fd_, 0, SEEK_SET) < 0) {
    return ErrnoStatus("lseek", path_);
  }
  if (sync_writes_ && ::fsync(fd_) != 0) {
    return ErrnoStatus("fsync", path_);
  }
  return Status::OK();
}

Status WAL::Close() {
  if (fd_ < 0) {
    return Status::OK();
  }
  if (::close(fd_) != 0) {
    fd_ = -1;
    return ErrnoStatus("close", path_);
  }
  fd_ = -1;
  return Status::OK();
}

Status WAL::Replay(const std::filesystem::path& path, std::vector<Entry>* entries,
                   uint64_t* max_sequence, uint64_t* valid_bytes) {
  entries->clear();
  *max_sequence = 0;
  if (valid_bytes != nullptr) {
    *valid_bytes = 0;
  }

  std::string data;
  Status status = util::ReadFile(path, &data);
  if (status.IsNotFound()) {
    return Status::OK();
  }
  if (!status.ok()) {
    return status;
  }

  const char* ptr = data.data();
  const char* limit = ptr + data.size();
  const char* valid_end = ptr;
  while (ptr < limit) {
    const char* record_start = ptr;
    uint32_t length = 0;
    uint32_t expected_crc = 0;
    if (!util::ReadFixed32(&ptr, limit, &length) ||
        !util::ReadFixed32(&ptr, limit, &expected_crc)) {
      break;
    }
    if (static_cast<size_t>(limit - ptr) < length) {
      break;
    }
    std::string_view payload(ptr, length);
    uint32_t actual_crc = util::CRC32(payload);
    if (actual_crc != expected_crc) {
      return Status::Corruption("WAL checksum mismatch at byte " +
                                std::to_string(record_start - data.data()));
    }
    Entry entry;
    status = DecodePayload(payload, &entry);
    if (!status.ok()) {
      return status;
    }
    *max_sequence = std::max(*max_sequence, entry.sequence);
    entries->push_back(std::move(entry));
    ptr += length;
    valid_end = ptr;
  }
  if (valid_bytes != nullptr) {
    *valid_bytes = static_cast<uint64_t>(valid_end - data.data());
  }
  return Status::OK();
}

Status WAL::Truncate(const std::filesystem::path& path, uint64_t size) {
  int fd = ::open(path.c_str(), O_WRONLY);
  if (fd < 0) {
    if (errno == ENOENT && size == 0) {
      return Status::OK();
    }
    return ErrnoStatus("open", path);
  }
  if (::ftruncate(fd, static_cast<off_t>(size)) != 0) {
    int saved = errno;
    (void)::close(fd);
    errno = saved;
    return ErrnoStatus("ftruncate", path);
  }
  if (::fsync(fd) != 0) {
    int saved = errno;
    (void)::close(fd);
    errno = saved;
    return ErrnoStatus("fsync", path);
  }
  if (::close(fd) != 0) {
    return ErrnoStatus("close", path);
  }
  return Status::OK();
}

}  // namespace lsm
