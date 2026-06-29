#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "status.h"

namespace lsm::util {

constexpr uint64_t kSSTableMagic = 0x31454c424154534cULL;  // "LSTABLE1"
constexpr size_t kFooterSize = sizeof(uint64_t) * 8;

void AppendFixed32(std::string* dst, uint32_t value);
void AppendFixed64(std::string* dst, uint64_t value);
bool ReadFixed32(const char** ptr, const char* limit, uint32_t* value);
bool ReadFixed64(const char** ptr, const char* limit, uint64_t* value);

uint32_t CRC32(std::string_view data);
uint64_t Hash64(std::string_view data, uint64_t seed = 0xcbf29ce484222325ULL);

Status EnsureDirectory(const std::filesystem::path& path);
Status ReadFile(const std::filesystem::path& path, std::string* out);
Status WriteFileAtomic(const std::filesystem::path& path, std::string_view data);
Status RemoveFileIfExists(const std::filesystem::path& path);
uint64_t FileSize(const std::filesystem::path& path);

std::string HexEncode(std::string_view input);
Status HexDecode(std::string_view input, std::string* output);
std::string TableFileName(uint64_t number, int level);

}  // namespace lsm::util
