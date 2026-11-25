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
 * A loose quadtree: `insert()` descends from the root while the inserted
 * AABB fits entirely within one child quadrant, stopping (and storing the
 * entry at the current node) once it no longer fits a single quadrant or
 * `max_depth` is reached. `insert()` returns an opaque id that `remove()`
 * uses to erase the entry directly from the node it was stored at, without
 * a tree walk -- so insertion, removal, and (by extension) dirty-rebuild
 * of a known entry are all O(depth) or better, never a full-tree scan.
 */
template <typename T>
class quad_tree {
 public:
  using id_t = std::uint64_t;

  explicit quad_tree(rect bounds, int max_depth = 8) : max_depth_(max_depth) {
    root_ = std::make_unique<node>();
    root_->bounds = bounds;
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
  ///        @p query_rect to @p out.
  void query(const rect& query_rect, std::vector<T>& out) const {
    query_node(root_.get(), query_rect, out);
  }

  /// @brief Remove every entry, keeping the original root bounds.
  void clear() {
    rect bounds = root_->bounds;
    root_ = std::make_unique<node>();
    root_->bounds = bounds;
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

  static bool fits(const rect& child_bounds, const rect& aabb) {
    return aabb.min.x >= child_bounds.min.x && aabb.max.x <= child_bounds.max.x &&
           aabb.min.y >= child_bounds.min.y && aabb.max.y <= child_bounds.max.y;
  }

  node* insert_into(node* n, const rect& aabb, int depth) {
    if (depth < max_depth_) {
      for (int q = 0; q < 4; ++q) {
        rect child_bounds = quadrant_bounds(n->bounds, q);
        if (fits(child_bounds, aabb)) {
          if (!n->children[q]) {
            n->children[q] = std::make_unique<node>();
            n->children[q]->bounds = child_bounds;
          }
          return insert_into(n->children[q].get(), aabb, depth + 1);
        }
      }
    }
    return n;
  }

  void query_node(const node* n, const rect& query_rect, std::vector<T>& out) const {
    if (!n || !n->bounds.intersects(query_rect))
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
