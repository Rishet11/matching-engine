// Per-price-level FIFO queue policies (the "order list" + node allocation axis
// of the ablation).
//
//   StdListQueue                std::list<OrderNode>; every node is a separate
//                               heap allocation made by the list (naive baseline)
//   IntrusiveQueue<NewDelete>   prev/next live in the order node; nodes come
//                               from new/delete
//   IntrusiveQueue<PoolAlloc>   same, nodes come from a pre-touched object pool
//                               (no allocation on the hot path)
//
// Common interface (all that Matcher relies on):
//   Queue::empty(), front(), push_back(Ctx&, OrderNode) -> Handle,
//   erase(Ctx&, Handle), pop_front(Ctx&), count(), for_each(f)
//   *handle is the Node (OrderNode fields id/qty/price/side/tag).
#pragma once

#include <cstddef>
#include <iterator>
#include <list>

#include "me/object_pool.hpp"
#include "me/types.hpp"

namespace me {

// Order data common to every node type.
struct OrderNode {
  OrderId id = 0;
  Qty qty = 0;
  Price price = 0;
  Side side = Side::Buy;
  std::uint16_t tag = 0;  // free for the user (ITCH uses it for the stock locate)
};

// ---- node allocators for intrusive nodes ----

template <class Node>
struct NewDeleteAlloc {
  static constexpr bool kFreesIndividually = true;  // owner must destroy every live node
  explicit NewDeleteAlloc(std::size_t /*capacity*/) {}
  Node* create() { return new Node(); }
  void destroy(Node* n) noexcept { delete n; }
  std::size_t growth_count() const noexcept { return 0; }
};

template <class Node>
struct PoolAlloc {
  static constexpr bool kFreesIndividually = false;  // chunks are released wholesale
  explicit PoolAlloc(std::size_t capacity) : pool_(capacity) {}
  Node* create() { return pool_.create(); }
  void destroy(Node* n) noexcept { pool_.destroy(n); }
  std::size_t growth_count() const noexcept { return pool_.growth_count(); }

 private:
  ObjectPool<Node> pool_;
};

// ---- std::list queue ----

struct StdListQueue {
  using Node = OrderNode;
  struct Ctx {
    static constexpr bool kDrain = false;  // std::list frees its own nodes
    explicit Ctx(std::size_t /*capacity*/) {}
    std::size_t growth_count() const noexcept { return 0; }
  };
  class Queue;
  using Handle = std::list<OrderNode>::iterator;

  class Queue {
   public:
    bool empty() const noexcept { return list_.empty(); }
    std::size_t count() const noexcept { return list_.size(); }
    Node& front() noexcept { return list_.front(); }
    Handle push_back(Ctx&, const OrderNode& n) {
      list_.push_back(n);
      return std::prev(list_.end());
    }
    void erase(Ctx&, Handle h) { list_.erase(h); }
    void pop_front(Ctx&) { list_.pop_front(); }
    template <class F>
    void for_each(F&& f) const {
      for (const Node& n : list_) f(n);
    }

   private:
    std::list<OrderNode> list_;
  };
};

// ---- intrusive doubly-linked queue ----

template <template <class> class AllocT>
struct IntrusiveQueue {
  struct Node : OrderNode {
    Node* prev = nullptr;
    Node* next = nullptr;
  };
  using Handle = Node*;
  struct Ctx {
    static constexpr bool kDrain = AllocT<Node>::kFreesIndividually;  // nodes still queued at teardown must be freed
    explicit Ctx(std::size_t capacity) : alloc(capacity) {}
    std::size_t growth_count() const noexcept { return alloc.growth_count(); }
    AllocT<Node> alloc;
  };

  class Queue {
   public:
    bool empty() const noexcept { return head_ == nullptr; }
    std::size_t count() const noexcept {
      std::size_t n = 0;
      for (const Node* p = head_; p; p = p->next) ++n;
      return n;
    }
    Node& front() noexcept { return *head_; }

    Handle push_back(Ctx& ctx, const OrderNode& d) {
      Node* n = ctx.alloc.create();
      static_cast<OrderNode&>(*n) = d;
      n->next = nullptr;
      n->prev = tail_;
      if (tail_) tail_->next = n;
      else head_ = n;
      tail_ = n;
      return n;
    }

    void erase(Ctx& ctx, Handle n) {
      if (n->prev) n->prev->next = n->next;
      else head_ = n->next;
      if (n->next) n->next->prev = n->prev;
      else tail_ = n->prev;
      ctx.alloc.destroy(n);
    }

    void pop_front(Ctx& ctx) { erase(ctx, head_); }

    template <class F>
    void for_each(F&& f) const {
      for (const Node* p = head_; p; p = p->next) f(*p);
    }

   private:
    Node* head_ = nullptr;
    Node* tail_ = nullptr;
  };
};

}  // namespace me
