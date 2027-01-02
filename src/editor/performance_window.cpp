// MIT License © 2026 Binary Dice Games
/// @file performance_window.cpp
/// @brief Implementation of the performance panel.

#include "src/imgui/ui_scale.hpp"
#include "src/editor/performance_window.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/memory_collector.hpp"
#include "src/editor/atlas_coverage.hpp"
#include "src/perf/process_memory.hpp"
#include "src/events/event_manager.hpp"
#include "src/server/performance_manager.hpp"

#include "src/config/config.hpp"

#include "src/editor/editor_ui_util.hpp"
#include "src/server/genie_context.hpp"
#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <array>
#include <cstdio>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

constexpr size_t kColumns = 10;
/// Group subtotal and system rows, then work, work without the UI, present,
/// idle and interval.
constexpr size_t kTableRows = perf::kGroupCount + perf::kSystemCount + 5;
constexpr const char* kSections[] = {"advice", "scene", "draw", "memory", "simulation", "lights", "costs"};
constexpr size_t kMemoryColumns = 3;
/// Most points per graph series; about the graph's width in pixels.
constexpr size_t kPlotPoints = 600;

constexpr const char* kLayout = R"({
  "type": "Window", "title": "Performance", "width": 720, "height": 520,
  "children": {
    "vbox": { "type": "VerticalLayout", "children": {
      "toolbar": { "type": "HorizontalLayout", "spacing": 4.0, "order": 0, "children": {
        "pause": { "type": "Checkbox", "label": "Pause", "value": false, "order": 0,
                   "tooltip": "Freeze the display; collection continues" },
        "window": { "type": "Combo", "label": "##window", "items": "120 frames\n600 frames\n1800 frames",
                    "value": 1, "width": 135, "tooltip": "Window", "order": 1 },
        "view": { "type": "Combo", "label": "##view", "items": "All views\nScene\nGame", "value": 0,
                  "width": 115, "tooltip": "Viewport", "order": 2 },
        "budget": { "type": "InputFloat", "label": "Budget ms", "value": 16.7, "width": 90, "order": 3 },
        "capture": { "type": "Button", "label": "Capture trace", "order": 4 }
      } },
      "headline": { "type": "Label", "text": "Waiting for frames", "order": 1 },
      "graph": { "type": "Plot", "title": "##perf_graph", "y_label": "ms", "height": 220,
                 "legend_location": "East", "legend_flags": "Outside",
                 "x_flags": "AutoFit|NoDecorations", "order": 2, "children": {} },
      "table": { "type": "Table", "id": "##perf_table", "columns": 10, "headers": true,
        "flags": "Resizable|RowBg|BordersInnerV", "order": 3, "children": {} },
      "usage": { "type": "CollapsingHeader", "label": "Memory usage", "open": true, "order": 4, "children": {
        "system": { "type": "MemoryBar", "title": "System memory", "selected": -1, "order": 0 },
        "gpu": { "type": "MemoryBar", "title": "GPU memory", "selected": 0, "order": 1 },
        "title": { "type": "Label", "text": "", "wrap": true, "order": 2 },
        "items": { "type": "Table", "id": "##perf_memory", "columns": 3, "headers": true,
          "flags": "Resizable|RowBg|BordersInnerV", "order": 3, "children": {} } } },
      "atlases": { "type": "CollapsingHeader", "label": "Atlas coverage", "order": 5, "children": {
        "rescan": { "type": "Button", "label": "Rescan", "order": 0,
                    "tooltip": "Read the project's baked atlases again" },
        "total": { "type": "Label", "text": "", "wrap": true, "order": 1 },
        "items": { "type": "Table", "id": "##perf_atlases", "columns": 4, "headers": true,
          "flags": "Resizable|RowBg|BordersInnerV", "order": 2, "children": {} } } },
      "advice": { "type": "CollapsingHeader", "label": "Advice", "open": true, "order": 6, "children": {
        "text": { "type": "Label", "text": "", "wrap": true } } },
      "scene": { "type": "CollapsingHeader", "label": "Scene", "order": 7, "children": {
        "text": { "type": "Label", "text": "" } } },
      "draw": { "type": "CollapsingHeader", "label": "Draw", "order": 8, "children": {
        "text": { "type": "Label", "text": "" } } },
      "memory": { "type": "CollapsingHeader", "label": "Textures & memory", "order": 9, "children": {
        "text": { "type": "Label", "text": "" } } },
      "simulation": { "type": "CollapsingHeader", "label": "Particles, physics & logic", "order": 10,
        "children": { "text": { "type": "Label", "text": "" } } },
      "lights": { "type": "CollapsingHeader", "label": "Lights & post", "order": 11, "children": {
        "text": { "type": "Label", "text": "" } } },
      "costs": { "type": "CollapsingHeader", "label": "Scripts, effects & background", "order": 12,
        "children": { "text": { "type": "Label", "text": "" } } }
    } }
  }
})";

/// Stable colors of the chart groups, in `perf::group_id` order.
const char* group_color(size_t group) {
  static constexpr const char* kColors[] = {
      "#61AFEF", "#E06C75", "#C678DD", "#E5C07B", "#98C379", "#56B6C2", "#D19A66", "#7F848E"};
  static_assert(std::size(kColors) == perf::kGroupCount);
  return kColors[group];
}

std::string number(double v, int decimals = 2) {
  char buf[48];
  std::snprintf(buf, sizeof(buf), "%.*f", decimals, v);
  return buf;
}

std::string line(const std::string& label, const std::string& value) {
  return label + ": " + value + "\n";
}

} // namespace

performance_window::performance_window(dynamic&& base) : form(std::move(base)) {}

performance_window::~performance_window() {
  set_collecting(false);
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager)
      gs.event_manager->unsubscribe(perf_sub_);
  };
  // Not always "outside dispatch": see hierarchy_window::~hierarchy_window().
  if (wish::detail::current_context) {
    do_unsubscribe(static_cast<const context&>(*wish::detail::current_context));
  } else {
    auto sess = wish::context_rlock{*sync_ctx_};
    do_unsubscribe(static_cast<const context&>(*sess));
  }
}

void performance_window::set_collecting(bool collecting) {
  if (collecting == collecting_)
    return;
  collecting_ = collecting;
  if (collecting) {
    perf::monitor::instance().acquire();
    perf::memory_monitor::instance().acquire();
  } else {
    perf::monitor::instance().release();
    perf::memory_monitor::instance().release();
  }
}

void performance_window::set_compact(bool compact) {
  auto& objects = sess().ui_objects;
  auto find = [&](const std::string& path) -> wish::ui_element_ptr {
    auto it = objects.find(internal_root_key_ + ".vbox." + path);
    return it != objects.end() ? it->second : wish::ui_element_ptr{};
  };
  for (const char* name : {"toolbar", "usage", "atlases", "table"})
    if (auto e = find(name))
      (*e)["visible"_key] = !compact;
  for (const char* name : kSections)
    if (auto e = find(name))
      (*e)["visible"_key] = !compact;
  if (auto graph = find("graph")) {
    (*graph)["height"_key] = ui_px(compact ? 80.0f : 220.0f);
    (*graph)["flags"_key] = int32_t{compact ? 2 /* ImPlotFlags_NoLegend */ : 0};
  }
  if (root_ptr_) {
    (*root_ptr_)["width"_key] = int32_t{compact ? 320 : 720};
    (*root_ptr_)["height"_key] = int32_t{compact ? 185 : 520};
  }
}

void performance_window::on_init() {
  internal_root_key_ = next_available_key("__form_performance_window_");
  auto tree = wish::import_json(kLayout);

  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }
  auto id_of = [&](const char* path) {
    key_t id{};
    tree.with(path, [&](const auto& e) { id = (*e)["__wish_id"_key].template as<key_t>(); });
    return id;
  };
  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  // The backends time this window's drawing as the panel's own cost.
  (*tree[""])["__perf_panel"_key] = true;
  root_ptr_ = tree[""];
  pause_id_ = id_of("vbox.toolbar.pause");
  window_size_id_ = id_of("vbox.toolbar.window");
  view_id_ = id_of("vbox.toolbar.view");
  budget_id_ = id_of("vbox.toolbar.budget");
  capture_id_ = id_of("vbox.toolbar.capture");
  budget_ms_ = performance_budget_ms();
  tree.with("vbox.toolbar.budget", [&](const auto& e) { (*e)["value"_key] = static_cast<float>(budget_ms_); });
  tree.with("vbox.toolbar.capture", [&](const auto& e) { capture_ptr_ = e; });
  wish::ui_element_ptr graph, table;
  tree.with("vbox.graph", [&](const auto& e) { graph = e; });
  graph_ptr_ = graph;
  tree.with("vbox.table", [&](const auto& e) { table = e; });

  system_bar_id_ = id_of("vbox.usage.system");
  gpu_bar_id_ = id_of("vbox.usage.gpu");
  tree.with("vbox.usage.system", [&](const auto& e) { system_bar_ = e; });
  tree.with("vbox.usage.gpu", [&](const auto& e) { gpu_bar_ = e; });
  tree.with("vbox.usage.items", [&](const auto& e) { memory_table_ = e; });

  rescan_id_ = id_of("vbox.atlases.rescan");
  tree.with("vbox.atlases.items", [&](const auto& e) { atlas_table_ = e; });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);
  auto& gs = static_cast<context&>(sess());

  // ── Rows and series, stamped once and updated in place ─────────────────
  auto stamp = [&](const char* klass, const std::string& path) {
    wish::ui_element_ptr elem = wish::ui_element_ptr::create("wish"_key, key_t{hash(klass)});
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
    gs.ui_objects[path] = elem;
    return elem;
  };
  auto attach = [](wish::ui_element_ptr& parent, const std::vector<wish::ui_element_ptr>& children) {
    auto list = dynamic_ptr{key_t{0U}, {}};
    for (size_t i = 0; i < children.size(); ++i) {
      (*children[i])["order"_key] = static_cast<int32_t>(i);
      (*list)[i] = dynamic_ptr{children[i]};
    }
    (*parent)["children"_key] = list;
    parent->refresh_children_order();
  };

  const std::string graph_path = internal_root_key_ + ".vbox.graph.";
  // Cumulative bands are drawn from the top of the stack down.
  series_.resize(perf::kGroupCount + 1);
  std::vector<wish::ui_element_ptr> draw_order;
  for (size_t i = perf::kGroupCount; i-- > 0;) {
    const auto group = static_cast<perf::group_id>(i);
    auto s = stamp("PlotShaded", graph_path + perf::group_name(group));
    (*s)["label"_key] = std::string{perf::group_label(group)};
    (*s)["color"_key] = std::string{group_color(i)};
    series_[i] = s;
    draw_order.push_back(s);
  }
  series_[perf::kGroupCount] = stamp("PlotLine", graph_path + "budget");
  (*series_[perf::kGroupCount])["label"_key] = std::string{"Budget"};
  (*series_[perf::kGroupCount])["color"_key] = std::string{"#FFFFFF"};
  draw_order.push_back(series_[perf::kGroupCount]);
  attach(graph, draw_order);

  const std::string table_path = internal_root_key_ + ".vbox.table.";
  std::vector<wish::ui_element_ptr> rows;
  const char* headers[kColumns] = {"System", "Last", "Avg", "P10", "P25", "P50", "P75", "P90", "P99", "Max"};
  for (size_t col = 0; col < kColumns; ++col) {
    auto column = stamp("TableColumn", table_path + "col" + std::to_string(col));
    (*column)["label"_key] = std::string{headers[col]};
    if (col == 0) { // system names need room
      (*column)["flags"_key] = int32_t{16}; // ImGuiTableColumnFlags_WidthFixed
      (*column)["init_width"_key] = ui_px(170.0f);
    }
    rows.push_back(column);
  }
  cells_.resize(kTableRows);
  for (size_t r = 0; r < kTableRows; ++r) {
    const std::string row_path = table_path + "r" + std::to_string(r);
    auto row = stamp("TableRow", row_path);
    for (size_t col = 0; col < kColumns; ++col)
      cells_[r].push_back(stamp("Label", row_path + ".c" + std::to_string(col)));
    attach(row, cells_[r]);
    rows.push_back(row);
  }
  attach(table, rows);

  // The breakdown's rows are attached as needed (fill_memory()).
  const std::string memory_path = internal_root_key_ + ".vbox.usage.items.";
  const char* memory_headers[kMemoryColumns] = {"Asset", "Details", "Size"};
  for (size_t col = 0; col < kMemoryColumns; ++col) {
    auto column = stamp("TableColumn", memory_path + "col" + std::to_string(col));
    (*column)["label"_key] = std::string{memory_headers[col]};
    if (col == 2) {
      (*column)["flags"_key] = int32_t{16}; // ImGuiTableColumnFlags_WidthFixed
      (*column)["init_width"_key] = ui_px(90.0f);
    }
    memory_columns_.push_back(column);
  }
  memory_cells_.resize(kMemoryRows + 1);
  for (size_t r = 0; r <= kMemoryRows; ++r) {
    const std::string row_path = memory_path + "r" + std::to_string(r);
    auto row = stamp("TableRow", row_path);
    for (size_t col = 0; col < kMemoryColumns; ++col)
      memory_cells_[r].push_back(stamp("Label", row_path + ".c" + std::to_string(col)));
    attach(row, memory_cells_[r]);
    memory_rows_.push_back(row);
  }

  // The atlas list's rows are attached as needed (fill_atlases()).
  const std::string atlas_path = internal_root_key_ + ".vbox.atlases.items.";
  const char* atlas_headers[kAtlasColumns] = {"Atlas", "Pages", "Coverage", "Unused"};
  for (size_t col = 0; col < kAtlasColumns; ++col) {
    auto column = stamp("TableColumn", atlas_path + "col" + std::to_string(col));
    (*column)["label"_key] = std::string{atlas_headers[col]};
    if (col > 0) {
      (*column)["flags"_key] = int32_t{16}; // ImGuiTableColumnFlags_WidthFixed
      (*column)["init_width"_key] = ui_px(col == 1 ? 130.0f : 90.0f);
    }
    atlas_columns_.push_back(column);
  }
  for (size_t r = 0; r < kAtlasRows; ++r) {
    const std::string row_path = atlas_path + "r" + std::to_string(r);
    auto row = stamp("TableRow", row_path);
    std::vector<wish::ui_element_ptr> cells;
    cells.push_back(stamp("Selectable", row_path + ".c0"));
    cells.push_back(stamp("Label", row_path + ".c1"));
    cells.push_back(stamp("ProgressBar", row_path + ".c2"));
    cells.push_back(stamp("Label", row_path + ".c3"));
    attach(row, cells);
    atlas_ids_.push_back((*cells[0])["__wish_id"_key].as<key_t>());
    atlas_cells_.push_back(std::move(cells));
    atlas_rows_.push_back(row);
  }

  if (gs.event_manager) {
    perf_sub_ = subscribe_locked(gs, sync_ctx_, kPerfEventChannel,
        [this](context&, const event&) { refresh(false); });
  }
  set_collecting(true);
  fill_atlases();
  refresh(true);
}

// ── Samples -> widgets ───────────────────────────────────────────────────────

void performance_window::set_text(const std::string& path, const std::string& text) {
  auto& objects = sess().ui_objects;
  if (auto it = objects.find(internal_root_key_ + "." + path); it != objects.end() && it->second)
    (*it->second)["text"_key] = text;
}

void performance_window::refresh(bool force) {
  auto& monitor = perf::monitor::instance();
  const uint64_t seq = monitor.last_sequence();
  if (!force && (paused_ || !collecting_ || seq == shown_seq_))
    return;
  shown_seq_ = seq;

  const perf::snapshot snap = monitor.take_snapshot(window_);
  const perf::summary s = perf::summarize(snap, budget_ms_, view_);
  std::string headline = "Waiting for frames";
  if (s.frames > 0)
    headline = "FPS " + number(s.fps, 0) + "   1% low " + number(s.fps_1pct_low, 0) + "\nFrame P50 " +
        number(s.work.p50, 1) + " ms   Over budget " + number(s.over_budget * 100, 0) + "%";
  if (!status_.empty())
    headline += "\n" + status_;
  set_text("vbox.headline", headline);
  fill_graph(snap, view_);
  // A fixed range, so one loading spike does not flatten every other frame.
  if (graph_ptr_)
    (*graph_ptr_)["y_max"_key] = static_cast<float>(std::max(budget_ms_ * 1.25, s.work.p99 * 1.25));
  fill_table(s);
  fill_sections(s);
  shown_summary_ = s;
  if (section_open("usage")) {
    collect_memory();
    fill_memory();
  }
}

// ── Atlas coverage ───────────────────────────────────────────────────────────

void performance_window::fill_atlases() {
  if (!atlas_table_)
    return;
  atlases_ = scan_atlases(static_cast<context&>(sess()));
  uint64_t bytes = 0, unused = 0;
  for (const auto& a : atlases_) {
    bytes += a.coverage.bytes();
    unused += a.coverage.unused_bytes();
  }
  std::string total = atlases_.empty() ? std::string{"The project has no baked atlases."}
                                       : std::to_string(atlases_.size()) + " atlases, " + perf::format_bytes(bytes) +
          " when loaded, " + perf::format_bytes(unused) + " unused. Click an atlas to map it in the Inspector.";
  if (atlases_.size() > kAtlasRows)
    total += " The " + std::to_string(kAtlasRows) + " with most unused space are listed.";
  set_text("vbox.atlases.total", total);

  std::vector<wish::ui_element_ptr> children = atlas_columns_;
  for (size_t r = 0; r < std::min(atlases_.size(), kAtlasRows); ++r) {
    const atlas_report& a = atlases_[r];
    const atlas_coverage& c = a.coverage;
    (*atlas_cells_[r][0])["label"_key] = a.path;
    std::string pages = std::to_string(c.page_width) + " x " + std::to_string(c.page_height) + ", " +
        std::to_string(c.pages);
    if (c.normal_pages > 0)
      pages += " + normal";
    (*atlas_cells_[r][1])["text"_key] = pages;
    const double coverage = c.fraction(c.sprite_px);
    (*atlas_cells_[r][2])["value"_key] = static_cast<float>(coverage);
    (*atlas_cells_[r][2])["label"_key] = percent_text(coverage);
    (*atlas_cells_[r][3])["text"_key] = perf::format_bytes(c.unused_bytes());
    children.push_back(atlas_rows_[r]);
  }
  auto list = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; i < children.size(); ++i) {
    (*children[i])["order"_key] = static_cast<int32_t>(i);
    (*list)[i] = dynamic_ptr{children[i]};
  }
  (*atlas_table_)["children"_key] = list;
  atlas_table_->refresh_children_order();
}

// ── Memory usage ─────────────────────────────────────────────────────────────

void performance_window::collect_memory() {
  auto& gs = static_cast<context&>(sess());
  memory_items_ = perf::memory_monitor::instance().published();
  collect_session_memory(gs, memory_items_);
  // Show resources by their path inside the project.
  const std::string root = gs.resource_dir.generic_string() + "/";
  for (perf::memory_item& item : memory_items_) {
    std::string name = item.name;
    std::replace(name.begin(), name.end(), '\\', '/');
    if (name.rfind(root, 0) == 0)
      item.name = name.substr(root.size());
  }
  process_bytes_ = perf::process_memory_bytes();
  const uint64_t tracked = perf::summarize_memory(memory_items_, perf::memory_domain::system).total;
  if (process_bytes_ > tracked)
    memory_items_.push_back({perf::memory_domain::system, perf::memory_category::other, "Not tracked",
        "code, drivers, engine objects", process_bytes_ - tracked});
}

void performance_window::fill_memory() {
  if (!system_bar_ || !gpu_bar_ || !memory_table_)
    return;
  auto fill_bar = [&](wish::ui_element_ptr& bar, perf::memory_domain domain, const char* budget_key) {
    const perf::memory_summary summary = perf::summarize_memory(memory_items_, domain);
    const uint64_t budget = static_cast<uint64_t>(std::max(config::get_as<int32_t>(budget_key, 0), 0)) << 20;
    std::vector<float> values;
    for (uint64_t bytes : summary.bytes)
      values.push_back(static_cast<float>(bytes));
    (*bar)["values"_key] = values;
    (*bar)["capacity"_key] = static_cast<float>(budget);
    (*bar)["total"_key] = budget
        ? perf::format_bytes(summary.total) + " of " + perf::format_bytes(budget) + " budget"
        : perf::format_bytes(summary.total) + " used";
    (*bar)["selected"_key] = domain == memory_domain_ ? static_cast<int32_t>(memory_category_) : int32_t{-1};
  };
  fill_bar(system_bar_, perf::memory_domain::system, "perf.memory_budget_mb");
  fill_bar(gpu_bar_, perf::memory_domain::gpu, "perf.gpu_memory_budget_mb");

  const auto items = perf::memory_items_of(memory_items_, memory_domain_, memory_category_);
  uint64_t bytes = 0;
  for (const auto& item : items)
    bytes += item.bytes;
  const std::string where = memory_domain_ == perf::memory_domain::gpu ? "GPU" : "System";
  set_text("vbox.usage.title",
      where + " / " + perf::memory_category_label(memory_category_) + ": " +
          (items.empty() ? std::string{"nothing tracked"}
                         : perf::format_bytes(bytes) + " in " + std::to_string(items.size()) +
                  (items.size() == 1 ? " item" : " items")));

  std::vector<wish::ui_element_ptr> children = memory_columns_;
  auto write = [&](size_t row, const std::string& name, const std::string& detail, uint64_t size) {
    (*memory_cells_[row][0])["text"_key] = name;
    (*memory_cells_[row][1])["text"_key] = detail;
    (*memory_cells_[row][2])["text"_key] = perf::format_bytes(size);
    children.push_back(memory_rows_[row]);
  };
  uint64_t rest = bytes;
  for (size_t i = 0; i < std::min(items.size(), kMemoryRows); ++i) {
    write(i, items[i].name, items[i].detail, items[i].bytes);
    rest -= items[i].bytes;
  }
  if (items.size() > kMemoryRows)
    write(kMemoryRows, std::to_string(items.size() - kMemoryRows) + " more", "", rest);

  auto list = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; i < children.size(); ++i) {
    (*children[i])["order"_key] = static_cast<int32_t>(i);
    (*list)[i] = dynamic_ptr{children[i]};
  }
  (*memory_table_)["children"_key] = list;
  memory_table_->refresh_children_order();
}

void performance_window::fill_graph(const perf::snapshot& snap, uint64_t view) {
  const size_t frames = snap.frames.size();
  // One point per frame, or per run of frames when there are more than the
  // plot has room for: then the run's costliest frame, so spikes stay visible.
  const size_t run = (frames + kPlotPoints - 1) / kPlotPoints;
  std::vector<size_t> shown;
  for (size_t begin = 0; begin < frames; begin += run) {
    size_t worst = begin;
    for (size_t f = begin + 1; f < std::min(begin + run, frames); ++f)
      if (snap.frames[f].work_ms > snap.frames[worst].work_ms)
        worst = f;
    shown.push_back(worst);
  }
  const size_t n = shown.size();
  const std::vector<float> xs(shown.begin(), shown.end());
  std::array<std::vector<float>, perf::kGroupCount> ys;
  for (auto& y : ys)
    y.assign(n, 0.0f);
  for (size_t f = 0; f < n; ++f) {
    const perf::frame_sample& frame = snap.frames[shown[f]];
    const perf::view_sample* only = nullptr;
    for (const auto& v : frame.views)
      if (view != 0 && v.key == view)
        only = &v;
    for (size_t i = 0; i < perf::kSystemCount; ++i) {
      const auto id = static_cast<perf::system_id>(i);
      const auto group = perf::system_group(id);
      float ms = frame.systems[i];
      // A view selection narrows the render rows to that viewport's share.
      if (view != 0 && group == perf::group_id::render)
        ms = only ? only->systems[i] : 0.0f;
      ys[static_cast<size_t>(group)][f] += ms;
    }
    for (size_t g = 1; g < perf::kGroupCount; ++g)
      ys[g][f] += ys[g - 1][f];
  }
  for (size_t g = 0; g < perf::kGroupCount; ++g) {
    (*series_[g])["xs"_key] = xs;
    (*series_[g])["ys"_key] = ys[g];
  }
  const float last = frames > 1 ? static_cast<float>(frames - 1) : 1.0f;
  const float budget = static_cast<float>(budget_ms_);
  (*series_[perf::kGroupCount])["xs"_key] = std::vector<float>{0.0f, last};
  (*series_[perf::kGroupCount])["ys"_key] = std::vector<float>{budget, budget};
}

void performance_window::fill_table(const perf::summary& s) {
  size_t row = 0;
  auto write = [&](const std::string& name, const perf::series_stats& v, const char* color) {
    if (row >= cells_.size())
      return;
    const std::string texts[kColumns] = {name, number(v.last), number(v.avg), number(v.p10), number(v.p25),
        number(v.p50), number(v.p75), number(v.p90), number(v.p99), number(v.max)};
    for (size_t col = 0; col < kColumns; ++col) {
      (*cells_[row][col])["text"_key] = texts[col];
      (*cells_[row][col])["text_color"_key] = std::string{color};
    }
    ++row;
  };
  for (size_t g = 0; g < perf::kGroupCount; ++g) {
    write(perf::group_label(static_cast<perf::group_id>(g)), s.groups[g], group_color(g));
    std::vector<size_t> members;
    for (size_t i = 0; i < perf::kSystemCount; ++i)
      if (static_cast<size_t>(perf::system_group(static_cast<perf::system_id>(i))) == g)
        members.push_back(i);
    std::stable_sort(members.begin(), members.end(),
        [&](size_t a, size_t b) { return s.systems[a].p90 > s.systems[b].p90; });
    for (size_t i : members)
      write(std::string("  ") + perf::system_label(static_cast<perf::system_id>(i)), s.systems[i], "#C8CCD4");
  }
  write("Work", s.work, "#FFFFFF");
  write("Work without UI and editor", s.game_work, "#FFFFFF");
  write("Present", s.present, "#FFFFFF");
  write("Idle", s.idle, "#FFFFFF");
  write("Interval", s.interval, "#FFFFFF");
}

void performance_window::fill_sections(const perf::summary& s) {
  using perf::counter_id;
  auto value = [&](counter_id id) { return number(s.counter(id), 0); };
  auto mb = [&](counter_id id) { return number(s.counter(id) / (1024.0 * 1024.0), 1) + " MB"; };
  std::array<std::string, std::size(kSections)> text;

  const auto& em = static_cast<context&>(sess()).editor_manager;
  const bool in_editor = em && em->ui_attached();
  for (const auto& a : perf::advise(s, performance_thresholds(), config::get_as<bool>("video.vsync", false), in_editor))
    text[0] += std::string("[") + perf::severity_name(a.level) + "] " + a.message + "\n    " + a.evidence + "\n";
  if (text[0].empty())
    text[0] = s.frames < 30 ? "Collecting frames." : "No problems found.";

  if (in_editor)
    text[0] += "\nMeasured in the editor, which adds its own cost: confirm in the player.";

  text[1] = line("Objects", value(counter_id::objects_total)) +
      line("Drawable", value(counter_id::objects_drawable)) +
      line("Visible after culling", value(counter_id::objects_visible)) +
      line("Tiles drawn", value(counter_id::tiles_drawn)) +
      line("Tile occlusion bands", value(counter_id::ao_quads)) + line("Text glyphs", value(counter_id::text_glyphs));
  for (const auto& l : s.layers)
    text[1] += line("  Layer " + l.name, std::to_string(l.visible) + " of " + std::to_string(l.total));

  text[2] = line("Draw calls", value(counter_id::draw_calls)) +
      line("UI draw calls", value(counter_id::ui_draw_calls)) + line("GPU submits", value(counter_id::gpu_submits)) +
      line("Render passes", value(counter_id::render_passes)) + line("Triangles", value(counter_id::triangles)) +
      line("Vertices", value(counter_id::vertices)) +
      line("Batch breaks (texture)", value(counter_id::breaks_texture)) +
      line("Batch breaks (shader)", value(counter_id::breaks_shader)) +
      line("Batch breaks (params)", value(counter_id::breaks_params)) +
      line("Overdraw", number(s.counter(counter_id::overdraw))) +
      line("GPU time",
           s.counter(counter_id::gpu_ms) < 0 ? std::string("n/a") : number(s.counter(counter_id::gpu_ms)) + " ms");

  text[3] = line("Textures bound", value(counter_id::textures_bound)) +
      line("Textures resident", value(counter_id::textures_resident)) +
      line("Texture memory", mb(counter_id::texture_bytes)) +
      line("Render target memory", mb(counter_id::target_bytes)) +
      line("Assets loading", value(counter_id::assets_loading)) +
      line("Process memory",
          s.counter(counter_id::process_memory_bytes) > 0 ? mb(counter_id::process_memory_bytes) : "n/a");

  text[4] = line("Emitters", value(counter_id::emitters)) +
      line("Particles live", value(counter_id::particles_live)) +
      line("Particles drawn", value(counter_id::particles_drawn)) +
      line("Physics bodies", value(counter_id::physics_bodies)) +
      line("Triggers", value(counter_id::physics_triggers)) + line("Contacts", value(counter_id::physics_contacts)) +
      line("Substeps", value(counter_id::physics_substeps)) +
      line("Nav tasks pending", value(counter_id::nav_tasks_pending)) +
      line("Script instances", value(counter_id::script_instances)) +
      line("Coroutines", value(counter_id::coroutines)) + line("Sounds playing", value(counter_id::sounds_playing)) +
      line("Videos playing", value(counter_id::videos_playing)) +
      line("Net corrections/s", value(counter_id::net_corrections_per_s)) +
      line("Net input buffer", value(counter_id::net_input_buffer));

  text[5] = line("Lights", value(counter_id::lights_total)) +
      line("Lights in view", value(counter_id::lights_in_view)) +
      line("Shadow lights", value(counter_id::shadow_lights)) +
      line("Shadow casters", value(counter_id::shadow_casters)) +
      line("Shadow lights dropped", value(counter_id::shadow_lights_dropped)) +
      line("Lights dropped", value(counter_id::lights_dropped)) + line("Post passes", value(counter_id::post_passes));

  for (const auto& a : s.attributions)
    text[6] += line((a.kind == perf::attribution_kind::script ? "Script "
                            : a.kind == perf::attribution_kind::engine ? "Engine: "
                                                                       : "Effect ") + a.name,
        number(a.avg_ms) + " ms avg, " + number(a.max_ms) + " ms max");
  for (size_t i = 0; i < perf::kBackgroundCount; ++i)
    text[6] += line(std::string("Background ") + perf::background_name(static_cast<perf::background_id>(i)),
        number(s.background_avg[i]) + " ms per frame");

  // A closed section is filled when it opens (on_event()).
  for (size_t i = 0; i < std::size(kSections); ++i)
    if (section_open(kSections[i]))
      set_text(std::string("vbox.") + kSections[i] + ".text", text[i]);
}

bool performance_window::section_open(const std::string& name) {
  auto& objects = sess().ui_objects;
  auto it = objects.find(internal_root_key_ + ".vbox." + name);
  return it != objects.end() && it->second && it->second->get_as<bool>("open"_key, true);
}

// ── Event routing ────────────────────────────────────────────────────────────

void performance_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  auto sess = wish::context_wlock{*sync_ctx_};
  dispatch_scope scope{*sess};
  auto& gs = static_cast<context&>(*sess);

  if (widget_id == window_id_ && event_name == "closed"_key) {
    set_collecting(false);
    remove_internal_objects();
    return;
  }
  if (widget_id == rescan_id_ && event_name == "clicked"_key) {
    fill_atlases();
    return;
  }
  if (event_name == "toggled"_key) { // a section opened or closed: fill it from what is shown
    fill_sections(shown_summary_);
    if (section_open("usage")) {
      collect_memory();
      fill_memory();
    }
    return;
  }
  if (const auto at = std::find(atlas_ids_.begin(), atlas_ids_.end(), widget_id);
      at != atlas_ids_.end() && (event_name == "clicked"_key || event_name == "changed"_key)) {
    const size_t row = static_cast<size_t>(at - atlas_ids_.begin());
    if (row < atlases_.size() && !atlases_[row].first_image.empty() && gs.editor_manager)
      gs.editor_manager->select_asset("AtlasImage", atlases_[row].path + "#" + atlases_[row].first_image);
    return;
  }
  if ((widget_id == system_bar_id_ || widget_id == gpu_bar_id_) && event_name == "changed"_key) {
    const int32_t category = payload.get_as<int32_t>("value"_key, 0);
    memory_domain_ = widget_id == gpu_bar_id_ ? perf::memory_domain::gpu : perf::memory_domain::system;
    memory_category_ = static_cast<perf::memory_category>(
        std::clamp(category, 0, static_cast<int32_t>(perf::kMemoryCategories) - 1));
    fill_memory(); // also while paused
  } else if (widget_id == pause_id_ && event_name == "changed"_key) {
    paused_ = payload.get_as<bool>("value"_key, false);
    refresh(!paused_);
  } else if (widget_id == window_size_id_ && event_name == "changed"_key) {
    static constexpr size_t kWindows[] = {120, 600, 1800};
    window_ = kWindows[std::clamp(payload.get_as<int32_t>("value"_key, 1), 0, 2)];
    refresh(true);
  } else if (widget_id == view_id_ && event_name == "changed"_key) {
    static constexpr uint64_t kViews[] = {0, perf::kSceneViewKey, perf::kGameViewKey};
    view_ = kViews[std::clamp(payload.get_as<int32_t>("value"_key, 0), 0, 2)];
    refresh(true);
  } else if (widget_id == budget_id_ && event_name == "changed"_key) {
    const double v = payload.get_as<double>("value"_key, budget_ms_);
    if (v > 0)
      budget_ms_ = v;
    refresh(true);
  } else if (widget_id == capture_id_ && event_name == "clicked"_key && gs.performance_manager) {
    try {
      if (capturing_) {
        status_ = "Trace written to " + gs.performance_manager->stop_capture();
        capturing_ = false;
      } else {
        status_ = "Capturing to " + gs.performance_manager->start_capture("panel");
        capturing_ = true;
      }
    } catch (const std::exception& e) {
      status_ = std::string("Capture failed: ") + e.what();
    }
    (*capture_ptr_)["label"_key] = std::string{capturing_ ? "Stop capture" : "Capture trace"};
    refresh(true);
  }
}

// ── registration ─────────────────────────────────────────────────────────────

void register_performance_window() {
  auto proto = dynamic_ptr{"PerformanceWindow"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("PerformanceWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Frame time per system, percentiles, counters and advice. See spec/38_performance_panel/DESIGN.md."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U},
      dynamic::make_factory<performance_window>("genie"_key, "PerformanceWindow"_key));
}

} // namespace bdg::genie
