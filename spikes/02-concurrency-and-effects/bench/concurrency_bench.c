#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_ACCOUNTS 64
#define MAX_THREADS 8
#define QUEUE_CAP 4096

typedef struct __attribute__((aligned(64))) {
    int64_t balance;
    uint64_t checksum;
    pthread_mutex_t mtx;
    atomic_flag spin;
} AccountSlot;

typedef struct {
    uint32_t src;
    uint32_t dst;
    int64_t amt;
} TransferOp;

typedef struct __attribute__((aligned(64))) {
    TransferOp ring[QUEUE_CAP];
    atomic_size_t head;
    atomic_size_t tail;
} WorkerQueue;

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static inline uint64_t xorshift64(uint64_t *s) {
    uint64_t x = *s;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *s = x;
    return x;
}

static inline uint64_t mix_work(uint64_t v, int iters) {
    for (int i = 0; i < iters; i++) {
        v ^= v >> 30;
        v *= 0xbf58476d1ce4e5b9ULL;
        v ^= v >> 27;
        v *= 0x94d049bb133111ebULL;
        v ^= v >> 31;
    }
    return v;
}

static inline void spin_lock(atomic_flag *f) {
    while (atomic_flag_test_and_set_explicit(f, memory_order_acquire)) {
#if defined(__aarch64__)
        __asm__ volatile("yield");
#endif
    }
}

static inline void spin_unlock(atomic_flag *f) {
    atomic_flag_clear_explicit(f, memory_order_release);
}

typedef struct {
    AccountSlot *accounts;
    pthread_mutex_t *global_mtx;
    int n_accounts;
    int ops;
    int work_iters;
    uint64_t seed;
    int mode;
} BenchArg;

static inline void apply_transfer(AccountSlot *accounts, uint32_t a, uint32_t b, int work_iters) {
    if (accounts[a].balance >= 1) {
        accounts[a].balance -= 1;
        accounts[b].balance += 1;
    }
    if (work_iters > 0) {
        uint64_t h = mix_work(accounts[a].checksum ^ (uint64_t)accounts[a].balance ^ (uint64_t)b, work_iters);
        accounts[a].checksum = h;
        accounts[b].checksum ^= h;
    }
}

static void *worker_direct(void *ptr) {
    BenchArg *arg = (BenchArg *)ptr;
    uint64_t rng = arg->seed;
    int n = arg->n_accounts;
    for (int i = 0; i < arg->ops; i++) {
        uint32_t a = (uint32_t)(xorshift64(&rng) % (uint64_t)n);
        uint32_t b = (uint32_t)(xorshift64(&rng) % (uint64_t)(n - 1));
        if (b >= a) {
            b += 1;
        }
        uint32_t lo = a < b ? a : b;
        uint32_t hi = a < b ? b : a;
        if (arg->mode == 0) {
            pthread_mutex_lock(arg->global_mtx);
            apply_transfer(arg->accounts, a, b, arg->work_iters);
            pthread_mutex_unlock(arg->global_mtx);
        } else if (arg->mode == 1) {
            pthread_mutex_lock(&arg->accounts[lo].mtx);
            pthread_mutex_lock(&arg->accounts[hi].mtx);
            apply_transfer(arg->accounts, a, b, arg->work_iters);
            pthread_mutex_unlock(&arg->accounts[hi].mtx);
            pthread_mutex_unlock(&arg->accounts[lo].mtx);
        } else {
            spin_lock(&arg->accounts[lo].spin);
            spin_lock(&arg->accounts[hi].spin);
            apply_transfer(arg->accounts, a, b, arg->work_iters);
            spin_unlock(&arg->accounts[hi].spin);
            spin_unlock(&arg->accounts[lo].spin);
        }
    }
    return NULL;
}

typedef struct {
    AccountSlot *accounts;
    WorkerQueue *queue;
    int work_iters;
    atomic_int *done_producing;
    atomic_long *completed;
} QueuedArg;

static void *worker_queued(void *ptr) {
    QueuedArg *arg = (QueuedArg *)ptr;
    WorkerQueue *q = arg->queue;
    long local_done = 0;
    for (;;) {
        size_t head = atomic_load_explicit(&q->head, memory_order_relaxed);
        size_t tail = atomic_load_explicit(&q->tail, memory_order_acquire);
        if (head == tail) {
            if (atomic_load_explicit(arg->done_producing, memory_order_acquire)) {
                break;
            }
#if defined(__aarch64__)
            __asm__ volatile("yield");
#endif
            continue;
        }
        TransferOp op = q->ring[head & (QUEUE_CAP - 1)];
        atomic_store_explicit(&q->head, head + 1, memory_order_release);
        uint32_t lo = op.src < op.dst ? op.src : op.dst;
        uint32_t hi = op.src < op.dst ? op.dst : op.src;
        pthread_mutex_lock(&arg->accounts[lo].mtx);
        pthread_mutex_lock(&arg->accounts[hi].mtx);
        apply_transfer(arg->accounts, op.src, op.dst, arg->work_iters);
        pthread_mutex_unlock(&arg->accounts[hi].mtx);
        pthread_mutex_unlock(&arg->accounts[lo].mtx);
        local_done++;
    }
    atomic_fetch_add_explicit(arg->completed, local_done, memory_order_relaxed);
    return NULL;
}

static void init_accounts(AccountSlot *accounts, int n_accounts) {
    for (int i = 0; i < n_accounts; i++) {
        accounts[i].balance = 1000000;
        accounts[i].checksum = (uint64_t)(i + 1) * 0x9e3779b97f4a7c15ULL;
        pthread_mutex_init(&accounts[i].mtx, NULL);
        atomic_flag_clear(&accounts[i].spin);
    }
}

static void verify_conservation(AccountSlot *accounts, int n_accounts, const char *label) {
    int64_t sum = 0;
    for (int i = 0; i < n_accounts; i++) {
        if (accounts[i].balance < 0) {
            fprintf(stderr, "FAIL %s: negative balance on %d\n", label, i);
            exit(1);
        }
        sum += accounts[i].balance;
    }
    int64_t expected = (int64_t)n_accounts * 1000000;
    if (sum != expected) {
        fprintf(stderr, "FAIL %s: sum %lld != expected %lld\n", label, (long long)sum, (long long)expected);
        exit(1);
    }
}

static double run_direct(int mode, int n_threads, int n_accounts, int ops_total, int work_iters) {
    AccountSlot accounts[MAX_ACCOUNTS];
    pthread_mutex_t global_mtx = PTHREAD_MUTEX_INITIALIZER;
    init_accounts(accounts, n_accounts);
    pthread_t threads[MAX_THREADS];
    BenchArg args[MAX_THREADS];
    int per_thread = ops_total / n_threads;
    double t0 = now_sec();
    for (int i = 0; i < n_threads; i++) {
        args[i].accounts = accounts;
        args[i].global_mtx = &global_mtx;
        args[i].n_accounts = n_accounts;
        args[i].ops = per_thread;
        args[i].work_iters = work_iters;
        args[i].seed = 0x9e3779b97f4a7c15ULL ^ (uint64_t)(i + 1) * 0xbf58476d1ce4e5b9ULL;
        args[i].mode = mode;
        pthread_create(&threads[i], NULL, worker_direct, &args[i]);
    }
    for (int i = 0; i < n_threads; i++) {
        pthread_join(threads[i], NULL);
    }
    double dt = now_sec() - t0;
    verify_conservation(accounts, n_accounts, "direct");
    return (double)(per_thread * n_threads) / dt / 1e6;
}

static double run_queued(int n_threads, int n_accounts, int ops_total, int work_iters) {
    AccountSlot accounts[MAX_ACCOUNTS];
    WorkerQueue queues[MAX_THREADS];
    QueuedArg qargs[MAX_THREADS];
    pthread_t threads[MAX_THREADS];
    atomic_int done = 0;
    atomic_long completed = 0;
    init_accounts(accounts, n_accounts);
    for (int i = 0; i < n_threads; i++) {
        atomic_init(&queues[i].head, 0);
        atomic_init(&queues[i].tail, 0);
        qargs[i].accounts = accounts;
        qargs[i].queue = &queues[i];
        qargs[i].work_iters = work_iters;
        qargs[i].done_producing = &done;
        qargs[i].completed = &completed;
        pthread_create(&threads[i], NULL, worker_queued, &qargs[i]);
    }
    uint64_t rng = 0x123456789abcdefULL;
    double t0 = now_sec();
    for (int i = 0; i < ops_total; i++) {
        uint32_t a = (uint32_t)(xorshift64(&rng) % (uint64_t)n_accounts);
        uint32_t b = (uint32_t)(xorshift64(&rng) % (uint64_t)(n_accounts - 1));
        if (b >= a) {
            b += 1;
        }
        WorkerQueue *q = &queues[i % n_threads];
        for (;;) {
            size_t tail = atomic_load_explicit(&q->tail, memory_order_relaxed);
            size_t head = atomic_load_explicit(&q->head, memory_order_acquire);
            if (tail - head < QUEUE_CAP) {
                q->ring[tail & (QUEUE_CAP - 1)] = (TransferOp){a, b, 1};
                atomic_store_explicit(&q->tail, tail + 1, memory_order_release);
                break;
            }
#if defined(__aarch64__)
            __asm__ volatile("yield");
#endif
        }
    }
    atomic_store_explicit(&done, 1, memory_order_release);
    for (int i = 0; i < n_threads; i++) {
        pthread_join(threads[i], NULL);
    }
    double dt = now_sec() - t0;
    if (atomic_load(&completed) != ops_total) {
        fprintf(stderr, "FAIL queued: completed %ld != %d\n", atomic_load(&completed), ops_total);
        exit(1);
    }
    verify_conservation(accounts, n_accounts, "queued");
    return (double)ops_total / dt / 1e6;
}

static double median3(double a, double b, double c) {
    if ((a <= b && b <= c) || (c <= b && b <= a)) {
        return b;
    }
    if ((b <= a && a <= c) || (c <= a && a <= b)) {
        return a;
    }
    return c;
}

int main(void) {
    int thread_counts[4] = {1, 2, 4, 8};
    struct {
        const char *name;
        int accounts;
        int ops;
        int work;
    } scenarios[3] = {
        {"tiny_op_low_cont", 64, 1000000, 0},
        {"tiny_op_high_cont", 8, 1000000, 0},
        {"realistic_kv_64", 64, 400000, 64},
    };
    printf("scenario,accounts,threads,global_mutex_mops,ordered_cown_mtx_mops,boc_spin_mops,boc_queued_mops\n");
    for (int s = 0; s < 3; s++) {
        for (int t = 0; t < 4; t++) {
            int nth = thread_counts[t];
            double g1 = run_direct(0, nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);
            double o1 = run_direct(1, nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);
            double b1 = run_direct(2, nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);
            double q1 = run_queued(nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);

            double g2 = run_direct(0, nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);
            double o2 = run_direct(1, nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);
            double b2 = run_direct(2, nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);
            double q2 = run_queued(nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);

            double g3 = run_direct(0, nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);
            double o3 = run_direct(1, nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);
            double b3 = run_direct(2, nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);
            double q3 = run_queued(nth, scenarios[s].accounts, scenarios[s].ops, scenarios[s].work);

            printf(
                "%s,%d,%d,%.2f,%.2f,%.2f,%.2f\n",
                scenarios[s].name,
                scenarios[s].accounts,
                nth,
                median3(g1, g2, g3),
                median3(o1, o2, o3),
                median3(b1, b2, b3),
                median3(q1, q2, q3)
            );
        }
    }
    return 0;
}
