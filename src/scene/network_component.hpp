// MIT License © 2026 Binary Dice Games
/**
 * @file network_component.hpp
 * @brief genie::network_component -- marks an object as networked,
 *        registered as "NetworkComponent", script alias `network`
 *        (spec/39_networking/DESIGN.md section 7).
 */
#pragma once

#include "src/scene/component.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie {

class object;

/// @brief Network-wide object identity (DESIGN 6): `(origin, serial)`.
struct net_id {
  uint32_t origin = 0; ///< 0 = scene file, otherwise the spawning peer
  uint32_t serial = 0; ///< scene file: the object's "id"; runtime: per-peer counter

  bool valid() const { return origin != 0 || serial != 0; }
  bool operator==(const net_id& o) const { return origin == o.origin && serial == o.serial; }
  bool operator!=(const net_id& o) const { return !(*this == o); }
  bool operator<(const net_id& o) const {
    return origin != o.origin ? origin < o.origin : serial < o.serial;
  }
};

/// @brief Hash for `net_id` keyed containers.
struct net_id_hash {
  size_t operator()(const net_id& id) const {
    return (static_cast<size_t>(id.origin) << 32) ^ static_cast<size_t>(id.serial);
  }
};

/**
 * @brief What `NetworkComponent`'s methods ask; implemented by
 *        `network_manager` and attached to each component it tracks.
 *
 * An unattached component (offline, or not yet seen by a manager) answers
 * as the offline app does: it is authority and owner (DESIGN 10.5).
 */
class network_component_host {
 public:
  virtual ~network_component_host() = default;
  virtual bool component_is_authority(const object& obj) const = 0;
  virtual bool component_is_owner(const object& obj) const = 0;
  virtual void component_request_ownership(const object& obj) = 0;
};

/**
 * @brief Data-only marker of a networked object.
 *
 * Fields (DESIGN 7): `"authority"` (`Server`/`Owner`/`Predicted`), `"owner"` (peer id,
 * 0 = host), `"net_id"` (`int32[2]`, set by the manager), `"include"`/
 * `"exclude"` (comma-separated component classes), `"interpolate"`,
 * `"on_owner_leave"` (`Destroy`/`TransferToHost`).
 */
class network_component : public component {
 public:
  explicit network_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<network_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief True for `"authority": "Owner"`.
  bool owner_authority() const;
  /// @brief True for `"authority": "Predicted"`: the host decides, the owner
  ///        simulates ahead of it (spec/46_network_prediction).
  bool predicted() const;
  /// @brief `"owner"` (0 = host).
  int32_t owner() const;
  void set_owner(int32_t peer);
  /// @brief `"net_id"`, or an invalid id when unset.
  genie::net_id id() const;
  void set_id(const genie::net_id& id);
  /// @brief `"interpolate"`.
  bool interpolate() const;
  /// @brief True for `"on_owner_leave": "TransferToHost"`.
  bool transfer_to_host_on_leave() const;
  /// @brief `"include"`/`"exclude"` split on commas, trimmed.
  std::vector<std::string> include_classes() const;
  std::vector<std::string> exclude_classes() const;

  /// @brief Attach the manager answering is_authority()/is_owner().
  void set_host(std::weak_ptr<network_component_host> host) { host_ = std::move(host); }
  std::shared_ptr<network_component_host> host() const { return host_.lock(); }

  /// @brief The owning object: the one the manager recorded, else the
  ///        `component_owner` userdata (unset on components loaded from disk).
  object* owning_object() const;
  /// @brief Record the owning object (the manager does when tracking).
  void set_owning_object(object* obj) { object_ = obj; }

 private:
  std::weak_ptr<network_component_host> host_;
  object* object_ = nullptr;
};

/// @brief Registers `"NetworkComponent"` (parent `"Component"`).
void register_network_component();

/// @brief One replicated field of a networked object (DESIGN 8.1).
struct replicated_field_ref {
  bison::key_t component{0U}; ///< component class key; 0 = the object itself
  bison::key_t field{0U};
  bool interpolated = false;
};

/**
 * @brief The fields replicated for @p obj: the object's own `Replicated`
 *        fields, then for each component (in key order) its `Replicated`
 *        fields, every serialized field for classes named in `"include"`,
 *        nothing for classes in `"exclude"`. `NetworkComponent` and
 *        `ScriptComponent` (whose `net` map is handled per entry) are never
 *        listed. Empty when @p obj has no `NetworkComponent`.
 */
std::vector<replicated_field_ref> replicated_fields(const object& obj);

/// @brief The `Replicated` fields a class declares, walking its parents.
std::vector<replicated_field_ref> class_replicated_fields(bison::key_t klass);

/// @brief Every serialized (non-structural, non-reserved) field of a class.
std::vector<replicated_field_ref> class_serialized_fields(bison::key_t klass);

} // namespace bdg::genie
