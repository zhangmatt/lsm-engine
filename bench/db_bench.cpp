#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>

#include "db.h"

namespace {

std::string Key(int value) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "k%08d", value);
  return buffer;
}

double Seconds(std::chrono::steady_clock::time_point start,
               std::chrono::steady_clock::time_point end) {
  return std::chrono::duration<double>(end - start).count();
}

}  // namespace

int main() {
  constexpr int kWrites = 20000;
  constexpr int kReads = 20000;
  constexpr int kValueBytes = 128;

  auto path = std::filesystem::temp_directory_path() / "lsm_engine_bench";
  std::filesystem::remove_all(path);

  lsm::Options options;
  options.memtable_bytes = 64 * 1024;
  options.block_size = 4 * 1024;
  options.level0_compaction_trigger = 8;
  options.sync_writes = false;

  std::unique_ptr<lsm::DB> db;
  lsm::Status status = lsm::DB::Open(path.string(), options, &db);
  if (!status.ok()) {
    std::cerr << status.ToString() << "\n";
    return 1;
  }

  std::string value(kValueBytes, 'x');
  uint64_t logical_write_bytes = 0;
  auto write_start = std::chrono::steady_clock::now();
  for (int i = 0; i < kWrites; ++i) {
    std::string key = Key(i);
    status = db->Put(key, value);
    if (!status.ok()) {
      std::cerr << status.ToString() << "\n";
      return 1;
    }
    logical_write_bytes += key.size() + value.size();
  }
  status = db->ForceFlush();
  if (!status.ok()) {
    std::cerr << status.ToString() << "\n";
    return 1;
  }
  auto write_end = std::chrono::steady_clock::now();

  std::string out;
  auto read_start = std::chrono::steady_clock::now();
  for (int i = 0; i < kReads; ++i) {
    status = db->Get(Key(i % kWrites), &out);
    if (!status.ok()) {
      std::cerr << status.ToString() << "\n";
      return 1;
    }
  }
  auto read_end = std::chrono::steady_clock::now();

  db->ResetStats();
  int absent = 0;
  auto absent_start = std::chrono::steady_clock::now();
  for (int i = 0; i < kReads; ++i) {
    status = db->Get(Key(i % kWrites) + "!", &out);
    if (!status.IsNotFound()) {
      std::cerr << "expected NotFound for absent key, got " << status.ToString() << "\n";
      return 1;
    }
    ++absent;
  }
  auto absent_end = std::chrono::steady_clock::now();
  lsm::ReadStats absent_stats = db->stats();

  uint64_t disk_bytes = db->ApproximateDiskUsage();
  uint64_t live_bytes = db->ApproximateLiveBytes();
  double write_seconds = Seconds(write_start, write_end);
  double read_seconds = Seconds(read_start, read_end);
  double absent_seconds = Seconds(absent_start, absent_end);

  std::cout << std::fixed << std::setprecision(2);
  std::cout << "writes: " << kWrites << " ops in " << write_seconds << "s ("
            << (kWrites / write_seconds) << " ops/s)\n";
  std::cout << "point reads: " << kReads << " ops in " << read_seconds << "s ("
            << (kReads / read_seconds) << " ops/s)\n";
  std::cout << "absent reads: " << absent << " ops in " << absent_seconds << "s ("
            << (absent / absent_seconds) << " ops/s)\n";
  std::cout << "tables: " << db->TableCount() << "\n";
  std::cout << "logical write bytes: " << logical_write_bytes << "\n";
  std::cout << "live bytes: " << live_bytes << "\n";
  std::cout << "disk bytes: " << disk_bytes << "\n";
  std::cout << "space amplification: " << (live_bytes == 0 ? 0.0 : disk_bytes * 1.0 / live_bytes)
            << "x\n";
  std::cout << "write amplification proxy: "
            << (logical_write_bytes == 0 ? 0.0 : disk_bytes * 1.0 / logical_write_bytes) << "x\n";
  std::cout << "absent read table checks/op: "
            << (absent == 0 ? 0.0 : absent_stats.table_checks * 1.0 / absent) << "\n";
  std::cout << "absent read data block reads/op: "
            << (absent == 0 ? 0.0 : absent_stats.data_block_reads * 1.0 / absent) << "\n";
  std::cout << "bloom-filter skips: " << absent_stats.bloom_misses << "\n";

  status = db->Close();
  if (!status.ok()) {
    std::cerr << status.ToString() << "\n";
    return 1;
  }
  std::filesystem::remove_all(path);
  return 0;
}
