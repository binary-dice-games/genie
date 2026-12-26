// MIT License © 2026 Binary Dice Games
/// @file string_table_editor.cpp
#include "src/imgui/string_table_editor.hpp"

#ifdef WISH_IMGUI_ENABLED

#include "src/assets/asset_manager.hpp"
#include "src/baked/baked_strings.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/i18n/i18n_text.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/packaging/vfs.hpp"
#include "src/server/genie_context.hpp"

#include <i18n/translations.hpp>
#include <imgui.h>
#include <imgui_internal.h> // ImTextCharFromUtf8()

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <exception>
#include <functional>
#include <memory>
#include <set>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

bool is_index(const std::string& path) {
  return path.ends_with(".languages");
}

/// @brief A baked `.strings`; empty if it cannot be read.
baked::string_table_record baked_table(const std::filesystem::path& file) {
  const auto bytes = vfs::read_all(file);
  if (!bytes)
    return {}; // not baked yet
  try {
    return baked::decode_string_table(reinterpret_cast<const uint8_t*>(bytes->data()), bytes->size());
  } catch (const std::exception& e) {
    log_warning(kLogAssets, file.string() + ": " + e.what());
    return {};
  }
}

/// @brief The strings of @p table with their `.lang` keys.
std::map<std::string, std::string> strings_in(const baked::string_table_record& table) {
  std::map<std::string, std::string> out(table.entries.begin(), table.entries.end());
  for (const auto& [asset, replacement] : table.assets)
    out.emplace("@" + asset, replacement);
  return out;
}

/// @brief The value a `.lang` file gives @p text: unescaped and trimmed.
std::string lang_value(const std::string& text) {
  const wish::translation_map map = wish::parse_translations("K = " + text);
  const std::string* value = map.find("K");
  return value ? *value : std::string{};
}

/// @brief Whether @p key is a plural form @p language does not have, such as
///        "ITEMS.one" in Japanese.
bool is_foreign_plural(const std::string& key, const std::string& language) {
  static const std::set<std::string> kForms{"zero", "one", "two", "few", "many", "other"};
  const size_t dot = key.rfind('.');
  if (dot == std::string::npos || !kForms.count(key.substr(dot + 1)))
    return false;
  const auto own = i18n::plural_categories(language);
  return std::find(own.begin(), own.end(), key.substr(dot + 1)) == own.end();
}

/// @brief ASCII case-insensitive search.
bool contains(const std::string& text, const std::string& part) {
  const auto same = [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); };
  return std::search(text.begin(), text.end(), part.begin(), part.end(), same) != text.end();
}

int grow_string(ImGuiInputTextCallbackData* data) {
  if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
    auto& text = *static_cast<std::string*>(data->UserData);
    text.resize(static_cast<size_t>(data->BufTextLen));
    data->Buf = text.data();
  }
  return 0;
}

bool input_text(const char* label, const char* hint, std::string& text, ImGuiInputTextFlags flags = 0) {
  return ImGui::InputTextWithHint(
      label, hint, text.data(), text.capacity() + 1, flags | ImGuiInputTextFlags_CallbackResize, grow_string, &text);
}

/// @brief Whether the editor's font can show all of @p text.
bool drawable(const std::string& text) {
  ImFont* font = ImGui::GetFont();
  for (const char *c = text.c_str(), *end = c + text.size(); c < end;) {
    unsigned int code = 0;
    c += std::max(ImTextCharFromUtf8(&code, c, end), 1);
    if (!font->IsGlyphInFont(static_cast<ImWchar>(code)))
      return false;
  }
  return true;
}

/// @brief The native name of a language, or its code if that cannot be shown.
std::string language_name(const context& gs, const std::string& code) {
  if (gs.localization_manager)
    for (const auto& l : gs.localization_manager->languages())
      if (l.code == code && drawable(l.name))
        return l.name;
  return code;
}

/// @brief A square button with the trash icon.
bool remove_button(wish::imgui_renderer& r, const context& gs) {
  const float side = ImGui::GetFrameHeight();
  const bool clicked = ImGui::Button("##remove", {side, side});
  const std::string file = (gs.resource_dir / wish_icon("delete")).string();
  if (const ImTextureID icon = r.get_or_load_texture(file, gs.resource_dir, &gs.embedded_crc32s)) {
    const ImVec2 at = ImGui::GetItemRectMin(), end = ImGui::GetItemRectMax();
    const float inset = ImGui::GetStyle().FramePadding.y;
    ImGui::GetWindowDrawList()->AddImage(icon, {at.x + inset, at.y + inset}, {end.x - inset, end.y - inset}, {0, 0},
        {1, 1}, ImGui::GetColorU32(ImGuiCol_Text));
  }
  return clicked;
}

} // namespace

// ── string_table_editor ──────────────────────────────────────────────────────

void string_table_editor::show(context& gs, const std::string& path) {
  if (path != path_) {
    path_ = path;
    language_.clear();
    error.clear();
    active_key.clear();
    stale_ = true;
  }
  const uint64_t revision = gs.localization_manager ? gs.localization_manager->revision() : 0;
  if (!stale_ && revision == revision_ && stamp_of(gs) == stamp_)
    return;
  read(gs);
  revision_ = revision;
  stamp_ = stamp_of(gs);
  stale_ = false;
}

void string_table_editor::set_language(const std::string& language) {
  language_ = language;
  error.clear();
  stale_ = true;
}

string_table_editor::stamp string_table_editor::stamp_of(const context& gs) const {
  stamp out;
  const auto add = [&](const std::filesystem::path& file) {
    std::error_code ec;
    out.emplace_back(file, std::filesystem::last_write_time(file, ec));
  };
  add(gs.resource_dir / path_);
  for (const string_source& s : sources_) {
    add(s.meta);
    add(s.file);
  }
  return out;
}

void string_table_editor::read(context& gs) {
  namespace fs = std::filesystem;
  sources_ = gs.asset_manager ? string_sources_of(gs.asset_manager->source_dir(), path_)
                              : std::vector<string_source>{};
  const fs::path baked = gs.resource_dir / path_;
  const std::string own = is_index(path_) ? std::string{} : baked.stem().string();
  if (!own.empty() && std::none_of(sources_.begin(), sources_.end(), [&](const auto& s) { return s.language == own; }))
    sources_.clear(); // not made by this project

  std::set<std::string> codes;
  default_language_ = "en";
  if (!sources_.empty()) {
    default_language_ = sources_.front().default_language;
    for (const string_source& s : sources_)
      codes.insert(s.language);
  } else if (is_index(path_)) {
    try {
      const auto bytes = vfs::read_all(baked).value_or(std::string{});
      const auto index = baked::decode_language_index(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
      default_language_ = index.default_language;
      for (const auto& l : index.languages)
        codes.insert(l.code);
    } catch (const std::exception& e) {
      log_warning(kLogAssets, baked.string() + ": " + e.what());
    }
  }
  if (is_index(path_)) {
    languages_.assign(codes.begin(), codes.end());
    if (!codes.count(language_))
      language_ = default_language_;
  } else {
    languages_ = {own};
    language_ = own;
  }

  const auto strings_of = [&](const std::string& language) {
    return editable() ? read_language_strings(sources_, language).values
                      : strings_in(baked_table(baked.parent_path() / (language + ".strings")));
  };
  const auto fonts = baked_table(baked.parent_path() / (language_ + ".strings")).fonts;
  font_ = fonts.empty() ? std::string{} : fonts.front().second;
  std::map<std::string, row> rows;
  for (auto& [key, value] : strings_of(language_))
    rows[key].value = value;
  if (language_ == default_language_) {
    for (auto& [key, r] : rows)
      r.base = r.value;
  } else {
    for (auto& [key, value] : strings_of(default_language_))
      if (rows.count(key) || !is_foreign_plural(key, language_))
        rows[key].base = value;
  }
  rows_.clear();
  for (auto& [key, r] : rows) {
    r.key = key;
    rows_.push_back(std::move(r));
  }
}

void string_table_editor::set(context& gs, const std::string& key, const std::string& text) {
  if (!gs.editor_manager || !editable())
    return;
  const std::string value = lang_value(text);
  const auto it = std::find_if(rows_.begin(), rows_.end(), [&](const row& r) { return r.key == key; });
  if (it != rows_.end() && it->value.value_or(std::string{}) == value)
    return; // an untranslated string left empty stays untranslated
  gs.editor_manager->execute(gs, make_set_string_command(sources_, language_, key, value));
  stale_ = true;
}

std::string string_table_editor::add(context& gs, const std::string& key, const std::string& text) {
  if (!gs.editor_manager || !editable())
    return "This file cannot be edited.";
  if (key.empty())
    return "Type a key.";
  if (!is_valid_string_key(key))
    return "A key has no spaces, '=', ';' or '#'.";
  if (std::any_of(rows_.begin(), rows_.end(), [&](const row& r) { return r.key == key && r.value; }))
    return key + " exists already.";
  gs.editor_manager->execute(gs, make_set_string_command(sources_, language_, key, lang_value(text)));
  stale_ = true;
  return {};
}

void string_table_editor::remove(context& gs, const std::string& key, bool all_languages) {
  if (!gs.editor_manager || !editable())
    return;
  std::set<std::string> from{language_};
  if (all_languages)
    for (const string_source& s : sources_)
      from.insert(s.language);
  std::erase_if(from, [&](const std::string& l) { return !read_language_strings(sources_, l).values.count(key); });
  if (from.empty())
    return;
  const bool grouped = from.size() > 1 && gs.editor_manager->begin_group("Remove string " + key);
  for (const std::string& l : from)
    gs.editor_manager->execute(gs, make_set_string_command(sources_, l, key, std::nullopt));
  if (grouped)
    gs.editor_manager->end_group();
  stale_ = true;
}

// ── The element ──────────────────────────────────────────────────────────────

void register_string_table_editor_element() {
  auto proto = dynamic_ptr{"StringTableEditor"_rkey, {}};
  proto->addField("asset"_rkey,
      field{std::string{}, attr<DisplayName>("Asset"), attr<Description>("Path of the localization file shown."),
          attr<Category>("Data")});
  proto->addField("height"_rkey,
      field{320.0f, attr<DisplayName>("Height"), attr<Description>("Height of the table in pixels."),
          attr<Category>("Layout")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("String Table Editor"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Edits the strings of a language (Inspector)."));
  dynamic::addClass("wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "StringTableEditor"_key));
}

void render_string_table_editor(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.string_table_editor)
    gs.string_table_editor = std::make_shared<string_table_editor>();
  string_table_editor& ed = *gs.string_table_editor;
  ed.show(gs, node.get_as<std::string>("asset"_key, std::string{}));
  // Runs after the widgets: an edit changes the rows they show.
  std::function<void()> edit;

  const bool translating = ed.language() != ed.default_language();
  const std::string language = language_name(gs, ed.language());
  if (ed.languages().size() > 1) {
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##language", language.c_str())) {
      for (const std::string& code : ed.languages())
        if (ImGui::Selectable((language_name(gs, code) + "###" + code).c_str(), code == ed.language()))
          edit = [&ed, code] { ed.set_language(code); };
      ImGui::EndCombo();
    }
  }
  if (!ed.editable())
    ImGui::TextWrapped("Read-only: its .lang files are not part of this project.");

  const float missing_width = translating
      ? ImGui::CalcTextSize("Untranslated").x + ImGui::GetFrameHeight() + 2.0f * ImGui::GetStyle().ItemSpacing.x
      : 0.0f;
  ImGui::SetNextItemWidth(translating ? -missing_width : -FLT_MIN);
  input_text("##filter", "Search", ed.filter);
  if (translating) {
    ImGui::SameLine();
    ImGui::Checkbox("Untranslated", &ed.only_missing);
  }

  // The editor's font lacks some scripts: such text is shown as in the game.
  ImFont* font = nullptr;
  std::error_code ec;
  if (!ed.font().empty() && std::filesystem::exists(gs.resource_dir / ed.font(), ec)) {
    font = r.get_or_load_font((gs.resource_dir / ed.font()).string(), ImGui::GetFontSize());
    if (!font)
      gs.dirty.store(wish::kDirtySettleFrames, std::memory_order_release); // it is there a frame later
  }
  const auto input_translation = [&](const char* label, const char* hint, std::string& text,
                                     ImGuiInputTextFlags input_flags) {
    const bool in_font = font && !text.empty(); // hints are in the editor's language
    if (in_font)
      ImGui::PushFont(font, 0.0f);
    const bool entered = input_text(label, hint, text, input_flags);
    if (in_font)
      ImGui::PopFont();
    return entered;
  };

  std::vector<const string_table_editor::row*> shown;
  size_t missing = 0;
  int active = -1;
  for (const auto& row : ed.rows()) {
    missing += row.value ? 0 : 1;
    // The one being typed stays, whatever it becomes.
    const bool typing = row.key == ed.active_key;
    if (!typing && translating && ed.only_missing && row.value)
      continue;
    if (!typing && !ed.filter.empty() && !contains(row.key, ed.filter) && !contains(row.value.value_or(""), ed.filter) &&
        !contains(row.base.value_or(""), ed.filter))
      continue;
    if (typing)
      active = static_cast<int>(shown.size());
    shown.push_back(&row);
  }

  const float height = std::max(node.get_as<float>("height"_key, 320.0f), 64.0f);
  const ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
      ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
  std::string typed_key;
  if (ImGui::BeginTable("##strings", 2 + (translating ? 1 : 0) + (ed.editable() ? 1 : 0), flags, {0.0f, height})) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Key", 0, 1.0f);
    if (translating)
      ImGui::TableSetupColumn(language_name(gs, ed.default_language()).c_str(), 0, 1.0f);
    ImGui::TableSetupColumn(language.c_str(), 0, 1.4f);
    if (ed.editable())
      ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize,
          ImGui::GetFrameHeight());
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    if (active >= 0)
      clipper.IncludeItemByIndex(active); // scrolled away it would lose what is typed
    while (clipper.Step()) {
      for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
        const auto& row = *shown[static_cast<size_t>(i)];
        ImGui::PushID(row.key.c_str());
        ImGui::TableNextRow();
        const auto cell = [](const std::string& text) {
          ImGui::TableNextColumn();
          ImGui::AlignTextToFramePadding();
          ImGui::TextUnformatted(text.c_str());
          if (ImGui::CalcTextSize(text.c_str()).x > ImGui::GetContentRegionAvail().x)
            ImGui::SetItemTooltip("%s", text.c_str()); // it is cut off
        };
        cell(row.key);
        if (translating)
          cell(escape_lang_value(row.base.value_or("")));
        ImGui::TableNextColumn();
        std::string text = escape_lang_value(row.value.value_or(""));
        ImGui::SetNextItemWidth(-FLT_MIN);
        input_translation("##text", row.value ? "" : "Not translated", text,
            ed.editable() ? 0 : ImGuiInputTextFlags_ReadOnly);
        if (ImGui::IsItemActive())
          typed_key = row.key;
        if (ImGui::IsItemDeactivatedAfterEdit())
          edit = [&ed, &gs, key = row.key, text] { ed.set(gs, key, text); };
        if (ed.editable()) {
          ImGui::TableNextColumn();
          if (remove_button(r, gs))
            ImGui::OpenPopup("remove");
          ImGui::SetItemTooltip("Remove");
          if (ImGui::BeginPopup("remove")) {
            if (ImGui::MenuItem(("Remove from " + language).c_str(), nullptr, false, row.value.has_value()))
              edit = [&ed, &gs, key = row.key] { ed.remove(gs, key, false); };
            if (ImGui::MenuItem("Remove from All Languages"))
              edit = [&ed, &gs, key = row.key] { ed.remove(gs, key, true); };
            ImGui::EndPopup();
          }
        }
        ImGui::PopID();
      }
    }
    ImGui::EndTable();
  }
  ed.active_key = typed_key;

  if (translating)
    ImGui::TextDisabled("%zu strings, %zu not translated", ed.rows().size(), missing);
  else
    ImGui::TextDisabled("%zu strings", ed.rows().size());

  if (ed.editable()) {
    const float add_width = ImGui::CalcTextSize("Add").x + 2.0f * ImGui::GetStyle().FramePadding.x;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float fields = std::max(ImGui::GetContentRegionAvail().x - add_width - 2.0f * gap, 40.0f);
    ImGui::SetNextItemWidth(fields * 0.4f);
    input_text("##new_key", "New key", ed.new_key);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(fields * 0.6f);
    bool add = input_translation("##new_text", "Text", ed.new_text, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    add |= ImGui::Button("Add");
    if (add)
      edit = [&ed, &gs] {
        ed.error = ed.add(gs, ed.new_key, ed.new_text);
        if (ed.error.empty()) {
          ed.new_key.clear();
          ed.new_text.clear();
        }
      };
    if (!ed.error.empty())
      ImGui::TextColored({1.0f, 0.55f, 0.45f, 1.0f}, "%s", ed.error.c_str());
  }
  if (edit) {
    edit();
    gs.dirty.store(wish::kDirtySettleFrames, std::memory_order_release); // show its result
  }
}

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
