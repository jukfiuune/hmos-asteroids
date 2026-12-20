// pin <cpumask hex> cmd...: run cmd on the given CPUs (busybox has no taskset)
#define _GNU_SOURCE
#include <sched.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>
int main(int c, char **v) { cpu_set_t s; CPU_ZERO(&s); unsigned long m = strtoul(v[1], 0, 16);
	for (int i = 0; i < 64; i++) if (m >> i & 1) CPU_SET(i, &s);
	if (sched_setaffinity(0, sizeof s, &s)) { perror("affinity"); return 1; } execvp(v[2], v + 2); perror("exec"); return 1; }
