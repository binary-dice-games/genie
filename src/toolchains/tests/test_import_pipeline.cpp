// MIT License © 2026 Binary Dice Games
/// @file test_import_pipeline.cpp
/// @brief The import phase of `asset_processor`, with a fake importer script
///        (spec/65_import_pipeline/DESIGN.md sections 4, 6 and 8).
#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/importer.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <map>

namespace bdg::genie::toolchains {
namespace {

namespace fs = std::filesystem;
using test::read_file;
using test::write_file;

/// Reads a source made of lines: `asset <folder> <name> <text>` writes an
/// asset, `read <file>` another file beside it, `fail` and `missing` end it.
constexpr const char* kFakeImporter = R"(
import json, os, sys
with open(sys.argv[2], encoding="utf-8") as f:
    request = json.load(f)
inputs = []
def write(path, text):
    path = os.path.join(request["assets"], path)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
def run(path):
    inputs.append(path)
    with open(path, encoding="utf-8") as f:
        lines = f.read().splitlines()
    for line in lines:
        words = line.split()
        if words[0] == "asset":
            _, folder, name, text = words
            name = name.replace("*", request["name"])
            write(f"{folder}/{name}.txt", text + request["options"].get("suffix", ""))
            write(f"{folder}/{name}.meta", json.dumps(
                {"toolchain": "fake", "sources": [{"role": "a", "path": name + ".txt"}]}))
        elif words[0] == "read":
            run(os.path.join(os.path.dirname(path), words[1]))
        elif words[0] == "fail":
            print("error: bad art")
            sys.exit(1)
        elif words[0] == "missing":
            print("error: no module")
            sys.exit(3)
for source in request["sources"]:
    run(source)
print("imported by the fake")
with open(request["report"], "w", encoding="utf-8") as f:
    json.dump({"inputs": inputs}, f)
)";

/// Notes the baked files and what else was there at that moment.
class spy_toolchain : public test::fake_toolchain {
 public:
  explicit spy_toolchain(fs::path watched) : watched_(std::move(watched)) {}
  bool process(const toolchain_input& input, std::vector<fs::path>& outputs, std::string& error) const override {
    if (!fs::exists(watched_))
      early_ = true;
    return fake_toolchain::process(input, outputs, error);
  }
  bool ran_early() const { return early_; }

 private:
  fs::path watched_;
  mutable std::atomic<bool> early_{false};
};

class ImportPipelineTest : public ::testing::Test {
 protected:
  void SetUp() override {
    static const std::string python = find_python("");
    if (python.empty())
      GTEST_SKIP() << "no Python";
    write_file(root / "importers/fake.py", kFakeImporter);
    set_version(1);
    registry.register_toolchain(fake);
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(root, ec);
  }

  void set_version(int version) {
    write_file(root / "importers/importers.json",
        R"({"importers":[{"name":"fake","script":"fake.py","version":)" + std::to_string(version) + "}]}");
  }

  void add_import(const std::string& owner, const std::string& source, const std::string& options = "{}") {
    write_file(assets / owner, R"({"import":{"importer":"fake","sources":["../../art/)" + source + R"("],"options":)" +
            options + "}}");
  }

  asset_processor_options options() {
    asset_processor_options o;
    o.assets_dir = assets;
    o.output_dir = root / "resources";
    o.worker_count = 2;
    o.imports.mode = import_mode::run;
    o.imports.importers_dir = root / "importers";
    return o;
  }

  struct outcome {
    int imported = 0, baked = 0;
    std::string errors, warnings;
  };
  outcome run(const asset_processor_options& o) {
    outcome out;
    for (const auto& r : asset_processor{o, registry}.run()) {
      (r.is_import ? out.imported : out.baked) += r.processed;
      out.errors += r.error;
      for (const auto& w : r.warnings)
        out.warnings += w;
    }
    return out;
  }
  outcome run() { return run(options()); }

  // Spaces: every command line has to survive them.
  fs::path root = test::make_temp_dir("import pipeline's");
  fs::path assets = root / "assets";
  std::shared_ptr<test::fake_toolchain> fake = std::make_shared<test::fake_toolchain>();
  toolchain_registry registry;
};

// ── Order and dependencies ───────────────────────────────────────────────────

TEST_F(ImportPipelineTest, OneImportMakesSeveralAssetsBakedInTheSameRun) {
  write_file(root / "art/hero.txt", "asset textures * 1\nasset prefabs * 1\n");
  add_import("textures/hero.meta", "hero.txt");
  const auto first = run();
  EXPECT_EQ(first.errors, "");
  EXPECT_EQ(first.imported, 1);
  EXPECT_EQ(first.baked, 2);
  EXPECT_TRUE(fs::exists(root / "resources/prefabs/hero.fake"));
  EXPECT_TRUE(fs::exists(assets / "textures/hero.import.lock"));
  EXPECT_FALSE(fs::exists(root / "resources/.genie_import"));
  EXPECT_NE(read_file(assets / "textures/hero.meta").find("\"import\""), std::string::npos);

  const auto second = run();
  EXPECT_EQ(second.imported + second.baked, 0);

  write_file(root / "art/hero.txt", "asset textures * 1\nasset prefabs * 2\n");
  const auto third = run();
  EXPECT_EQ(third.imported, 1);
  EXPECT_EQ(third.baked, 1); // the texture came out the same
}

TEST_F(ImportPipelineTest, NoToolchainStartsBeforeTheLastImport) {
  // The last owner sorts after everything it and the others generate.
  write_file(root / "art/a.txt", "asset aaa * 1\n");
  write_file(root / "art/z.txt", "asset aaa * 1\nasset bbb last 1\n");
  add_import("imports/a.meta", "a.txt");
  add_import("zzz/z.meta", "z.txt");
  write_file(assets / "aaa/plain.txt", "x");
  write_file(assets / "aaa/plain.meta", R"({"toolchain":"fake","sources":[{"role":"a","path":"plain.txt"}]})");
  auto spy = std::make_shared<spy_toolchain>(assets / "bbb/last.txt");
  registry.register_toolchain(spy);
  const auto out = run();
  EXPECT_EQ(out.errors, "");
  EXPECT_EQ(out.imported, 2);
  EXPECT_EQ(out.baked, 4);
  EXPECT_FALSE(spy->ran_early());
}

TEST_F(ImportPipelineTest, AFileOnlyTheImporterKnowsOf) {
  write_file(root / "art/hero.txt", "read more/part.txt\n");
  write_file(root / "art/more/part.txt", "asset textures * 1\n");
  add_import("textures/hero.meta", "hero.txt");
  EXPECT_EQ(run().imported, 1);
  EXPECT_EQ(run().imported, 0);
  write_file(root / "art/more/part.txt", "asset textures * 2\n");
  EXPECT_EQ(run().imported, 1);
  EXPECT_EQ(read_file(assets / "textures/hero.txt"), "2");
}

TEST_F(ImportPipelineTest, WhatDoesNotImportAgain) {
  write_file(root / "art/hero.txt", "asset textures * 1\n");
  add_import("textures/hero.meta", "hero.txt");
  run();
  auto forced = options();
  forced.force = true;
  EXPECT_EQ(run(forced).imported, 0);
  fs::remove_all(root / "resources"); // a fresh clone: other times, no caches
  fs::last_write_time(root / "art/hero.txt", fs::file_time_type::clock::now() + std::chrono::hours(1));
  EXPECT_EQ(run().imported, 0);
  EXPECT_TRUE(fs::exists(root / "resources/textures/hero.fake"));
}

TEST_F(ImportPipelineTest, OptionsVersionAndMissingFilesImportAgain) {
  write_file(root / "art/hero.txt", "asset textures * 1\n");
  add_import("textures/hero.meta", "hero.txt");
  run();
  set_version(2);
  EXPECT_EQ(run().imported, 1);
  fs::remove(assets / "textures/hero.txt");
  EXPECT_EQ(run().imported, 1);
  std::string meta = read_file(assets / "textures/hero.meta");
  meta.replace(meta.find("\"options\": {}"), 13, "\"options\": {\"suffix\": \"!\"}");
  write_file(assets / "textures/hero.meta", meta);
  EXPECT_EQ(run().imported, 1);
  EXPECT_EQ(read_file(assets / "textures/hero.txt"), "1!");
}

// ── Failures ─────────────────────────────────────────────────────────────────

TEST_F(ImportPipelineTest, AFailedImportChangesNothingAndTheRestBakes) {
  write_file(root / "art/hero.txt", "asset textures * 1\n");
  write_file(root / "art/orb.txt", "asset textures * 1\n");
  add_import("textures/hero.meta", "hero.txt");
  add_import("textures/orb.meta", "orb.txt");
  run();
  const std::string lock = read_file(assets / "textures/hero.import.lock");
  write_file(root / "art/hero.txt", "asset textures * 2\nfail\n");
  write_file(root / "art/orb.txt", "asset textures * 2\n");
  const auto out = run();
  EXPECT_NE(out.errors.find("bad art"), std::string::npos) << out.errors;
  EXPECT_EQ(read_file(assets / "textures/hero.txt"), "1");
  EXPECT_EQ(read_file(assets / "textures/hero.import.lock"), lock);
  EXPECT_EQ(out.baked, 1);
}

TEST_F(ImportPipelineTest, MistakesAreErrors) {
  write_file(root / "art/hero.txt", "asset textures * 1\n");
  add_import("textures/hero.meta", "none.txt");
  EXPECT_NE(run().errors.find("missing import source"), std::string::npos);
  add_import("textures/hero.meta", "../../outside.txt");
  EXPECT_NE(run().errors.find("outside the project"), std::string::npos);
  write_file(assets / "textures/hero.meta", R"({"import":{"importer":"x","sources":["../../art/hero.txt"]}})");
  EXPECT_NE(run().errors.find("unknown importer"), std::string::npos);
  write_file(assets / "textures/hero.meta", R"({"import":{"importer":"fake"}})");
  EXPECT_NE(run().errors.find("sources"), std::string::npos); // reported once, by the bake
}

TEST_F(ImportPipelineTest, ImportsMayNotDependOnEachOther) {
  write_file(root / "art/a.txt", "asset textures same 1\n");
  write_file(root / "art/b.txt", "asset textures same 2\n");
  add_import("x/a.meta", "a.txt");
  add_import("x/b.meta", "b.txt");
  EXPECT_NE(run().errors.find("belongs to the import of x/a.meta"), std::string::npos);
  EXPECT_EQ(read_file(assets / "textures/same.txt"), "1");
  write_file(root / "art/b.txt", "asset textures other 1\nread ../assets/textures/same.txt\n");
  EXPECT_NE(run().errors.find("generated by one import and read by another"), std::string::npos);
  EXPECT_FALSE(fs::exists(assets / "textures/other.txt"));
}

TEST_F(ImportPipelineTest, AnUpToDateImportNeedsNeitherToolsNorArt) {
  write_file(root / "art/hero.txt", "asset textures * 1\n");
  add_import("textures/hero.meta", "hero.txt");
  run();
  auto bare = options();
  bare.imports.python = "no-such-python";
  bare.imports.importers_dir.clear();
  auto out = run(bare);
  EXPECT_EQ(out.errors + out.warnings, "");

  // Stale, but what it wrote is there: a warning, and it still bakes.
  write_file(root / "art/hero.txt", "asset textures * 2\n");
  out = run(bare);
  EXPECT_EQ(out.errors, "");
  EXPECT_NE(out.warnings.find("out of date"), std::string::npos);
  bare.imports.importers_dir = root / "importers";
  EXPECT_NE(run(bare).warnings.find("Python"), std::string::npos);
  write_file(root / "art/hero.txt", "missing\n");
  EXPECT_NE(run().warnings.find("no module"), std::string::npos);
  fs::remove(root / "art/hero.txt");
  out = run();
  EXPECT_EQ(out.errors, "");
  EXPECT_NE(out.warnings.find("hero.txt is missing"), std::string::npos);

  fs::remove(assets / "textures/hero.txt");
  EXPECT_NE(run().errors.find("cannot import"), std::string::npos);
}

TEST_F(ImportPipelineTest, HandEditsAreKept) {
  write_file(root / "art/hero.txt", "asset textures * 1\n");
  add_import("textures/hero.meta", "hero.txt");
  run();
  write_file(assets / "textures/hero.txt", "mine");
  write_file(root / "art/hero.txt", "asset textures * 2\n");
  const auto out = run();
  EXPECT_NE(out.errors.find("textures/hero.txt"), std::string::npos);
  EXPECT_EQ(read_file(assets / "textures/hero.txt"), "mine");
  auto overwrite = options();
  overwrite.imports.overwrite_edits = true;
  EXPECT_EQ(run(overwrite).errors, "");
  EXPECT_EQ(read_file(assets / "textures/hero.txt"), "2");
}

// ── Modes and filters ────────────────────────────────────────────────────────

TEST_F(ImportPipelineTest, Modes) {
  write_file(root / "art/hero.txt", "asset textures * 1\n");
  add_import("textures/hero.meta", "hero.txt");
  auto o = options();
  o.imports.mode = import_mode::off;
  EXPECT_TRUE(asset_processor(o, registry).run().empty());
  o.imports.mode = import_mode::skip;
  auto out = run(o);
  EXPECT_EQ(out.imported, 0);
  EXPECT_EQ(out.errors, "");
  EXPECT_NE(out.warnings.find("never imported"), std::string::npos);
  o.imports.mode = import_mode::check;
  EXPECT_NE(run(o).errors.find("never imported"), std::string::npos);
  run();
  EXPECT_EQ(run(o).errors, "");
  o = options();
  o.imports.force = true;
  EXPECT_EQ(run(o).imported, 1);
}

TEST_F(ImportPipelineTest, AssetsWaitForASkippedImport) {
  write_file(root / "art/hero.txt", "asset textures * 1\nasset prefabs * 1\n");
  const std::string toolchain = R"("toolchain":"fake","sources":[{"role":"a","path":"hero.txt"}]})";
  write_file(assets / "textures/hero.meta",
      R"({"import":{"importer":"fake","sources":["../../art/hero.txt"],"options":{}},)" + toolchain);
  auto skip = options();
  skip.imports.mode = import_mode::skip;
  const auto waiting = [&] {
    int count = 0;
    for (const auto& r : asset_processor{skip, registry}.run()) {
      EXPECT_TRUE(r.success) << r.error;
      count += r.waiting;
    }
    return count;
  };
  EXPECT_EQ(waiting(), 1) << "it was never imported";
  EXPECT_EQ(run().errors, "");
  EXPECT_EQ(waiting(), 0);
  fs::remove(assets / "textures/hero.txt");
  fs::remove(assets / "prefabs/hero.txt");
  EXPECT_EQ(waiting(), 2) << "its owner and what else it makes";

  // No import makes this one's source.
  write_file(assets / "textures/other.meta", "{" + toolchain);
  EXPECT_NE(run(skip).errors.find("other.meta: missing source file"), std::string::npos);
}

TEST_F(ImportPipelineTest, FiltersSelectAnImportByWhatItGenerates) {
  write_file(root / "art/hero.txt", "asset textures * 1\nasset prefabs * 1\n");
  write_file(root / "art/orb.txt", "asset effects * 1\n");
  add_import("textures/hero.meta", "hero.txt");
  add_import("textures/orb.meta", "orb.txt");
  auto o = options();
  o.only_meta = assets / "textures/hero.meta";
  auto out = run(o);
  EXPECT_EQ(out.imported, 1);
  EXPECT_EQ(out.baked, 2); // all it generated
  o.only_meta.clear();
  o.only_dir = "effects"; // generated by nothing yet
  EXPECT_EQ(run(o).imported, 0);
  EXPECT_EQ(run().imported, 1);

  write_file(root / "art/hero.txt", "asset textures * 2\nasset prefabs * 2\n");
  write_file(root / "art/orb.txt", "asset effects * 2\n");
  o.only_dir = "prefabs";
  out = run(o);
  EXPECT_EQ(out.imported, 1);
  EXPECT_EQ(out.baked, 2);
  o.only_dir.clear();
  o.only_toolchain = "fake";
  EXPECT_EQ(run(o).imported, 1); // the other one
}

// ── What the editor asks ─────────────────────────────────────────────────────

TEST_F(ImportPipelineTest, OwnerStatusAndDetach) {
  write_file(root / "art/hero.txt", "asset textures * 1\nasset prefabs * 1\n");
  add_import("textures/hero.meta", "hero.txt");
  add_import("imports/only.meta", "hero.txt");
  EXPECT_EQ(find_imports(assets).size(), 2u);
  fs::remove(assets / "imports/only.meta");
  run();
  const auto entry = find_import_of(assets, "prefabs/hero.meta");
  ASSERT_TRUE(entry);
  EXPECT_EQ(entry->owner, "textures/hero.meta");
  EXPECT_FALSE(find_import_of(assets, "prefabs/other.meta"));
  const auto o = options();
  EXPECT_FALSE(import_status(*entry, assets, o.output_dir, o.imports).stale);
  write_file(root / "art/hero.txt", "asset textures * 2\n");
  EXPECT_TRUE(import_status(*entry, assets, o.output_dir, o.imports).stale);

  std::string error;
  EXPECT_FALSE(detach_import(assets, "prefabs/hero.meta", error));
  ASSERT_TRUE(detach_import(assets, "textures/hero.meta", error)) << error;
  EXPECT_FALSE(fs::exists(assets / "textures/hero.import.lock"));
  EXPECT_FALSE(find_import_of(assets, "prefabs/hero.meta"));
  EXPECT_EQ(run().imported, 0);
  EXPECT_TRUE(fs::exists(assets / "textures/hero.meta"));
}

TEST(ImporterRegistryTest, ThisSourceTreesImporters) {
  const auto importers = read_importers(find_importers_dir({}));
  ASSERT_TRUE(importers);
  for (const char* name : {"aseprite", "glb", "tiled"}) {
    ASSERT_TRUE(importers->count(name)) << name;
    EXPECT_TRUE(fs::exists(importers->at(name).script));
  }
  EXPECT_FALSE(read_importers({}));
}

// ── External folders ─────────────────────────────────────────────────────────

TEST_F(ImportPipelineTest, AnImportInAnExternalFolderStaysInIt) {
  const fs::path shared = root / "library/assets";
  write_file(shared / "art/hero.txt", "asset textures * 1\n");
  write_file(shared / "textures/hero.meta", R"({"import":{"importer":"fake","sources":["../art/hero.txt"]}})");
  fs::create_directories(assets);
  auto o = options();
  o.folders = {{"common", shared}};
  const auto first = run(o);
  EXPECT_EQ(first.errors, "");
  EXPECT_EQ(first.imported, 1);
  EXPECT_EQ(first.baked, 1);
  EXPECT_TRUE(fs::exists(shared / "textures/hero.txt"));
  EXPECT_TRUE(fs::exists(root / "resources/common/textures/hero.fake"));
  // Relative to the folder, so every project sharing it reads the same lock.
  EXPECT_NE(read_file(shared / "textures/hero.import.lock").find("art/hero.txt"), std::string::npos);
  EXPECT_EQ(read_file(shared / "textures/hero.import.lock").find("library"), std::string::npos);
  EXPECT_EQ(run(o).imported, 0);

  const bdg::genie::source_tree tree{assets, o.folders};
  const auto entry = find_import_of(tree, "common/textures/hero.meta");
  ASSERT_TRUE(entry);
  EXPECT_EQ(entry->owner, "common/textures/hero.meta");
  EXPECT_FALSE(import_status(*entry, tree, o.output_dir, o.imports).stale);
  std::string error;
  EXPECT_TRUE(detach_import(tree, entry->owner, error)) << error;
  EXPECT_TRUE(find_imports(tree).empty());
}

} // namespace
} // namespace bdg::genie::toolchains
