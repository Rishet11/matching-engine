// Order-id -> handle index policies (the "id map" axis of the ablation).
//   StdIdMap   std::unordered_map (node-based: one allocation per insert)
//   FlatIdMap  open-addressing FlatHashMap (no allocation after construction)
// Interface: find(id) -> Handle* or nullptr, insert(id, h) -> bool,
//            erase(id) -> bool, size(), growth_count(), for_each(f(id, h)).
#pragma once

#include <unordered_map>

#include "me/flat_hash_map.hpp"
#include "me/types.hpp"

namespace me {

template <class Handle>
class StdIdMap {
 public:
  explicit StdIdMap(std::size_t expected) { map_.reserve(expected); }
  Handle* find(OrderId id) {
    auto it = map_.find(id);
    return it == map_.end() ? nullptr : &it->second;
  }
  bool insert(OrderId id, const Handle& h) { return map_.emplace(id, h).second; }
  bool erase(OrderId id) { return map_.erase(id) != 0; }
  std::size_t size() const noexcept { return map_.size(); }
  std::size_t growth_count() const noexcept { return 0; }
  template <class F>
  void for_each(F&& f) const {
    for (const auto& [k, v] : map_) f(k, v);
  }

 private:
  std::unordered_map<OrderId, Handle> map_;
};

template <class Handle>
class FlatIdMap {
 public:
  explicit FlatIdMap(std::size_t expected) : map_(expected) {}
  Handle* find(OrderId id) noexcept { return map_.find(id); }
  bool insert(OrderId id, const Handle& h) { return map_.insert(id, h); }
  bool erase(OrderId id) noexcept { return map_.erase(id); }
  std::size_t size() const noexcept { return map_.size(); }
  std::size_t growth_count() const noexcept { return map_.growth_count(); }
  template <class F>
  void for_each(F&& f) const {
    map_.for_each(f);
  }

 private:
  FlatHashMap<Handle> map_;
};

}  // namespace me
