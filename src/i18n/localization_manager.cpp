// MIT License © 2026 Binary Dice Games
/// @file localization_manager.cpp
#include "src/i18n/localization_manager.hpp"

#include "src/events/event_manager.hpp"
#include "src/i18n/i18n_text.hpp"
#include "src/logging/genie_log.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scripting/script_attributes.hpp"

#include <SDL3/SDL_locale.h>
#include <nlohmann/json.hpp>
#include <SDL3/SDL_stdinc.h>

#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

std::shared_ptr<wish::translation_map> to_map(const baked::string_table_record& t) {
  auto map = std::make_shared<wish::translation_map>();
  for (const auto& [k, v] : t.entries)
    map->set(k, v);
  return map;
}

std::string strip_prefix(std::string_view key) {
  if (wish::is_translatable(key))
    key.remove_prefix(wish::translation_prefix.size());
  return std::string{key};
}

} // namespace

localization_manager_ptr localization_manager::instantiate(
    std::shared_ptr<file_system> files, std::shared_ptr<event_manager> events) {
  auto mgr = std::make_shared<localization_manager>(
      dynamic::instantiate("genie"_key, "__GenieLocalizationManager"_key));
  mgr->files_ = std::move(files);
  mgr->events_ = std::move(events);
  *mgr->tables_.wlock() = std::make_shared<tables>();
  return mgr;
}

localization_manager::localization_manager(dynamic&& base) : dynamic(std::move(base)) {}

void localization_manager::set_index_path(std::string path) {
  index_path_ = std::move(path);
  loaded_ = false;
}

std::shared_ptr<const localization_manager::tables> localization_manager::snapshot() const {
  if (!loaded_.load(std::memory_order_acquire)) {
    loaded_.store(true, std::memory_order_release);
    const std::string requested = (*tables_.rlock())->requested;
    auto t = load(requested);
    const bool changed = t->language != (*tables_.rlock())->language || t->has_index;
    *tables_.wlock() = t;
    if (changed)
      revision_.fetch_add(1, std::memory_order_acq_rel);
  }
  return *tables_.rlock();
}

std::string localization_manager::resolve(const tables& t, const std::string& code) const {
  if (code == i18n::kPseudoLanguage)
    return std::string{i18n::kPseudoLanguage};
  if (!t.has_index)
    return code;
  auto shipped = [&](const std::string& c) {
    for (const auto& l : t.index.languages)
      if (l.code == c)
        return true;
    return false;
  };
  if (!code.empty() && shipped(code))
    return code;
  const std::string base = i18n::base_language(code);
  if (!base.empty() && shipped(base))
    return base;
  // A region variant of the requested base (es -> es-MX) when the base is
  // not shipped itself.
  if (!base.empty())
    for (const auto& l : t.index.languages)
      if (i18n::base_language(l.code) == base)
        return l.code;
  return t.index.default_language;
}

std::shared_ptr<const localization_manager::tables> localization_manager::load(const std::string& requested) const {
  auto t = std::make_shared<tables>();
  t->requested = requested;
  t->language = requested;
  if (!files_)
    return t;
  auto read_bytes = [&](const std::string& rel) -> std::optional<std::string> {
    if (!files_->exists(rel))
      return std::nullopt;
    return files_->read_all(rel);
  };
  const auto index_bytes = read_bytes(index_path_);
  if (!index_bytes)
    return t;
  try {
    t->index = baked::decode_language_index(reinterpret_cast<const uint8_t*>(index_bytes->data()), index_bytes->size());
    t->has_index = true;
  } catch (const std::exception& e) {
    log_error(kLogAssets, std::string{"localization: "} + e.what());
    return t;
  }
  static std::atomic<bool> warned{false};
  if (!warned.exchange(true))
    for (const std::string& w : t->index.warnings)
      log_warning(kLogAssets, "localization: " + w);
  t->language = resolve(*t, requested);

  const std::string dir = index_path_.substr(0, index_path_.rfind('/') + 1);
  auto read_table = [&](const std::string& lang) -> std::optional<baked::string_table_record> {
    const auto bytes = read_bytes(dir + lang + ".strings");
    if (!bytes) {
      log_error(kLogAssets, "localization: no table for language \"" + lang + "\" (" + dir + lang + ".strings)");
      return std::nullopt;
    }
    try {
      return baked::decode_string_table(reinterpret_cast<const uint8_t*>(bytes->data()), bytes->size());
    } catch (const std::exception& e) {
      log_error(kLogAssets, std::string{"localization: "} + e.what());
      return std::nullopt;
    }
  };
  std::shared_ptr<wish::translation_map> fallback;
  if (auto def = read_table(t->index.default_language))
    fallback = to_map(*def);
  else
    fallback = std::make_shared<wish::translation_map>();
  t->fallback = fallback;
  if (t->language == t->index.default_language || t->language == i18n::kPseudoLanguage) {
    t->current = fallback;
  } else if (auto table = read_table(t->language)) {
    auto map = to_map(*table);
    map->set_fallback(fallback);
    t->current = map;
    for (auto& [k, v] : table->fonts)
      t->fonts[k] = v;
    for (auto& [k, v] : table->assets)
      t->assets[k] = v;
  } else {
    t->current = fallback;
  }
  return t;
}

void localization_manager::reload() {
  loaded_ = false;
  snapshot();
}

void localization_manager::poll() {
  if (!files_)
    return;
  const auto t = *tables_.rlock();
  if (t->has_index && loaded_.load(std::memory_order_acquire))
    return;
  const size_t mounts = files_->mounted().size();
  if (mounts == mounts_seen_)
    return;
  mounts_seen_ = mounts;
  const std::string before = t->language;
  reload();
  const auto after = *tables_.rlock();
  if (after->has_index)
    publish(after->language);
}

std::string localization_manager::language() const {
  return snapshot()->language;
}

std::string localization_manager::requested_language() const {
  return snapshot()->requested;
}

std::string localization_manager::default_language() const {
  const auto t = snapshot();
  return t->has_index ? t->index.default_language : std::string{"en"};
}

std::vector<baked::language_entry> localization_manager::languages() const {
  return snapshot()->index.languages;
}

void localization_manager::set_language(const std::string& code) {
  if (!wish::is_valid_language_code(code))
    throw std::invalid_argument("invalid language code \"" + code + "\"");
  snapshot(); // finish a pending first load
  auto t = load(code);
  const std::string language = t->language;
  *tables_.wlock() = std::move(t);
  loaded_ = true;
  revision_.fetch_add(1, std::memory_order_acq_rel);
  publish(language);
  if (on_chosen_)
    on_chosen_(code);
}

void localization_manager::set_saved_language(std::function<std::string()> saved) {
  saved_language_ = std::move(saved);
}

void localization_manager::set_on_language_chosen(std::function<void(const std::string&)> chosen) {
  on_chosen_ = std::move(chosen);
}

std::vector<std::string> localization_manager::system_languages() {
  std::vector<std::string> out;
  int count = 0;
  SDL_Locale** locales = SDL_GetPreferredLocales(&count);
  if (!locales)
    return out;
  for (int i = 0; i < count && locales[i]; ++i) {
    if (!locales[i]->language)
      continue;
    std::string code = locales[i]->language;
    if (locales[i]->country)
      code += std::string{"-"} + locales[i]->country;
    if (wish::is_valid_language_code(code))
      out.push_back(std::move(code));
  }
  SDL_free(static_cast<void*>(locales));
  return out;
}

void localization_manager::startup_language(const std::string& requested) {
  if (!requested.empty()) {
    set_language(requested);
    return;
  }
  if (saved_language_) {
    const std::string saved = saved_language_();
    if (!saved.empty() && wish::is_valid_language_code(saved)) {
      set_language(saved);
      return;
    }
  }
  const auto t = snapshot();
  for (const std::string& code : system_languages()) {
    for (const auto& l : t->index.languages) {
      if (l.code == code || l.code == i18n::base_language(code)) {
        // Not saved: the player did not choose it.
        auto chosen = std::move(on_chosen_);
        set_language(code);
        on_chosen_ = std::move(chosen);
        return;
      }
    }
  }
  auto chosen = std::move(on_chosen_);
  set_language(std::string{});
  on_chosen_ = std::move(chosen);
}

void localization_manager::publish(const std::string& language) {
  if (!events_)
    return;
  auto params = std::make_shared<dynamic>();
  (*params)["language"_rkey] = language;
  events_->send("language_changed"_key, key_t{0U}, dynamic_ptr{params});
}

uint64_t localization_manager::revision() const {
  snapshot();
  return revision_.load(std::memory_order_acquire);
}

std::string localization_manager::lookup(const tables& t, std::string_view key) const {
  const std::string k = strip_prefix(key);
  const std::string* found = t.current ? t.current->find(k) : nullptr;
  if (!found)
    return k; // the bare key shows the gap, as in wish
  if (t.language == i18n::kPseudoLanguage)
    return i18n::pseudo_localize(*found);
  return *found;
}

bool localization_manager::has_key(std::string_view key) const {
  const auto t = snapshot();
  return t->current && t->current->find(strip_prefix(key)) != nullptr;
}

std::string localization_manager::translate(std::string_view text, const std::vector<std::string>& args) const {
  const auto t = snapshot();
  if (!wish::is_translatable(text))
    return args.empty() ? std::string{text} : i18n::format_message(t->language, text, args);
  // A make_message() string: key and arguments.
  std::vector<std::string> all;
  std::string_view key = text;
  if (const size_t sep = text.find(wish::message_arg_separator); sep != std::string_view::npos) {
    key = text.substr(0, sep);
    std::string_view rest = text.substr(sep + 1);
    while (true) {
      const size_t next = rest.find(wish::message_arg_separator);
      all.emplace_back(rest.substr(0, next));
      if (next == std::string_view::npos)
        break;
      rest.remove_prefix(next + 1);
    }
  }
  all.insert(all.end(), args.begin(), args.end());
  const std::string pattern = lookup(*t, key);
  if (all.empty())
    return pattern;
  for (std::string& a : all)
    if (wish::is_translatable(a))
      a = lookup(*t, a);
  return i18n::format_message(t->language, pattern, all);
}

std::string localization_manager::translate_plural(
    std::string_view key, int64_t count, const std::vector<std::string>& args) const {
  const auto t = snapshot();
  const std::string base = strip_prefix(key);
  const std::string lang = t->language == i18n::kPseudoLanguage ? default_language() : t->language;
  std::string chosen = base + "." + i18n::plural_category(lang, count);
  if (!t->current || !t->current->find(chosen)) {
    chosen = base + ".other";
    if (!t->current || !t->current->find(chosen))
      chosen = base;
  }
  std::vector<std::string> a = args.empty() ? std::vector<std::string>{std::to_string(count)} : args;
  return translate("$$" + chosen, a);
}

std::string localization_manager::resolve_font(const std::string& name) const {
  const auto t = snapshot();
  auto it = t->fonts.find(name);
  return it == t->fonts.end() ? name : it->second;
}

bool localization_manager::has_asset_overrides() const {
  return !snapshot()->assets.empty();
}

void localize_mesh_images(scene& sc, const localization_manager& l10n) {
  const bool overrides = l10n.has_asset_overrides();
  sc.for_each_component<sprite_component>("SpriteComponent"_key, [&](layer&, object&, sprite_component& mesh) {
    if (!overrides) {
      if (mesh.localized_image())
        mesh.set_localized_image(std::nullopt);
      return;
    }
    const std::string& image = mesh.image();
    if (image.empty()) {
      if (mesh.localized_image())
        mesh.set_localized_image(std::nullopt);
      return;
    }
    std::string localized = l10n.resolve_asset(image);
    if (localized == image)
      mesh.set_localized_image(std::nullopt);
    else
      mesh.set_localized_image(std::move(localized));
  });
}

std::string localization_manager::resolve_asset(const std::string& path) const {
  const auto t = snapshot();
  if (t->assets.empty())
    return path;
  if (auto it = t->assets.find(path); it != t->assets.end())
    return it->second;
  const size_t hash = path.find('#');
  if (hash != std::string::npos) {
    if (auto it = t->assets.find(path.substr(0, hash)); it != t->assets.end())
      return it->second + path.substr(hash);
  }
  return path;
}

// ── Registration ─────────────────────────────────────────────────────────────

void register_localization_manager() {
  auto proto = dynamic_ptr{"__GenieLocalizationManager"_rkey, {}};
  // "args": a list of strings (RMI), or one string with the arguments
  // separated by U+001F (scripts: the bridge passes only numeric lists).
  auto string_list = [](const dynamic& p, key_t key) {
    std::vector<std::string> out;
    if (const auto* joined = p.findField<std::string>(key)) {
      if (joined->empty())
        return out;
      size_t start = 0;
      while (true) {
        const size_t sep = joined->find('\x1f', start);
        out.push_back(joined->substr(start, sep == std::string::npos ? std::string::npos : sep - start));
        if (sep == std::string::npos)
          break;
        start = sep + 1;
      }
      return out;
    }
    if (const auto* list = p.findField<dynamic_ptr>(key); list && *list) {
      for (size_t i = 0; i < (*list)->size(); ++i) {
        const field& f = (**list)[i];
        out.push_back(f.is<std::string>() ? f.as<std::string>() : f.get_as<std::string>());
      }
    }
    return out;
  };
  proto->addMethod("language"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["value"_key] = static_cast<localization_manager&>(self).language();
               return result;
             },
          attr<DisplayName>("language"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("The language in use (a shipped language code, or \"qps\").")});
  proto->addMethod("set_language"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               static_cast<localization_manager&>(self).set_language(p.get_as<std::string>("language"_key, std::string{}));
               return dynamic{};
             },
          attr<DisplayName>("set_language"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"language:str"}),
          attr<Description>("Switch the game language; text on screen updates on the next frame. Params: "
                            "\"language\" (code such as \"es\" or \"pt-BR\"; empty = project default).")});
  proto->addMethod("startup_language"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               static_cast<localization_manager&>(self).startup_language(
                   p.get_as<std::string>("language"_key, std::string{}));
               return dynamic{};
             },
          attr<DisplayName>("startup_language"),
          attr<Description>("Choose the startup language: \"language\" if not empty, else the saved choice, "
                            "else the system language, else the project default.")});
  proto->addMethod("translate"_rkey,
      method{[string_list](dynamic& self, const dynamic& p) -> dynamic {
               dynamic result;
               result["value"_key] = static_cast<localization_manager&>(self).translate(
                   p.get_as<std::string>("text"_key, std::string{}), string_list(p, "args"_key));
               return result;
             },
          attr<DisplayName>("translate"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"text:str", "args:str"}),
          attr<Description>("Translate a \"$$KEY\" (plain text is returned as it is), formatting {0}, {1:n}, "
                            "{2:p} with \"args\".")});
  proto->addMethod("translate_plural"_rkey,
      method{[string_list](dynamic& self, const dynamic& p) -> dynamic {
               dynamic result;
               result["value"_key] = static_cast<localization_manager&>(self).translate_plural(
                   p.get_as<std::string>("key"_key, std::string{}),
                   static_cast<int64_t>(p.get_as<int32_t>("count"_key, 0)), string_list(p, "args"_key));
               return result;
             },
          attr<DisplayName>("translate_plural"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"key:str", "count:int", "args:str"}),
          attr<Description>("Translate plural key \"key\" (KEY.one, KEY.few, KEY.other...) for \"count\".")});
  proto->addMethod("languages"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic out;
               size_t i = 0;
               for (const auto& l : static_cast<localization_manager&>(self).languages()) {
                 auto entry = std::make_shared<dynamic>();
                 (*entry)["code"_rkey] = l.code;
                 (*entry)["name"_rkey] = l.name;
                 out[key_t{static_cast<hash_t>(i++)}] = dynamic_ptr{entry};
               }
               return out;
             },
          attr<DisplayName>("languages"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("The shipped languages as a list of {code, name} (native names), default first.")});
  proto->addMethod("languages_json"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               nlohmann::json rows = nlohmann::json::array();
               for (const auto& l : static_cast<localization_manager&>(self).languages())
                 rows.push_back({{"code", l.code}, {"name", l.name}});
               dynamic result;
               result["value"_key] = rows.dump();
               return result;
             },
          attr<DisplayName>("languages_json"), attr<Scriptable>(),
          attr<Description>("languages() as JSON text, for genie.i18n.languages().")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Localization Manager"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Per-session game language and string tables (wish .lang format, baked by the strings toolchain)."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
