// The interrupted registers in a signal handler's context, on Darwin and on Linux. uc_esr: the fault's syndrome, whose WnR bit tells a write.
#pragma once
#include <signal.h>
#include <stdint.h>
#include <sys/ucontext.h>
#ifdef __APPLE__
#define UC_X(uc, i) ((uc)->uc_mcontext->__ss.__x[i])   // x0-x28
#define UC_FP(uc) ((uc)->uc_mcontext->__ss.__fp)
#define UC_LR(uc) ((uc)->uc_mcontext->__ss.__lr)
#define UC_SP(uc) ((uc)->uc_mcontext->__ss.__sp)
#define UC_PC(uc) ((uc)->uc_mcontext->__ss.__pc)
static inline uint64_t uc_esr(const ucontext_t *uc) { return uc->uc_mcontext->__es.__esr; }
#else
#include <asm/sigcontext.h>
#define UC_X(uc, i) ((uc)->uc_mcontext.regs[i])
#define UC_FP(uc) ((uc)->uc_mcontext.regs[29])
#define UC_LR(uc) ((uc)->uc_mcontext.regs[30])
#define UC_SP(uc) ((uc)->uc_mcontext.sp)
#define UC_PC(uc) ((uc)->uc_mcontext.pc)
static inline uint64_t uc_esr(const ucontext_t *uc) {   // in one of the frame's extra records
    const uint8_t *p = uc->uc_mcontext.__reserved, *end = p + sizeof uc->uc_mcontext.__reserved;
    for (const struct _aarch64_ctx *h = (const void *)p; (const uint8_t *)h + sizeof *h <= end
        && h->magic; h = (const void *)((const uint8_t *)h + h->size))
        if (h->magic == ESR_MAGIC) return ((const struct esr_context *)h)->esr;
    return 0;
}
#endif
