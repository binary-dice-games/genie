// MIT License © 2026 Binary Dice Games
/**
 * @file quad_tree.hpp
 * @brief Generic AABB-keyed spatial index (see spec/07_rendering/DESIGN.md's
 * "Quad-tree culling" section).
 */
#pragma once

#include "src/math/rect.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bdg::genie {

/**
 * @brief Generic AABB-keyed spatial index, not tied to any particular
 * payload type. This iteration's only consumer is `layer`'s per-mesh-cell
 * culling index (spec/07_rendering/DESIGN.md's "Quad-tree culling" section),
 * but later iterations (whole-object culling, collision broad-phase) are meant
 * to reuse this same type rather than growing bespoke trees -- hence the `T`
 * payload template rather than a scene-specific `mesh_cell_ref` baked in here.
 *
 * A **loose** quadtree (spec/59_main_loop_performance/DESIGN.md section 3.2):
 * a node's loose bounds are its bounds grown by half its size on every side.
 * `insert()` descends into the child quadrant holding the AABB's centre while
 * the AABB fits that child's loose bounds, so an entry's depth depends on its
 * size alone -- an entry straddling a split line still sinks to a small node
 * instead of sticking at the root. Entries outside the root's loose bounds
 * stay at the root and are still found. `max_depth` bounds the depth; nodes
 * are created on demand, so a deep limit costs nothing where there is no
 * content.
 *
 * `insert()` returns an opaque id that `remove()` uses to erase the entry
 * directly from the node it was stored at, without a tree walk -- so
 * insertion, removal, and (by extension) dirty-rebuild of a known entry are
 * all O(depth) or better, never a full-tree scan. Query results come in
 * tree order, not insertion order.
 */
template <typename T>
class quad_tree {
 public:
  using id_t = std::uint64_t;

  /// @brief Default depth limit: a +/-1,000,000 root (`layer`'s) reaches
  ///        leaves of about 244 world units. Measured best with depth 12
  ///        (fewer, fuller nodes) to 13 for 32-unit sprites; deeper trees
  ///        spend queries walking near-empty nodes
  ///        (spec/59_main_loop_performance/DESIGN.md section 3.2).
  static constexpr int kDefaultMaxDepth = 13;

  explicit quad_tree(rect bounds, int max_depth = kDefaultMaxDepth) : max_depth_(max_depth) {
    root_ = make_node(bounds);
  }

  /// @brief Insert @p payload keyed by @p aabb, returning an id usable
  ///        with `remove()`. Ids are never reused within one tree's
  ///        lifetime.
  id_t insert(const rect& aabb, T payload) {
    id_t id = next_id_++;
    node* target = insert_into(root_.get(), aabb, 0);
    target->entries.push_back(stored_entry{id, aabb, std::move(payload)});
    locations_[id] = target;
    return id;
  }

  /// @brief Remove a previously inserted entry. No-op if @p id is unknown
  ///        (e.g. already removed).
  void remove(id_t id) {
    auto it = locations_.find(id);
    if (it == locations_.end())
      return;
    auto& entries = it->second->entries;
    for (std::size_t i = 0; i < entries.size(); ++i) {
      if (entries[i].id == id) {
        entries[i] = std::move(entries.back());
        entries.pop_back();
        break;
      }
    }
    locations_.erase(it);
  }

  /// @brief Append the payload of every entry whose AABB overlaps
  ///        @p query_rect to @p out (which is not cleared, so a caller can
  ///        reuse its storage across frames).
  void query(const rect& query_rect, std::vector<T>& out) const {
    // The root is always visited: it also holds entries outside its bounds.
    for (const auto& e : root_->entries)
      if (e.aabb.intersects(query_rect))
        out.push_back(e.payload);
    for (const auto& child : root_->children)
      query_node(child.get(), query_rect, out);
  }

  /// @brief Number of entries stored at the root node (test introspection:
  ///        only entries larger than half the root, or outside it, belong
  ///        there).
  std::size_t debug_root_entries() const { return root_->entries.size(); }

  /// @brief Remove every entry, keeping the original root bounds.
  void clear() {
    root_ = make_node(root_->bounds);
    locations_.clear();
  }

  bool empty() const { return locations_.empty(); }
  std::size_t size() const { return locations_.size(); }

 private:
  struct stored_entry {
    id_t id;
    rect aabb;
    T payload;
  };

  struct node {
    rect bounds{};
    rect loose{}; ///< `bounds` grown by half its size on every side.
    std::array<std::unique_ptr<node>, 4> children;
    std::vector<stored_entry> entries;
  };

  /// @brief Quadrant 0..3 = upper-left, upper-right, lower-left,
  ///        lower-right (A/B/C/D).
  static rect quadrant_bounds(const rect& parent, int quadrant) {
    vec2 center{(parent.min.x + parent.max.x) * 0.5f, (parent.min.y + parent.max.y) * 0.5f};
    switch (quadrant) {
      case 0: return rect{parent.min, center};
      case 1: return rect{{center.x, parent.min.y}, {parent.max.x, center.y}};
      case 2: return rect{{parent.min.x, center.y}, {center.x, parent.max.y}};
      default: return rect{center, parent.max};
    }
  }

  static std::unique_ptr<node> make_node(const rect& bounds) {
    auto n = std::make_unique<node>();
    n->bounds = bounds;
    const float half_w = (bounds.max.x - bounds.min.x) * 0.5f;
    const float half_h = (bounds.max.y - bounds.min.y) * 0.5f;
    n->loose = rect{{bounds.min.x - half_w, bounds.min.y - half_h}, {bounds.max.x + half_w, bounds.max.y + half_h}};
    return n;
  }

  static bool fits(const rect& outer, const rect& aabb) {
    return aabb.min.x >= outer.min.x && aabb.max.x <= outer.max.x && aabb.min.y >= outer.min.y &&
        aabb.max.y <= outer.max.y;
  }

  node* insert_into(node* n, const rect& aabb, int depth) {
    const vec2 centre{(aabb.min.x + aabb.max.x) * 0.5f, (aabb.min.y + aabb.max.y) * 0.5f};
    while (depth < max_depth_) {
      const vec2 split{(n->bounds.min.x + n->bounds.max.x) * 0.5f, (n->bounds.min.y + n->bounds.max.y) * 0.5f};
      // Quadrant holding the centre: 0..3 = upper-left, upper-right,
      // lower-left, lower-right, as quadrant_bounds().
      const int q = (centre.x >= split.x ? 1 : 0) + (centre.y >= split.y ? 2 : 0);
      if (!n->children[q]) {
        const rect child_bounds = quadrant_bounds(n->bounds, q);
        // The loose bounds of the would-be child, without allocating it.
        const float half_w = (child_bounds.max.x - child_bounds.min.x) * 0.5f;
        const float half_h = (child_bounds.max.y - child_bounds.min.y) * 0.5f;
        const rect child_loose{{child_bounds.min.x - half_w, child_bounds.min.y - half_h},
            {child_bounds.max.x + half_w, child_bounds.max.y + half_h}};
        if (!fits(child_loose, aabb))
          return n;
        n->children[q] = make_node(child_bounds);
      } else if (!fits(n->children[q]->loose, aabb)) {
        return n;
      }
      n = n->children[q].get();
      ++depth;
    }
    return n;
  }

  void query_node(const node* n, const rect& query_rect, std::vector<T>& out) const {
    if (!n || !n->loose.intersects(query_rect))
      return;
    for (const auto& e : n->entries) {
      if (e.aabb.intersects(query_rect))
        out.push_back(e.payload);
    }
    for (const auto& child : n->children)
      query_node(child.get(), query_rect, out);
  }

  int max_depth_;
  id_t next_id_ = 1;
  std::unique_ptr<node> root_;
  std::unordered_map<id_t, node*> locations_;
};

} // namespace bdg::genie
