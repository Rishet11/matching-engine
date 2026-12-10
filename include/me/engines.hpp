// Named engine variants for the ablation study. Each row changes exactly one
// storage decision relative to the row above; all share the same Matcher logic.
//
//   Reference  (ReferenceEngine: independent naive code, std::map/std::list/unordered_map)
//   A  map levels   + std::list queue        + std::unordered_map   (reference storage, shared matcher)
//   B  ARRAY levels + std::list queue        + std::unordered_map
//   C  array levels + INTRUSIVE list (new/delete nodes) + std::unordered_map
//   D  array levels + intrusive list + OBJECT POOL      + std::unordered_map
//   E  array levels + intrusive list + object pool      + FLAT hash id map   (= final engine)
#pragma once

#include "me/matcher.hpp"
#include "me/storage/banded_levels.hpp"
#include "me/reference_engine.hpp"

namespace me {

using VariantA = Matcher<StoragePolicy<MapLevels, StdListQueue, StdIdMap>>;
using VariantB = Matcher<StoragePolicy<ArrayLevels, StdListQueue, StdIdMap>>;
using VariantC = Matcher<StoragePolicy<ArrayLevels, IntrusiveQueue<NewDeleteAlloc>, StdIdMap>>;
using VariantD = Matcher<StoragePolicy<ArrayLevels, IntrusiveQueue<PoolAlloc>, StdIdMap>>;
using VariantE = Matcher<StoragePolicy<ArrayLevels, IntrusiveQueue<PoolAlloc>, FlatIdMap>>;

// Extra differential-test candidate (not part of the performance ablation): final engine but with
// banded levels using a tiny 64-tick window, so the fallback map and re-anchoring run constantly.
using VariantBandedTiny = Matcher<StoragePolicy<TinyBandedLevels, IntrusiveQueue<PoolAlloc>, FlatIdMap>>;

using OptimizedEngine = VariantE;

}  // namespace me
