#include <gtest/gtest.h>

#include <set>

#include "me/object_pool.hpp"

using me::ObjectPool;

namespace {
struct Obj {
  int a = 7;
  double b = 1.5;
  static inline int alive = 0;
  Obj() { ++alive; }
  ~Obj() { --alive; }
};
}  // namespace

TEST(ObjectPool, CreateDestroyReusesMemoryLifo) {
  ObjectPool<Obj> pool(4);
  Obj* a = pool.create();
  Obj* b = pool.create();
  EXPECT_NE(a, b);
  EXPECT_EQ(a->a, 7);  // value-initialized / constructed
  EXPECT_EQ(Obj::alive, 2);
  pool.destroy(a);
  EXPECT_EQ(Obj::alive, 1);
  Obj* c = pool.create();
  EXPECT_EQ(c, a);  // LIFO reuse of the hot slot
  pool.destroy(b);
  pool.destroy(c);
  EXPECT_EQ(pool.live(), 0u);
  EXPECT_EQ(Obj::alive, 0);
}

TEST(ObjectPool, PresizedPoolDoesNotGrow) {
  ObjectPool<Obj> pool(1000);
  std::vector<Obj*> v;
  for (int i = 0; i < 1000; ++i) v.push_back(pool.create());
  EXPECT_EQ(pool.growth_count(), 0u);
  EXPECT_EQ(pool.capacity(), 1000u);
  for (auto* p : v) pool.destroy(p);
}

TEST(ObjectPool, GrowsByChunkWhenExhaustedAndPointersStayValid) {
  ObjectPool<Obj> pool(8);
  std::vector<Obj*> v;
  std::set<Obj*> uniq;
  for (int i = 0; i < 100; ++i) {
    v.push_back(pool.create());
    v.back()->a = i;
    uniq.insert(v.back());
  }
  EXPECT_EQ(uniq.size(), 100u);
  EXPECT_GT(pool.growth_count(), 0u);
  for (int i = 0; i < 100; ++i) EXPECT_EQ(v[i]->a, i);  // chunks never move
  for (auto* p : v) pool.destroy(p);
  EXPECT_EQ(pool.live(), 0u);
}

TEST(ObjectPool, SlotsAreAscendingInitially) {
  ObjectPool<std::uint64_t> pool(16);
  auto* a = pool.create();
  auto* b = pool.create();
  EXPECT_EQ(b, a + 1);
  pool.destroy(a);
  pool.destroy(b);
}
