// MIT License © 2026 Binary Dice Games
/// @file test_package_archive.cpp
/// @brief Tests for `.package` reading and writing (spec/36 step 2).
#include "src/packaging/package_archive.hpp"
#include "src/packaging/tests/scratch_dir.hpp"

#include <gtest/gtest.h>
#include <miniz.h>
#include <miniz_zip.h>

#include <atomic>
#include <cstdlib>
#include <fstream>
#include <random>
#include <thread>

using namespace bdg::genie;
using bdg::genie::testing::scratch_dir;

namespace {

/// @brief Highly compressible text of @p n bytes.
std::string text_of(std::size_t n) {
  std::string s;
  s.reserve(n);
  for (std::size_t i = 0; s.size() < n; ++i)
    s += "line " + std::to_string(i % 97) + " of a json-ish scene file\n";
  s.resize(n);
  return s;
}

/// @brief Incompressible bytes of @p n bytes.
std::string noise_of(std::size_t n, unsigned seed = 7) {
  std::mt19937 rng(seed);
  std::string s(n, '\0');
  for (auto& c : s)
    c = static_cast<char>(rng() & 0xff);
  return s;
}

std::string read_all(const file_reader_ptr& r) {
  std::string out(static_cast<std::size_t>(r->size()), '\0');
  std::size_t got = 0;
  while (got < out.size()) {
    auto n = r->read(out.data() + got, std::min<std::size_t>(4093, out.size() - got));
    if (n == 0)
      break;
    got += n;
  }
  out.resize(got);
  return out;
}

void write_package(const std::filesystem::path& file, const std::map<std::string, std::string>& files,
    const std::string& manifest = R"({"format":1,"name":"test","build_id":"b1"})") {
  package_writer w(file);
  for (const auto& [path, data] : files)
    w.add(path, data, auto_compression(path));
  w.finish(manifest);
  w.commit();
}

} // namespace

// ── Round trips ──────────────────────────────────────────────────────────────

TEST(PackageArchive, RoundTripStoredAndDeflated) {
  scratch_dir dir;
  const auto big = text_of(300 * 1024); // larger than the inflate window
  const auto png = noise_of(70 * 1024);
  write_package(dir.path / "a.package", {{"scenes/big.scene", big}, {"textures/a.png", png}, {"empty.txt", ""}});

  std::string error;
  auto pkg = package_archive::open_file(dir.path / "a.package", &error);
  ASSERT_TRUE(pkg) << error;
  EXPECT_EQ(pkg->name(), "test");
  EXPECT_EQ(pkg->build_id(), "b1");
  EXPECT_EQ(pkg->format(), 1);
  EXPECT_EQ(pkg->entries(), (std::vector<std::string>{"empty.txt", "scenes/big.scene", "textures/a.png"}));
  EXPECT_FALSE(pkg->contains(kPackageManifestPath));
  EXPECT_EQ(pkg->entry("scenes/big.scene")->method, MZ_DEFLATED);
  EXPECT_LT(pkg->entry("scenes/big.scene")->comp_size, big.size());
  EXPECT_EQ(pkg->entry("textures/a.png")->method, 0);

  EXPECT_EQ(read_all(pkg->open("scenes/big.scene")), big);
  EXPECT_EQ(read_all(pkg->open("textures/a.png")), png);
  EXPECT_EQ(read_all(pkg->open("empty.txt")), "");
  EXPECT_FALSE(pkg->open("missing"));
}

TEST(PackageArchive, SeeksInStoredAndDeflatedEntries) {
  scratch_dir dir;
  const auto big = text_of(200 * 1024);
  const auto ogg = noise_of(50 * 1024);
  write_package(dir.path / "a.package", {{"a.json", big}, {"m.ogg", ogg}});
  auto pkg = package_archive::open_file(dir.path / "a.package");
  ASSERT_TRUE(pkg);
  for (const auto& [path, data] : std::map<std::string, std::string>{{"a.json", big}, {"m.ogg", ogg}}) {
    auto r = pkg->open(path);
    for (std::uint64_t off : {std::uint64_t(40000), std::uint64_t(100), std::uint64_t(data.size() - 10), std::uint64_t(0)}) {
      ASSERT_TRUE(r->seek(off)) << path;
      char buf[10];
      const auto n = r->read(buf, sizeof buf);
      EXPECT_EQ(std::string(buf, n), data.substr(off, 10)) << path << " @" << off;
    }
    EXPECT_FALSE(r->seek(data.size() + 1));
  }
}

TEST(PackageArchive, ManyThreadsReadOneArchive) {
  scratch_dir dir;
  std::map<std::string, std::string> files;
  for (int i = 0; i < 8; ++i)
    files["f" + std::to_string(i) + ".json"] = text_of(40000 + i * 977);
  write_package(dir.path / "a.package", files);
  auto pkg = package_archive::open_file(dir.path / "a.package");
  ASSERT_TRUE(pkg);
  std::atomic<int> bad{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 6; ++t)
    threads.emplace_back([&] {
      for (int round = 0; round < 10; ++round)
        for (const auto& [path, data] : files)
          if (read_all(pkg->open(path)) != data)
            ++bad;
    });
  for (auto& t : threads)
    t.join();
  EXPECT_EQ(bad.load(), 0);
}

TEST(PackageArchive, SameFileIsSharedFromCache) {
  scratch_dir dir;
  write_package(dir.path / "a.package", {{"a.txt", "a"}});
  auto first = package_archive::open_file(dir.path / "a.package");
  auto second = package_archive::open_file(dir.path / "a.package");
  EXPECT_EQ(first.get(), second.get());
}

// ── Corruption and zip-slip ──────────────────────────────────────────────────

TEST(PackageArchive, CorruptDataFailsTheCompletingRead) {
  scratch_dir dir;
  const auto data = noise_of(1000);
  write_package(dir.path / "a.package", {{"x.png", data}});
  std::uint64_t offset = 0;
  {
    auto pkg = package_archive::open_file(dir.path / "a.package");
    offset = pkg->entry("x.png")->data_offset;
  }
  {
    std::fstream f(dir.path / "a.package", std::ios::in | std::ios::out | std::ios::binary);
    f.seekp(static_cast<std::streamoff>(offset + 500));
    f.put(static_cast<char>(data[500] ^ 0x5a));
  }
  std::filesystem::last_write_time(dir.path / "a.package", std::filesystem::file_time_type::clock::now());
  auto pkg = package_archive::open_file(dir.path / "a.package");
  ASSERT_TRUE(pkg);
  EXPECT_EQ(read_all(pkg->open("x.png")).size(), 0U);
}

TEST(PackageArchive, RejectsUnsafeEntryNames) {
  scratch_dir dir;
  for (const char* bad : {"../evil.txt", "/abs.txt", "a/../../b.txt"}) {
    const auto file = dir.path / "bad.package";
    std::filesystem::remove(file);
    // miniz refuses to write such names, so write a same-length placeholder
    // and patch both copies of the name (local header, central directory).
    const std::string name = bad;
    const std::string placeholder(name.size(), 'q');
    mz_zip_archive zip{};
    ASSERT_TRUE(mz_zip_writer_init_file(&zip, file.string().c_str(), 0));
    ASSERT_TRUE(mz_zip_writer_add_mem(&zip, placeholder.c_str(), "x", 1, 0));
    ASSERT_TRUE(mz_zip_writer_finalize_archive(&zip));
    mz_zip_writer_end(&zip);
    std::string bytes = dir.read("bad.package");
    for (auto pos = bytes.find(placeholder); pos != std::string::npos; pos = bytes.find(placeholder, pos + 1))
      bytes.replace(pos, name.size(), name);
    dir.write("bad.package", bytes);
    std::string error;
    EXPECT_FALSE(package_archive::open_file(file, &error)) << bad;
    EXPECT_NE(error.find("unsafe"), std::string::npos) << error;
  }
}

TEST(PackageArchive, RejectsNonZipAndMissingFiles) {
  scratch_dir dir;
  dir.write("junk.package", "not a zip at all");
  EXPECT_FALSE(package_archive::open_file(dir.path / "junk.package"));
  EXPECT_FALSE(package_archive::open_file(dir.path / "missing.package"));
}

TEST(PackageArchive, ReadsZipsMadeByOtherTools) {
  // Python's zipfile is a common third-party writer; skip when absent.
  scratch_dir dir;
  const auto script = dir.path / "mk.py";
  dir.write("mk.py",
      "import sys, zipfile\n"
      "with zipfile.ZipFile(sys.argv[1], 'w') as z:\n"
      "    z.writestr('a/deflated.txt', 'hello ' * 1000, compress_type=zipfile.ZIP_DEFLATED)\n"
      "    z.writestr('a/stored.bin', 'raw', compress_type=zipfile.ZIP_STORED)\n");
  const auto file = dir.path / "py.package";
  const std::string cmd = "python3 \"" + script.string() + "\" \"" + file.string() + "\" > /dev/null 2>&1";
  if (std::system(cmd.c_str()) != 0)
    GTEST_SKIP() << "python3 not available";
  auto pkg = package_archive::open_file(file);
  ASSERT_TRUE(pkg);
  EXPECT_EQ(pkg->name(), "py"); // no manifest: file stem
  std::string hello;
  for (int i = 0; i < 1000; ++i)
    hello += "hello ";
  EXPECT_EQ(read_all(pkg->open("a/deflated.txt")), hello);
  EXPECT_EQ(read_all(pkg->open("a/stored.bin")), "raw");
}

// ── Writer ───────────────────────────────────────────────────────────────────

TEST(PackageWriter, RawCopyIsByteIdenticalAndNotRecompressed) {
  scratch_dir dir;
  const auto big = text_of(100 * 1024);
  write_package(dir.path / "old.package", {{"a.json", big}, {"b.png", noise_of(5000)}});
  auto old_pkg = package_archive::open_file(dir.path / "old.package");
  ASSERT_TRUE(old_pkg);
  {
    package_writer w(dir.path / "new.package");
    EXPECT_TRUE(w.copy_raw(*old_pkg, "a.json"));
    EXPECT_FALSE(w.copy_raw(*old_pkg, "missing.json"));
    w.add("c.txt", "fresh", package_compression::deflate);
    w.finish(R"({"format":1,"name":"new"})");
    w.commit();
  }
  auto new_pkg = package_archive::open_file(dir.path / "new.package");
  ASSERT_TRUE(new_pkg);
  EXPECT_EQ(new_pkg->entry("a.json")->comp_size, old_pkg->entry("a.json")->comp_size);
  EXPECT_EQ(new_pkg->entry("a.json")->crc32, old_pkg->entry("a.json")->crc32);
  EXPECT_EQ(read_all(new_pkg->open("a.json")), big);
  EXPECT_EQ(read_all(new_pkg->open("c.txt")), "fresh");
  EXPECT_FALSE(new_pkg->contains("b.png"));
}

TEST(PackageWriter, AbandonedWriteLeavesTheOldFile) {
  scratch_dir dir;
  write_package(dir.path / "a.package", {{"a.txt", "old"}});
  {
    package_writer w(dir.path / "a.package");
    w.add("a.txt", "new", package_compression::store);
    w.finish("{}");
    // destroyed without commit()
  }
  EXPECT_FALSE(std::filesystem::exists(dir.path / "a.package.tmp"));
  auto pkg = package_archive::open_file(dir.path / "a.package");
  ASSERT_TRUE(pkg);
  EXPECT_EQ(read_all(pkg->open("a.txt")), "old");
}

TEST(PackageWriter, RejectsUnsafeAndDuplicatePaths) {
  scratch_dir dir;
  package_writer w(dir.path / "a.package");
  EXPECT_THROW(w.add("../x", "x", package_compression::store), std::runtime_error);
  w.add("a.txt", "a", package_compression::store);
  EXPECT_THROW(w.add("a.txt", "b", package_compression::store), std::runtime_error);
}

TEST(PackageCompression, AutoPolicyByExtension) {
  EXPECT_EQ(auto_compression("music/theme.OGG"), package_compression::store);
  EXPECT_EQ(auto_compression("t/a.png"), package_compression::store);
  EXPECT_EQ(auto_compression("v/clip.mp4"), package_compression::store);
  EXPECT_EQ(auto_compression("scenes/a.scene"), package_compression::deflate);
  EXPECT_EQ(auto_compression("a.atlas"), package_compression::deflate);
  EXPECT_TRUE(must_store("a.webm"));
  EXPECT_FALSE(must_store("a.png"));
}
