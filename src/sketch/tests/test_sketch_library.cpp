// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/sketch/sketch_library.hpp"
#include "src/sketch/sketch_symbols.hpp"

#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace bdg::genie;

namespace {

fs::path builtin() {
  return fs::path(SKETCH_LIBRARY_DIR);
}

void write(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << text;
}

const char* kSvg = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><rect width="10" height="10" fill="#000"/></svg>)svg";

struct TempDir {
  fs::path path = fs::temp_directory_path() / ("sketch_lib_" + std::to_string(std::rand()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() { std::error_code ec; fs::remove_all(path, ec); }
};

} // namespace

// The shipped library lints clean: every symbol parses within limits, ids are
// unique, files exist, categories are filled (DESIGN 7).
TEST(SketchLibraryTest, BuiltInLibraryLints) {
  sketch_library lib;
  ASSERT_GE(lib.load({builtin()}), 40u);
  EXPECT_TRUE(lib.warnings().empty()) << lib.warnings().front();
  std::set<std::string> ids;
  for (const auto& e : lib.entries()) {
    EXPECT_TRUE(ids.insert(e.id).second) << "duplicate id " << e.id;
    EXPECT_TRUE(fs::is_regular_file(e.file)) << e.id;
    EXPECT_FALSE(e.category.empty()) << e.id;
    EXPECT_FALSE(e.description.empty()) << e.id;
    EXPECT_GT(e.default_size[0], 0.0f);
    const svg_document* doc = sketch_symbol_document(e.id);
    ASSERT_NE(doc, nullptr) << e.id << " does not parse";
    EXPECT_FALSE(doc->shapes.empty()) << e.id;
    EXPECT_TRUE(doc->warnings.empty()) << e.id;
  }
}

TEST(SketchLibraryTest, CoversTheLevelDesignBasics) {
  sketch_library lib;
  lib.load({builtin()});
  for (const char* id : {"lib:tree", "lib:wall", "lib:lake", "lib:player_spawn", "lib:enemy_spawn", "lib:goal", "lib:chest", "lib:portal"})
    EXPECT_NE(lib.find(id), nullptr) << id;
  EXPECT_GE(lib.categories().size(), 5u);
}

TEST(SketchLibraryTest, SearchRanksNameOverTagsOverDescription) {
  sketch_library lib;
  lib.load({builtin()});
  auto tree = lib.search("tree");
  ASSERT_FALSE(tree.empty());
  EXPECT_EQ(tree[0]->id, "lib:tree");
  auto none = lib.search("zzzzqq");
  EXPECT_TRUE(none.empty());
  auto cat = lib.search("", "Gameplay");
  ASSERT_FALSE(cat.empty());
  for (auto* e : cat)
    EXPECT_EQ(e->category, "Gameplay");
  EXPECT_FALSE(lib.search("spawn").empty());
  EXPECT_GT(lib.search("").size(), 40u);
}

TEST(SketchLibraryTest, ProjectEntryOverridesBuiltInAndUnmanifestedSvgsAppear) {
  TempDir proj;
  write(proj.path / "mytree.svg", kSvg);
  write(proj.path / "forest_pack" / "ancient_oak.svg", kSvg);
  write(proj.path / "manifest.json", R"({"format":1,"symbols":[{"id":"lib:tree","file":"mytree.svg","name":"My Tree","category":"Nature","tags":["custom"]}]})");
  sketch_library lib;
  lib.load({builtin(), proj.path});
  auto* tree = lib.find("lib:tree");
  ASSERT_NE(tree, nullptr);
  EXPECT_EQ(tree->name, "My Tree");
  EXPECT_EQ(fs::path(tree->file).filename(), "mytree.svg");
  auto* oak = lib.find("lib:ancient_oak");
  ASSERT_NE(oak, nullptr);
  EXPECT_EQ(oak->name, "Ancient oak");
  EXPECT_EQ(oak->category, "Forest pack");
  // The override is what a Symbol element resolves.
  ASSERT_NE(sketch_symbol_document("lib:tree"), nullptr);
}

TEST(SketchLibraryTest, MissingFileAndBadManifestWarnButDoNotFail) {
  TempDir proj;
  write(proj.path / "manifest.json", R"({"format":1,"symbols":[{"id":"lib:ghost","file":"nope.svg"}]})");
  sketch_library lib;
  lib.load({proj.path});
  EXPECT_EQ(lib.find("lib:ghost"), nullptr);
  EXPECT_FALSE(lib.warnings().empty());
  TempDir bad;
  write(bad.path / "manifest.json", "{ not json");
  write(bad.path / "a.svg", kSvg);
  sketch_library lib2;
  EXPECT_EQ(lib2.load({bad.path}), 1u); // the SVG still appears
  EXPECT_FALSE(lib2.warnings().empty());
}

TEST(SketchLibraryTest, UnknownAndTraversalSymbolIdsResolveToNothing) {
  sketch_library lib;
  lib.load({builtin()});
  EXPECT_EQ(sketch_symbol_document("lib:does_not_exist"), nullptr);
  EXPECT_EQ(sketch_symbol_document("../../secret.svg"), nullptr);
  EXPECT_EQ(sketch_symbol_document(""), nullptr);
}
