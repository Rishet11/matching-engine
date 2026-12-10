// Fixed-size object pool with an intrusive free list.
//
//  * Memory is carved from large chunks allocated up front (capacity given at
//    construction) and fully touched, so the hot path never calls malloc and
//    never page-faults.
//  * create()/destroy() are a pointer pop/push (LIFO, so recently freed - i.e.
//    cache-warm - slots are reused first).
//  * If the pool is exhausted it adds another chunk of the same size; that is
//    the only allocation it can ever perform and is counted in growth_count().
#pragma once

#include <cstddef>
#include <memory>
#include <new>
#include <vector>

namespace me {

template <class T>
class ObjectPool {
 public:
  explicit ObjectPool(std::size_t capacity = 1024) : chunk_size_(capacity ? capacity : 1) { add_chunk(); }
  ObjectPool(const ObjectPool&) = delete;
  ObjectPool& operator=(const ObjectPool&) = delete;
  // Objects still alive at destruction are not destroyed (their memory is
  // released with the chunks); owners are expected to destroy() them.
  ~ObjectPool() = default;

  T* create() {
    if (!free_) {
      add_chunk();
      ++growths_;
    }
    Slot* s = free_;
    free_ = s->next;
    ++live_;
    return ::new (static_cast<void*>(s->storage)) T();
  }

  void destroy(T* p) noexcept {
    p->~T();
    Slot* s = reinterpret_cast<Slot*>(p);
    s->next = free_;
    free_ = s;
    --live_;
  }

  std::size_t live() const noexcept { return live_; }
  std::size_t capacity() const noexcept { return chunks_.size() * chunk_size_; }
  std::size_t growth_count() const noexcept { return growths_; }

 private:
  union Slot {
    Slot* next;
    alignas(T) unsigned char storage[sizeof(T)];
  };

  void add_chunk() {
    chunks_.emplace_back(new Slot[chunk_size_]);
    Slot* base = chunks_.back().get();
    // Thread the free list in ascending address order; this also touches
    // (pre-faults) every page of the chunk.
    for (std::size_t i = 0; i + 1 < chunk_size_; ++i) base[i].next = &base[i + 1];
    base[chunk_size_ - 1].next = free_;
    free_ = base;
  }

  std::size_t chunk_size_;
  std::vector<std::unique_ptr<Slot[]>> chunks_;
  Slot* free_ = nullptr;
  std::size_t live_ = 0;
  std::size_t growths_ = 0;
};

}  // namespace me
