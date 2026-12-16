/* Sets a thread's uclamp.min/max with sched_setattr, keeping its policy and priority (runtime experiment tool;
 * the setting dies with the thread or a reboot).
 *   uclamp <tid> <min 0-1024> [max 0-1024]      uclamp <tid>   (prints policy, priority, uclamp) */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/syscall.h>
struct attr { uint32_t size, policy; uint64_t flags; int32_t nice; uint32_t prio; uint64_t rt, dl, per; uint32_t umin, umax; };
#define KEEP_ALL 0x18 /* SCHED_FLAG_KEEP_POLICY | SCHED_FLAG_KEEP_PARAMS */
#define UCLAMP_MIN 0x20
#define UCLAMP_MAX 0x40
int main(int argc, char **argv)
{
    if (argc < 2) { fputs("usage: uclamp <tid> [min [max]]\n", stderr); return 2; }
    int tid = atoi(argv[1]);
    struct attr a = { .size = sizeof a };
    if (argc == 2) {
        if (syscall(SYS_sched_getattr, tid, &a, sizeof a, 0)) { perror("sched_getattr"); return 1; }
        printf("%d policy=%u prio=%u nice=%d uclamp=%u..%u\n", tid, a.policy, a.prio, a.nice, a.umin, a.umax);
        return 0;
    }
    a.flags = KEEP_ALL | UCLAMP_MIN; a.umin = atoi(argv[2]);
    if (argc > 3) { a.flags |= UCLAMP_MAX; a.umax = atoi(argv[3]); }
    if (syscall(SYS_sched_setattr, tid, &a, 0)) { perror("sched_setattr"); return 1; }
    return 0;
}
