// The interrupted registers in a signal handler's context, on Darwin and on Linux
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
#else
#define UC_X(uc, i) ((uc)->uc_mcontext.regs[i])
#define UC_FP(uc) ((uc)->uc_mcontext.regs[29])
#define UC_LR(uc) ((uc)->uc_mcontext.regs[30])
#define UC_SP(uc) ((uc)->uc_mcontext.sp)
#define UC_PC(uc) ((uc)->uc_mcontext.pc)
#endif
