#include "util.h"

#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <system_error>

namespace lsm::util {
namespace {

Status ErrnoStatus(std::string prefix) {
  return Status::IOError(prefix + ": " + std::strerror(errno));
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

void FsyncParent(const std::filesystem::path& path) {
  auto parent = path.parent_path();
  if (parent.empty()) {
    parent = ".";
  }
  int dir_fd = ::open(parent.c_str(), O_RDONLY);
  if (dir_fd >= 0) {
    (void)::fsync(dir_fd);
    (void)::close(dir_fd);
  }
}

const std::array<uint32_t, 256>& CRC32Table() {
  static const std::array<uint32_t, 256> table = [] {
    std::array<uint32_t, 256> values{};
    for (uint32_t i = 0; i < values.size(); ++i) {
      uint32_t crc = i;
      for (int bit = 0; bit < 8; ++bit) {
        crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
      }
      values[i] = crc;
    }
    return values;
  }();
  return table;
}

}  // namespace

void AppendFixed32(std::string* dst, uint32_t value) {
  for (int i = 0; i < 4; ++i) {
    dst->push_back(static_cast<char>((value >> (i * 8)) & 0xffU));
  }
}

void AppendFixed64(std::string* dst, uint64_t value) {
  for (int i = 0; i < 8; ++i) {
    dst->push_back(static_cast<char>((value >> (i * 8)) & 0xffU));
  }
}

bool ReadFixed32(const char** ptr, const char* limit, uint32_t* value) {
  if (limit - *ptr < 4) {
    return false;
  }
  const unsigned char* p = reinterpret_cast<const unsigned char*>(*ptr);
  *value = static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
  *ptr += 4;
  return true;
}

bool ReadFixed64(const char** ptr, const char* limit, uint64_t* value) {
  if (limit - *ptr < 8) {
    return false;
  }
  const unsigned char* p = reinterpret_cast<const unsigned char*>(*ptr);
  uint64_t result = 0;
  for (int i = 0; i < 8; ++i) {
    result |= (static_cast<uint64_t>(p[i]) << (i * 8));
  }
  *value = result;
  *ptr += 8;
  return true;
}

uint32_t CRC32(std::string_view data) {
  uint32_t crc = 0xffffffffU;
  const auto& table = CRC32Table();
  for (unsigned char c : data) {
    crc = table[(crc ^ c) & 0xffU] ^ (crc >> 8);
  }
  return crc ^ 0xffffffffU;
}

uint64_t Hash64(std::string_view data, uint64_t seed) {
  uint64_t hash = seed;
  for (unsigned char c : data) {
    hash ^= static_cast<uint64_t>(c);
    hash *= 1099511628211ULL;
  }
  hash ^= hash >> 33;
  hash *= 0xff51afd7ed558ccdULL;
  hash ^= hash >> 33;
  hash *= 0xc4ceb9fe1a85ec53ULL;
  hash ^= hash >> 33;
  return hash;
}

Status EnsureDirectory(const std::filesystem::path& path) {
  std::error_code ec;
  if (std::filesystem::exists(path, ec)) {
    if (std::filesystem::is_directory(path, ec)) {
      return Status::OK();
    }
    return Status::InvalidArgument(path.string() + " exists and is not a directory");
  }
  if (!std::filesystem::create_directories(path, ec) && ec) {
    return Status::IOError("create_directories(" + path.string() + "): " + ec.message());
  }
  return Status::OK();
}

Status ReadFile(const std::filesystem::path& path, std::string* out) {
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    return Status::NotFound(path.string());
  }
  if (ec) {
    return Status::IOError("stat(" + path.string() + "): " + ec.message());
  }
  if (!std::filesystem::is_regular_file(path, ec)) {
    return Status::IOError(path.string() + " is not a regular file");
  }
  if (ec) {
    return Status::IOError("stat(" + path.string() + "): " + ec.message());
  }

  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return Status::IOError("open(" + path.string() + ") failed");
  }
  out->assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  if (!file.eof() && file.fail()) {
    return Status::IOError("read(" + path.string() + ") failed");
  }
  return Status::OK();
}

Status WriteFileAtomic(const std::filesystem::path& path, std::string_view data) {
  auto parent = path.parent_path();
  if (!parent.empty()) {
    Status status = EnsureDirectory(parent);
    if (!status.ok()) {
      return status;
    }
  }

  std::filesystem::path tmp = path;
  tmp += ".tmp.";
  tmp += std::to_string(static_cast<long long>(::getpid()));

  int fd = ::open(tmp.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0644);
  if (fd < 0) {
    return ErrnoStatus("open(" + tmp.string() + ")");
  }
  if (!WriteAll(fd, data.data(), data.size())) {
    int saved = errno;
    (void)::close(fd);
    errno = saved;
    return ErrnoStatus("write(" + tmp.string() + ")");
  }
  if (::fsync(fd) != 0) {
    int saved = errno;
    (void)::close(fd);
    errno = saved;
    return ErrnoStatus("fsync(" + tmp.string() + ")");
  }
  if (::close(fd) != 0) {
    return ErrnoStatus("close(" + tmp.string() + ")");
  }
  if (::rename(tmp.c_str(), path.c_str()) != 0) {
    return ErrnoStatus("rename(" + tmp.string() + ", " + path.string() + ")");
  }
  FsyncParent(path);
  return Status::OK();
}

Status RemoveFileIfExists(const std::filesystem::path& path) {
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    return Status::OK();
  }
  if (!std::filesystem::remove(path, ec)) {
    return Status::IOError("remove(" + path.string() + "): " + ec.message());
  }
  FsyncParent(path);
  return Status::OK();
}

uint64_t FileSize(const std::filesystem::path& path) {
  std::error_code ec;
  auto size = std::filesystem::file_size(path, ec);
  return ec ? 0 : static_cast<uint64_t>(size);
}

std::string HexEncode(std::string_view input) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string output;
  output.reserve(input.size() * 2);
  for (unsigned char c : input) {
    output.push_back(kHex[c >> 4]);
    output.push_back(kHex[c & 0x0f]);
  }
  return output;
}

Status HexDecode(std::string_view input, std::string* output) {
  if (input.size() % 2 != 0) {
    return Status::Corruption("hex string has odd length");
  }
  auto decode = [](char c) -> int {
    if (c >= '0' && c <= '9') {
      return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
      return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
      return c - 'A' + 10;
    }
    return -1;
  };

  output->clear();
  output->reserve(input.size() / 2);
  for (size_t i = 0; i < input.size(); i += 2) {
    int hi = decode(input[i]);
    int lo = decode(input[i + 1]);
    if (hi < 0 || lo < 0) {
      return Status::Corruption("invalid hex digit");
    }
    output->push_back(static_cast<char>((hi << 4) | lo));
  }
  return Status::OK();
}

std::string TableFileName(uint64_t number, int level) {
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%06llu-L%d.sst",
                static_cast<unsigned long long>(number), level);
  return buffer;
}

}  // namespace lsm::util
