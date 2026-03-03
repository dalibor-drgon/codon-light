// Copyright (C) 2022-2026 Exaloop Inc. <https://exaloop.io>
//
// Threading primitives using C11 threads.h
// Portable: Linux/macOS/Windows (MSVC 2022+), Emscripten (-sUSE_PTHREADS),
// and Zephyr POSIX compatibility layer.

#include "lib.h"

extern "C" {
#include <threads.h>
#include <time.h>
#include <stdint.h>
#include <stdbool.h>
}

#include <atomic>
#include <gc.h>

// External lock functions defined in lib.cpp
extern "C" {
  extern bool seq_lock_acquire(void *lock, bool block, double timeout);
  extern void seq_lock_release(void *lock);
  extern bool seq_rlock_acquire(void *lock, bool block, double timeout);
  extern void seq_rlock_release(void *lock);
}

// Silence unused-but-set warnings for the GC path
#define USE_STANDARD_MALLOC 0

// ---------------------------------------------------------------------------
// Internal helpers
// ---------------------------------------------------------------------------

static void deadline_from_now(double secs, struct timespec *ts) {
  clock_gettime(CLOCK_REALTIME, ts);
  long long ns = (long long)(secs * 1e9);
  ts->tv_sec  += (time_t)(ns / 1000000000LL);
  ts->tv_nsec += (long)(ns % 1000000000LL);
  if (ts->tv_nsec >= 1000000000L) {
    ts->tv_sec++;
    ts->tv_nsec -= 1000000000L;
  }
}

// ---------------------------------------------------------------------------
// Thread global state
// ---------------------------------------------------------------------------

struct seq_thread_ctx {
  thrd_t              thread;
  void              (*fn)(void *);
  void               *data;
  bool                daemon;
  std::atomic<bool>   started{false};
  std::atomic<bool>   finished{false};
  std::atomic<bool>   joined{false};
  int64_t             ident;
  mtx_t               state_mtx;
  cnd_t               finished_cnd;
  seq_thread_ctx     *next;
  seq_thread_ctx     *prev;
};

static once_flag                g_init_flag = ONCE_FLAG_INIT;
static mtx_t                    g_threads_mtx;
static seq_thread_ctx          *g_threads_head = nullptr;
static std::atomic<int>         g_active_count{0};
static int64_t                  g_main_thread_id = 1;
static std::atomic<int64_t>     g_ident_counter{2};  // main thread = 1
static size_t                   g_stack_size = 0;    // 0 = platform default

static void g_init_once(void) {
  mtx_init(&g_threads_mtx, mtx_plain);
}

static void g_ensure_init(void) {
  call_once(&g_init_flag, g_init_once);
}

static void g_register(seq_thread_ctx *ctx) {
  mtx_lock(&g_threads_mtx);
  ctx->next = g_threads_head;
  ctx->prev = nullptr;
  if (g_threads_head) g_threads_head->prev = ctx;
  g_threads_head = ctx;
  g_active_count.fetch_add(1, std::memory_order_relaxed);
  mtx_unlock(&g_threads_mtx);
}

static void g_unregister(seq_thread_ctx *ctx) {
  mtx_lock(&g_threads_mtx);
  if (ctx->prev) ctx->prev->next = ctx->next;
  else           g_threads_head  = ctx->next;
  if (ctx->next) ctx->next->prev = ctx->prev;
  g_active_count.fetch_sub(1, std::memory_order_relaxed);
  mtx_unlock(&g_threads_mtx);
}

// ---------------------------------------------------------------------------
// Thread
// ---------------------------------------------------------------------------

static int thread_trampoline(void *arg) {
  seq_thread_ctx *ctx = (seq_thread_ctx *)arg;

#if !USE_STANDARD_MALLOC
  GC_stack_base sb;
  GC_get_stack_base(&sb);
  GC_register_my_thread(&sb);
#endif

  ctx->fn(ctx->data);

  // Mark finished and wake any joiners
  ctx->finished.store(true, std::memory_order_release);
  mtx_lock(&ctx->state_mtx);
  cnd_broadcast(&ctx->finished_cnd);
  mtx_unlock(&ctx->state_mtx);

  g_unregister(ctx);

#if !USE_STANDARD_MALLOC
  GC_unregister_my_thread();
#endif

  return 0;
}

// Create and immediately spawn a new thread.
// fn : void(*)(void*)  – trampoline dispatching the Codon closure
// data: closure pointer (GC-managed, allocated by caller)
// Returns opaque handle (seq_thread_ctx*) or NULL on failure.
SEQ_FUNC void *seq_thr_start(void *fn, void *data, bool daemon) {
  g_ensure_init();

  seq_thread_ctx *ctx =
      (seq_thread_ctx *)seq_alloc_uncollectable(sizeof(seq_thread_ctx));
  ctx->fn    = (void (*)(void *))fn;
  ctx->data  = data;
  ctx->daemon = daemon;
  ctx->ident = g_ident_counter.fetch_add(1, std::memory_order_relaxed);
  ctx->next  = nullptr;
  ctx->prev  = nullptr;
  new (&ctx->started)  std::atomic<bool>{false};
  new (&ctx->finished) std::atomic<bool>{false};
  new (&ctx->joined)   std::atomic<bool>{false};
  mtx_init(&ctx->state_mtx, mtx_plain | mtx_timed);
  cnd_init(&ctx->finished_cnd);

  ctx->started.store(true, std::memory_order_release);
  g_register(ctx);

  if (thrd_create(&ctx->thread, thread_trampoline, ctx) != thrd_success) {
    g_unregister(ctx);
    ctx->finished.store(true, std::memory_order_release);
    return nullptr;
  }
  return (void *)ctx;
}

// Join thread.  timeout < 0 → block indefinitely; timeout >= 0 → timed wait.
// Returns true if thread finished within the deadline.
SEQ_FUNC bool seq_thr_join(void *handle, double timeout) {
  if (!handle) return false;
  seq_thread_ctx *ctx = (seq_thread_ctx *)handle;
  if (!ctx->started.load(std::memory_order_acquire)) return false;
  if (ctx->joined.load(std::memory_order_acquire))   return true;

  if (!ctx->finished.load(std::memory_order_acquire)) {
    if (timeout < 0.0) {
      mtx_lock(&ctx->state_mtx);
      while (!ctx->finished.load(std::memory_order_acquire))
        cnd_wait(&ctx->finished_cnd, &ctx->state_mtx);
      mtx_unlock(&ctx->state_mtx);
    } else {
      struct timespec ts;
      deadline_from_now(timeout, &ts);
      mtx_lock(&ctx->state_mtx);
      while (!ctx->finished.load(std::memory_order_acquire)) {
        if (cnd_timedwait(&ctx->finished_cnd, &ctx->state_mtx, &ts)
            == thrd_timedout) {
          mtx_unlock(&ctx->state_mtx);
          return false;
        }
      }
      mtx_unlock(&ctx->state_mtx);
    }
  }

  // Ensure thrd_join called exactly once
  bool expected = false;
  if (ctx->joined.compare_exchange_strong(expected, true)) {
    int res;
    thrd_join(ctx->thread, &res);
  }
  return true;
}

SEQ_FUNC bool seq_thr_is_alive(void *handle) {
  if (!handle) return false;
  seq_thread_ctx *ctx = (seq_thread_ctx *)handle;
  return ctx->started.load(std::memory_order_acquire) &&
        !ctx->finished.load(std::memory_order_acquire);
}

SEQ_FUNC int64_t seq_thr_get_id(void *handle) {
  if (!handle) return 0;
  return ((seq_thread_ctx *)handle)->ident;
}

SEQ_FUNC int64_t seq_thr_self_id(void) {
  g_ensure_init();
  thrd_t self = thrd_current();
  mtx_lock(&g_threads_mtx);
  for (seq_thread_ctx *c = g_threads_head; c; c = c->next) {
    if (thrd_equal(c->thread, self)) {
      int64_t id = c->ident;
      mtx_unlock(&g_threads_mtx);
      return id;
    }
  }
  mtx_unlock(&g_threads_mtx);
  return g_main_thread_id;
}

SEQ_FUNC int64_t seq_thr_main_id(void) {
  g_ensure_init();
  return g_main_thread_id;
}

// Returns count of *non-daemon* background threads + 1 (main).
SEQ_FUNC int seq_thr_active_count(void) {
  g_ensure_init();
  return g_active_count.load(std::memory_order_relaxed) + 1;
}

// Get or set default stack size (bytes).  new_size < 0 → query only.
SEQ_FUNC int64_t seq_thr_stack_size(int64_t new_size) {
  g_ensure_init();
  int64_t old = (int64_t)g_stack_size;
  if (new_size >= 0) g_stack_size = (size_t)new_size;
  return old;
}

// ---------------------------------------------------------------------------
// Condition variable
// ---------------------------------------------------------------------------

struct seq_cond_ctx {
  void  *ext_lock;   // wrapped Lock or RLock
  bool   is_rlock;
  mtx_t  cond_mtx;  // internal mutex: held between ext_lock release & cnd_wait
  cnd_t  cond_var;
};

SEQ_FUNC void *seq_cond_new(void *ext_lock, bool is_rlock) {
  seq_cond_ctx *c =
      (seq_cond_ctx *)seq_alloc_atomic(sizeof(seq_cond_ctx));
  c->ext_lock = ext_lock;
  c->is_rlock = is_rlock;
  mtx_init(&c->cond_mtx, mtx_plain | mtx_timed);
  cnd_init(&c->cond_var);
  return (void *)c;
}

SEQ_FUNC bool seq_cond_acquire(void *cond, bool block, double timeout) {
  seq_cond_ctx *c = (seq_cond_ctx *)cond;
  if (c->is_rlock)
    return seq_rlock_acquire(c->ext_lock, block, timeout);
  return seq_lock_acquire(c->ext_lock, block, timeout);
}

SEQ_FUNC void seq_cond_release(void *cond) {
  seq_cond_ctx *c = (seq_cond_ctx *)cond;
  if (c->is_rlock)
    seq_rlock_release(c->ext_lock);
  else
    seq_lock_release(c->ext_lock);
}

// Called while caller holds ext_lock.
// Atomically releases ext_lock, waits, then reacquires ext_lock.
// Returns true if notified, false on timeout.
SEQ_FUNC bool seq_cond_wait(void *cond, double timeout) {
  seq_cond_ctx *c = (seq_cond_ctx *)cond;

  // Lock internal mutex before releasing ext_lock.
  // This closes the race window between release and cnd_wait.
  mtx_lock(&c->cond_mtx);

  if (c->is_rlock)
    seq_rlock_release(c->ext_lock);
  else
    seq_lock_release(c->ext_lock);

  bool notified;
  if (timeout < 0.0) {
    cnd_wait(&c->cond_var, &c->cond_mtx);
    notified = true;
  } else {
    struct timespec ts;
    deadline_from_now(timeout, &ts);
    notified = (cnd_timedwait(&c->cond_var, &c->cond_mtx, &ts) != thrd_timedout);
  }

  mtx_unlock(&c->cond_mtx);

  // Reacquire ext_lock before returning to caller
  if (c->is_rlock)
    seq_rlock_acquire(c->ext_lock, true, -1.0);
  else
    seq_lock_acquire(c->ext_lock, true, -1.0);

  return notified;
}

SEQ_FUNC void seq_cond_notify(void *cond, int n) {
  seq_cond_ctx *c = (seq_cond_ctx *)cond;
  mtx_lock(&c->cond_mtx);
  for (int i = 0; i < n; ++i)
    cnd_signal(&c->cond_var);
  mtx_unlock(&c->cond_mtx);
}

SEQ_FUNC void seq_cond_notify_all(void *cond) {
  seq_cond_ctx *c = (seq_cond_ctx *)cond;
  mtx_lock(&c->cond_mtx);
  cnd_broadcast(&c->cond_var);
  mtx_unlock(&c->cond_mtx);
}

// ---------------------------------------------------------------------------
// Semaphore (also serves BoundedSemaphore when max_val >= 0)
// ---------------------------------------------------------------------------

struct seq_sem_ctx {
  int   value;
  int   max_val;  // -1 = unbounded
  mtx_t mtx;
  cnd_t cond;
};

SEQ_FUNC void *seq_sem_new(int value, int max_val) {
  seq_sem_ctx *s =
      (seq_sem_ctx *)seq_alloc_atomic(sizeof(seq_sem_ctx));
  s->value   = value;
  s->max_val = max_val;
  mtx_init(&s->mtx, mtx_plain | mtx_timed);
  cnd_init(&s->cond);
  return (void *)s;
}

SEQ_FUNC bool seq_sem_acquire(void *sem, bool block, double timeout) {
  seq_sem_ctx *s = (seq_sem_ctx *)sem;
  mtx_lock(&s->mtx);

  if (!block) {
    bool ok = s->value > 0;
    if (ok) s->value--;
    mtx_unlock(&s->mtx);
    return ok;
  }

  if (timeout < 0.0) {
    while (s->value <= 0)
      cnd_wait(&s->cond, &s->mtx);
  } else {
    struct timespec ts;
    deadline_from_now(timeout, &ts);
    while (s->value <= 0) {
      if (cnd_timedwait(&s->cond, &s->mtx, &ts) == thrd_timedout) {
        if (s->value <= 0) { mtx_unlock(&s->mtx); return false; }
        break;
      }
    }
  }

  s->value--;
  mtx_unlock(&s->mtx);
  return true;
}

// Returns false if bounded semaphore would exceed its initial value.
SEQ_FUNC bool seq_sem_release(void *sem) {
  seq_sem_ctx *s = (seq_sem_ctx *)sem;
  mtx_lock(&s->mtx);
  if (s->max_val >= 0 && s->value >= s->max_val) {
    mtx_unlock(&s->mtx);
    return false;  // caller must raise ValueError
  }
  s->value++;
  cnd_signal(&s->cond);
  mtx_unlock(&s->mtx);
  return true;
}

SEQ_FUNC int seq_sem_get_value(void *sem) {
  seq_sem_ctx *s = (seq_sem_ctx *)sem;
  mtx_lock(&s->mtx);
  int v = s->value;
  mtx_unlock(&s->mtx);
  return v;
}

// ---------------------------------------------------------------------------
// Event
// ---------------------------------------------------------------------------

struct seq_event_ctx {
  bool  flag;
  mtx_t mtx;
  cnd_t cond;
};

SEQ_FUNC void *seq_event_new(void) {
  seq_event_ctx *e =
      (seq_event_ctx *)seq_alloc_atomic(sizeof(seq_event_ctx));
  e->flag = false;
  mtx_init(&e->mtx, mtx_plain | mtx_timed);
  cnd_init(&e->cond);
  return (void *)e;
}

SEQ_FUNC void seq_event_set(void *ev) {
  seq_event_ctx *e = (seq_event_ctx *)ev;
  mtx_lock(&e->mtx);
  e->flag = true;
  cnd_broadcast(&e->cond);
  mtx_unlock(&e->mtx);
}

SEQ_FUNC void seq_event_clear(void *ev) {
  seq_event_ctx *e = (seq_event_ctx *)ev;
  mtx_lock(&e->mtx);
  e->flag = false;
  mtx_unlock(&e->mtx);
}

SEQ_FUNC bool seq_event_is_set(void *ev) {
  seq_event_ctx *e = (seq_event_ctx *)ev;
  mtx_lock(&e->mtx);
  bool v = e->flag;
  mtx_unlock(&e->mtx);
  return v;
}

// Returns true when flag becomes set, false on timeout.
SEQ_FUNC bool seq_event_wait(void *ev, double timeout) {
  seq_event_ctx *e = (seq_event_ctx *)ev;
  mtx_lock(&e->mtx);

  if (e->flag) { mtx_unlock(&e->mtx); return true; }

  if (timeout < 0.0) {
    while (!e->flag)
      cnd_wait(&e->cond, &e->mtx);
  } else {
    struct timespec ts;
    deadline_from_now(timeout, &ts);
    while (!e->flag) {
      if (cnd_timedwait(&e->cond, &e->mtx, &ts) == thrd_timedout) {
        bool ok = e->flag;
        mtx_unlock(&e->mtx);
        return ok;
      }
    }
  }

  mtx_unlock(&e->mtx);
  return true;
}

// ---------------------------------------------------------------------------
// Barrier  (two-phase: enter → [action in Codon] → release)
// ---------------------------------------------------------------------------
//
//  seq_barrier_enter  – all parties call this; the "last" thread gets -2,
//                       all earlier threads block until seq_barrier_release.
//  seq_barrier_release – called by the -2 thread after its optional action.
//                        Pass broken=true to abort.
//
// Normal return values from seq_barrier_enter: 0 .. parties-2 (first .. last-1)
// Special:  -1 = BrokenBarrierError,  -2 = action/release thread
// ---------------------------------------------------------------------------

struct seq_barrier_ctx {
  int   parties;
  int   n_waiting;
  int   phase;
  bool  broken;
  mtx_t mtx;
  cnd_t cond;
};

SEQ_FUNC void *seq_barrier_new(int parties) {
  seq_barrier_ctx *b =
      (seq_barrier_ctx *)seq_alloc_atomic(sizeof(seq_barrier_ctx));
  b->parties  = parties;
  b->n_waiting = 0;
  b->phase    = 0;
  b->broken   = false;
  mtx_init(&b->mtx, mtx_plain | mtx_timed);
  cnd_init(&b->cond);
  return (void *)b;
}

// Phase 1: arrive.
// Returns:  -1 broken,  -2 last/action thread,  0..parties-2 earlier threads.
SEQ_FUNC int seq_barrier_enter(void *barrier, double timeout) {
  seq_barrier_ctx *b = (seq_barrier_ctx *)barrier;
  mtx_lock(&b->mtx);

  if (b->broken) {
    mtx_unlock(&b->mtx);
    return -1;
  }

  int my_index = b->n_waiting;  // 0-based arrival index
  b->n_waiting++;

  if (b->n_waiting == b->parties) {
    // Last thread – caller is responsible for action + release
    mtx_unlock(&b->mtx);
    return -2;
  }

  int cur_phase = b->phase;

  if (timeout < 0.0) {
    while (b->phase == cur_phase && !b->broken)
      cnd_wait(&b->cond, &b->mtx);
  } else {
    struct timespec ts;
    deadline_from_now(timeout, &ts);
    while (b->phase == cur_phase && !b->broken) {
      if (cnd_timedwait(&b->cond, &b->mtx, &ts) == thrd_timedout) {
        if (b->phase == cur_phase) {
          b->broken = true;
          b->n_waiting--;
          cnd_broadcast(&b->cond);
          mtx_unlock(&b->mtx);
          return -1;
        }
        break;
      }
    }
  }

  bool is_broken = b->broken;
  mtx_unlock(&b->mtx);
  return is_broken ? -1 : my_index;
}

// Phase 2: called by the action thread (-2) to release all waiters.
SEQ_FUNC void seq_barrier_release(void *barrier, bool broken) {
  seq_barrier_ctx *b = (seq_barrier_ctx *)barrier;
  mtx_lock(&b->mtx);
  if (broken) {
    b->broken = true;
  } else {
    b->phase++;
    b->n_waiting = 0;
  }
  cnd_broadcast(&b->cond);
  mtx_unlock(&b->mtx);
}

SEQ_FUNC void seq_barrier_reset(void *barrier) {
  seq_barrier_ctx *b = (seq_barrier_ctx *)barrier;
  mtx_lock(&b->mtx);
  b->broken   = false;
  b->n_waiting = 0;
  b->phase++;
  cnd_broadcast(&b->cond);
  mtx_unlock(&b->mtx);
}

SEQ_FUNC void seq_barrier_abort(void *barrier) {
  seq_barrier_ctx *b = (seq_barrier_ctx *)barrier;
  mtx_lock(&b->mtx);
  b->broken = true;
  cnd_broadcast(&b->cond);
  mtx_unlock(&b->mtx);
}

SEQ_FUNC int seq_barrier_parties(void *barrier) {
  return ((seq_barrier_ctx *)barrier)->parties;
}

SEQ_FUNC int seq_barrier_n_waiting(void *barrier) {
  seq_barrier_ctx *b = (seq_barrier_ctx *)barrier;
  mtx_lock(&b->mtx);
  int n = b->n_waiting;
  mtx_unlock(&b->mtx);
  return n;
}

SEQ_FUNC bool seq_barrier_broken(void *barrier) {
  seq_barrier_ctx *b = (seq_barrier_ctx *)barrier;
  mtx_lock(&b->mtx);
  bool v = b->broken;
  mtx_unlock(&b->mtx);
  return v;
}
