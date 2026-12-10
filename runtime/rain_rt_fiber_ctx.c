#include "rain_rt_internal.h"

#if defined(__x86_64__)







RAIN_FIBER_NOINSTRUMENT __attribute__((naked, noinline))
static void rain_fiber_swap_regs(Rain_FiberRegs *save __attribute__((unused)),
                                 const Rain_FiberRegs *load __attribute__((unused))) {
    __asm__(
#ifdef __CET__
            "endbr64\n"
#endif
            "movq %rsp,  0(%rdi)\n"
            "movq %rbx,  8(%rdi)\n"
            "movq %rbp, 16(%rdi)\n"
            "movq %r12, 24(%rdi)\n"
            "movq %r13, 32(%rdi)\n"
            "movq %r14, 40(%rdi)\n"
            "movq %r15, 48(%rdi)\n"
            "stmxcsr   56(%rdi)\n"
            "fnstcw    60(%rdi)\n"
            "movq  8(%rsi), %rbx\n"
            "movq 16(%rsi), %rbp\n"
            "movq 24(%rsi), %r12\n"
            "movq 32(%rsi), %r13\n"
            "movq 40(%rsi), %r14\n"
            "movq 48(%rsi), %r15\n"
            "ldmxcsr   56(%rsi)\n"
            "fldcw     60(%rsi)\n"
            "movq  0(%rsi), %rsp\n"
            "retq");
}
static inline void rain_fiber_seed_regs(Rain_FiberRegs *regs, uint8_t *top,
                                         void (*trampoline)(void)) {
    uintptr_t *frame = (uintptr_t *)top - 2;
    frame[0] = (uintptr_t)trampoline; frame[1] = 0; regs->sp = (uintptr_t)frame;
    __asm__ volatile("stmxcsr %0" : "=m"(regs->mxcsr));
    __asm__ volatile("fnstcw %0" : "=m"(regs->x87cw));
}
#elif defined(__aarch64__)






RAIN_FIBER_NOINSTRUMENT __attribute__((naked, noinline))
static void rain_fiber_swap_regs(Rain_FiberRegs *save __attribute__((unused)),
                                 const Rain_FiberRegs *load __attribute__((unused))) {
    __asm__(
#ifdef __ARM_FEATURE_BTI_DEFAULT
            "bti c\n"
#endif
            "stp x19, x20, [x0, #0]\n"
            "stp x21, x22, [x0, #16]\n"
            "stp x23, x24, [x0, #32]\n"
            "stp x25, x26, [x0, #48]\n"
            "stp x27, x28, [x0, #64]\n"
            "stp x29, x30, [x0, #80]\n"
            "mov x2, sp\n"
            "mrs x3, fpcr\n"
            "stp x2, x3, [x0, #96]\n"
            "stp d8, d9, [x0, #112]\n"
            "stp d10, d11, [x0, #128]\n"
            "stp d12, d13, [x0, #144]\n"
            "stp d14, d15, [x0, #160]\n"
            "ldp x19, x20, [x1, #0]\n"
            "ldp x21, x22, [x1, #16]\n"
            "ldp x23, x24, [x1, #32]\n"
            "ldp x25, x26, [x1, #48]\n"
            "ldp x27, x28, [x1, #64]\n"
            "ldp x29, x30, [x1, #80]\n"
            "ldp x2, x3, [x1, #96]\n"
            "msr fpcr, x3\n"
            "ldp d8, d9, [x1, #112]\n"
            "ldp d10, d11, [x1, #128]\n"
            "ldp d12, d13, [x1, #144]\n"
            "ldp d14, d15, [x1, #160]\n"
            "mov sp, x2\n"
            "ret");
}
static inline void rain_fiber_seed_regs(Rain_FiberRegs *regs, uint8_t *top,
                                         void (*trampoline)(void)) {
    regs->sp = (uintptr_t)top; regs->x19_x30[11] = (uintptr_t)trampoline;
    __asm__ volatile("mrs %0, fpcr" : "=r"(regs->fpcr));
}
#else
#error Rain fibers require x86-64 or AArch64
#endif
bool rain_fiber_stack_map(Rain_FiberStack *stack) {
    assert(stack != NULL);
    assert(stack->mapping == NULL);
    long page = sysconf(_SC_PAGESIZE);
    if (page <= 0 || page > RAIN_FIBER_STACK_BYTES) return false;
    size_t guard = (size_t)page;
    if (RAIN_FIBER_STACK_BYTES % guard != 0u) return false;
    size_t bytes = RAIN_FIBER_STACK_BYTES + 2u * guard;
    void *mapping = mmap(NULL, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (mapping == MAP_FAILED) return false;
    uint8_t *bottom = (uint8_t *)mapping + guard;
    if (mprotect(bottom, RAIN_FIBER_STACK_BYTES, PROT_READ | PROT_WRITE) != 0) {
        (void)munmap(mapping, bytes); return false;
    }
    *stack = (Rain_FiberStack){ mapping, bytes, bottom, RAIN_FIBER_STACK_BYTES };
    return true;
}
void rain_fiber_stack_unmap(Rain_FiberStack *stack) {
    assert(stack != NULL);
    assert(stack->mapping != NULL);
    if (munmap(stack->mapping, stack->mapping_size) != 0) abort();
    *stack = (Rain_FiberStack){0};
}




_Thread_local Rain_FiberContext *g_rain_fiber_target;
#ifdef RAIN_FIBER_ASAN
_Thread_local Rain_FiberContext *g_rain_fiber_source;
#endif
RAIN_FIBER_NOINSTRUMENT static inline void rain_fiber_arrive(
    Rain_FiberContext *ctx) {
#ifdef RAIN_FIBER_ASAN
    Rain_FiberContext *old = g_rain_fiber_source;
    __sanitizer_finish_switch_fiber(ctx->asan_fake, &old->bottom, &old->size);
    g_rain_fiber_source = NULL;
#endif
    errno = ctx->error;
}
RAIN_FIBER_NOINSTRUMENT static _Noreturn void rain_fiber_boot(void) {
    Rain_FiberContext *ctx = g_rain_fiber_target;
    rain_fiber_arrive(ctx);
    ctx->entry();
    abort();
}
void rain_fiber_root(Rain_FiberContext *root) {
    assert(root != NULL);
    *root = (Rain_FiberContext){0};
    g_rain_fiber_target = root;
#ifdef RAIN_FIBER_TSAN
    root->tsan_id = __tsan_get_current_fiber();
#endif
}
void rain_fiber_seed(Rain_FiberContext *ctx,
    const Rain_FiberStack *stack, void (*entry)(void)) {
    assert(ctx != NULL);
    assert(stack != NULL);
    assert(stack->bottom != NULL);
    assert(stack->size == RAIN_FIBER_STACK_BYTES);
    assert(entry != NULL);
    *ctx = (Rain_FiberContext){ .bottom = stack->bottom, .size = stack->size,
                               .entry = entry };
    rain_fiber_seed_regs(&ctx->regs, stack->bottom + stack->size, rain_fiber_boot);
#ifdef RAIN_FIBER_TSAN
    ctx->tsan_id = __tsan_create_fiber(0);
#endif
}
RAIN_FIBER_NOINSTRUMENT void rain_fiber_switch(
    Rain_FiberContext *from, Rain_FiberContext *to, bool finishing) {
    assert(from != NULL);
    assert(to != NULL);
    assert(from == g_rain_fiber_target);
    assert(from != to);
    assert(!to->ended);
    from->error = errno;
    from->ended = finishing;
    g_rain_fiber_target = to;
#ifdef RAIN_FIBER_ASAN
    g_rain_fiber_source = from;
    __sanitizer_start_switch_fiber(finishing ? NULL : &from->asan_fake,
                                   to->bottom, to->size);
#endif
#ifdef RAIN_FIBER_TSAN
    __tsan_switch_to_fiber(to->tsan_id, 0);
#endif
    rain_fiber_swap_regs(&from->regs, &to->regs);
    rain_fiber_arrive(from);
    if (finishing) abort();
}
void rain_fiber_context_destroy(Rain_FiberContext *ctx) {
    assert(ctx != NULL);
    assert(ctx->ended);
    assert(ctx->entry != NULL);
    assert(ctx != g_rain_fiber_target);
#ifdef RAIN_FIBER_ASAN
    __asan_unpoison_memory_region(ctx->bottom, ctx->size);
#endif
#ifdef RAIN_FIBER_TSAN
    __tsan_destroy_fiber(ctx->tsan_id);
#endif
    *ctx = (Rain_FiberContext){0};
}

