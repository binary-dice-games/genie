// MIT License © 2026 Binary Dice Games
/// @file baked_strings.cpp
#include "src/baked/baked_strings.hpp"
#include "src/baked/baked_tree.hpp"

namespace bdg::genie::baked {

using namespace bdg::bison;

namespace {

constexpr format kStringTableFormat{{'G', 'S', 'T', 'R'}, kStringsFormatVersion, "string table"};
constexpr format kLanguageIndexFormat{{'G', 'L', 'N', 'G'}, kStringsFormatVersion, "language index"};

using pairs = std::vector<std::pair<std::string, std::string>>;

dynamic_ptr make_pairs(const pairs& items) {
  return make_list(items, [](const std::pair<std::string, std::string>& p) {
    auto n = node();
    (*n)[key_t{"k"}] = p.first;
    (*n)[key_t{"v"}] = p.second;
    return n;
  });
}

pairs read_pairs(const dynamic& d, const char* name) {
  pairs out;
  read_list(d, name, [&](const dynamic& n) { out.emplace_back(get<std::string>(n, "k"), get<std::string>(n, "v")); });
  return out;
}

} // namespace

std::vector<uint8_t> encode_string_table(const string_table_record& table) {
  auto root = node();
  (*root)[key_t{"language"}] = table.language;
  (*root)[key_t{"direction"}] = table.direction;
  (*root)[key_t{"entries"}] = make_pairs(table.entries);
  (*root)[key_t{"fonts"}] = make_pairs(table.fonts);
  (*root)[key_t{"assets"}] = make_pairs(table.assets);
  return write(kStringTableFormat, *root);
}

string_table_record decode_string_table(const uint8_t* bytes, size_t size) {
  return decode(kStringTableFormat, bytes, size, [](const dynamic& root) {
    string_table_record t;
    t.language = get<std::string>(root, "language");
    t.direction = get<std::string>(root, "direction");
    t.entries = read_pairs(root, "entries");
    t.fonts = read_pairs(root, "fonts");
    t.assets = read_pairs(root, "assets");
    return t;
  });
}

std::vector<uint8_t> encode_language_index(const language_index_record& index) {
  auto root = node();
  (*root)[key_t{"default_language"}] = index.default_language;
  (*root)[key_t{"languages"}] = make_list(index.languages, [](const language_entry& l) {
    auto n = node();
    (*n)[key_t{"code"}] = l.code;
    (*n)[key_t{"name"}] = l.name;
    return n;
  });
  (*root)[key_t{"warnings"}] = make_string_list(index.warnings);
  return write(kLanguageIndexFormat, *root);
}

language_index_record decode_language_index(const uint8_t* bytes, size_t size) {
  return decode(kLanguageIndexFormat, bytes, size, [](const dynamic& root) {
    language_index_record r;
    r.default_language = get<std::string>(root, "default_language");
    read_list(root, "languages", [&](const dynamic& n) {
      r.languages.push_back({get<std::string>(n, "code"), get<std::string>(n, "name")});
    });
    r.warnings = read_string_list(root, "warnings");
    return r;
  });
}

} // namespace bdg::genie::baked
