/*
 * frzkill: what the kernel does with a container whose init dies while some of its processes sit in frozen v1 freezer
 * groups (gaps.md Q16). Runs as root in scripts/kernel-frzkill-test.sh's QEMU guest, never on the phone: it makes its
 * own groups under /dev/frz (v1 freezer) and a cgroup2 group, and pid namespaces with "apps" of four threads each
 * (epoll, futex, sleep, busy counter). Prints PASS/FAIL lines.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define FRZ "/dev/frz"
#define CG2 "/sys/fs/cgroup/unified"
#define APPS 5
#define MAX 3  /* s; a namespace empties in well under one */

static volatile unsigned long *count;  /* shared: one busy counter per app */
static volatile int *ready, *hostpid;  /* shared too */
static int fails;
static int suspending;  /* system suspend cycles meanwhile */

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static int put(const char *path, const char *fmt, ...)
{
	char b[64];
	va_list a;
	int fd, n, r;

	va_start(a, fmt);
	n = vsnprintf(b, sizeof(b), fmt, a);
	va_end(a);
	fd = open(path, O_WRONLY);
	if (fd < 0)
		return -errno;
	r = write(fd, b, n) == n ? 0 : -errno;
	close(fd);
	return r;
}

static void get(const char *path, char *b, int len)
{
	int fd = open(path, O_RDONLY), n = fd < 0 ? 0 : read(fd, b, len - 1);

	b[n > 0 ? n : 0] = 0;
	b[strcspn(b, "\n")] = 0;
	if (fd >= 0)
		close(fd);
}

static const char *grp(int i, const char *f)
{
	static char b[4][96];
	static int k;

	k = (k + 1) % 4;
	snprintf(b[k], sizeof(b[k]), FRZ "/Group_%d/%s", i, f);
	return b[k];
}

static void *t_futex(void *a)
{
	static int f;
	for (;;)
		syscall(SYS_futex, &f, FUTEX_WAIT, 0, NULL, NULL, 0);
}
static void *t_sleep(void *a)
{
	for (;;)
		usleep(3000);
}
static void *t_busy(void *a)
{
	for (;;) {
		count[(long)a]++;
		if (count[(long)a] % 2000 == 0)
			sched_yield();
	}
}

static void app(int i)
{
	struct epoll_event e;
	pthread_t t;
	int ep = epoll_create1(0);
	char b[16] = "";

	/* /proc is the host's, so this is the pid outside the namespace */
	if (readlink("/proc/self", b, sizeof(b) - 1) > 0)
		hostpid[i] = atoi(b);

	pthread_create(&t, NULL, t_futex, NULL);
	pthread_create(&t, NULL, t_sleep, NULL);
	pthread_create(&t, NULL, t_busy, (void *)(long)i);
	__sync_fetch_and_add(ready, 1);
	for (;;)
		epoll_wait(ep, &e, 1, -1);
}

static int fork_app(int i)
{
	int p = fork();
	if (!p)
		app(i);
	return p;
}

/* A "guest": init of a new pid namespace, n apps, one init-like idle child. Returns init's pid; app pids in pids[]. */
static int guest(int n, int *pids)
{
	int p, i;

	*ready = 0;
	p = syscall(SYS_clone, CLONE_NEWPID | SIGCHLD, 0, 0, 0, 0);
	if (!p) {
		signal(SIGTERM, SIG_IGN);
		for (i = 0; i < n; i++)
			fork_app(i);
		for (;;)
			pause();
	}
	while (*ready < n)
		usleep(2000);
	for (i = 0; i < n; i++)
		pids[i] = hostpid[i];
	return p;
}

/*
 * 6.6's resume wakes every frozen task, so a frozen group's sleeping ones go back to their sleep: they stop again
 * before they run any code of their own, but the group reads FREEZING from then on. So with suspend that counts.
 */
static int is_frozen(const char *state)
{
	return !strcmp(state, "FROZEN") || (suspending && !strcmp(state, "FREEZING"));
}

/* Waits for p to be reaped; seconds, or -1 after max. */
static double reaped(int p, double max)
{
	double s = now();

	while (now() - s < max) {
		if (waitpid(p, NULL, WNOHANG) == p)
			return now() - s;
		usleep(1000);
	}
	return -1;
}

static int wait_frozen(const char *f)
{
	char b[32];
	double s = now();

	do {
		get(f, b, sizeof(b));
		if (is_frozen(b))
			return 1;
		usleep(2000);
	} while (now() - s < 5);
	return 0;
}

static void result(int ok, const char *fmt, ...)
{
	va_list a;

	printf("%s: ", ok ? "PASS" : "FAIL");
	va_start(a, fmt);
	vprintf(fmt, a);
	va_end(a);
	printf("\n");
	fflush(stdout);
	fails += !ok;
}

/* Kills guest init g and says how long its namespace took to empty; releases it by hand when it doesn't. */
static void teardown(int g, const char *what, double max)
{
	double t;
	int i;

	kill(g, SIGKILL);
	t = reaped(g, max);
	result(t >= 0, "%s: init reaped %s%.3f s", what, t < 0 ? "NOT within " : "in ", t < 0 ? max : t);
	if (t < 0) {
		char p[64], b[128];
		snprintf(p, sizeof(p), "/proc/%d/wchan", g);
		get(p, b, sizeof(b));
		printf("  init waits in %s\n", b);
		put(FRZ "/isulad/freezer.state", "THAWED");
		put(CG2 "/isulad/cgroup.freeze", "0");
		for (i = 0; i < APPS; i++)
			put(grp(i, "freezer.state"), "THAWED");
		t = reaped(g, MAX);
		printf("  after a manual thaw: %.3f s\n", t);
	}
}

static int freeze_app(int i, int pid)
{
	if (pid <= 1)
		exit(3);
	put(grp(i, "freezer.state"), "THAWED");
	if (put(grp(i, "cgroup.procs"), "%d", pid))
		return 0;
	put(grp(i, "freezer.state"), "FROZEN");
	return wait_frozen(grp(i, "freezer.state"));
}

/* races: freeze, thaw and moves into frozen groups while init dies */
static void race(int rounds)
{
	int pids[APPS], g, i, n, r, stuck = 0;
	double t, worst = 0;

	for (n = 0; n < rounds && !stuck; n++) {
		g = guest(APPS, pids);
		r = fork();
		if (!r) {
			unsigned s = n;
			for (;;) {
				i = rand_r(&s) % APPS;
				if (rand_r(&s) % 3 == 0)
					put(grp(i, "cgroup.procs"), "%d", pids[rand_r(&s) % APPS]);
				put(grp(i, "freezer.state"), rand_r(&s) % 3 ? "FROZEN" : "THAWED");
			}
		}
		usleep(rand() % 20000);
		kill(g, SIGKILL);
		usleep(rand() % 3000);
		kill(r, SIGKILL);  /* and leaves the groups as they are, two in three frozen */
		waitpid(r, NULL, 0);
		t = reaped(g, MAX);
		if (t < 0) {
			stuck++;
			for (i = 0; i < APPS; i++)
				put(grp(i, "freezer.state"), "THAWED");
			reaped(g, MAX);
		} else if (t > worst)
			worst = t;
	}
	result(!stuck, "race with the freezer: %d rounds, %d stuck, worst %.3f s", n, stuck, worst);
}

int main(int argc, char **argv)
{
	int pids[APPS], g, i, host, st, ok;
	unsigned long c, c2;
	char b[64];

	suspending = argc > 2;
	count = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	ready = (int *)(count + 100);
	hostpid = ready + 1;
	for (i = 0; i <= APPS; i++)
		mkdir(grp(i, ""), 0755);
	mkdir(FRZ "/isulad", 0755);
	mkdir(FRZ "/isulad/app", 0755);
	mkdir(CG2 "/isulad", 0755);

	/* A frozen HarmonyOS app outside the container: it must stay frozen through everything below. */
	*ready = 0;
	host = fork_app(20);
	while (!*ready)
		usleep(1000);
	result(freeze_app(APPS, host), "host app frozen");
	usleep(50000);
	c = count[20];

	if (argc > 1) {
		race(atoi(argv[1]));
		goto end;
	}

	g = guest(APPS, pids);
	teardown(g, "nothing frozen", MAX);

	g = guest(APPS, pids);
	ok = freeze_app(0, pids[0]);
	usleep(20000);
	c2 = count[0];
	usleep(200000);
	result(ok && c2 == count[0], "one app frozen and not running");
	/* a signal that doesn't kill leaves it frozen: SIGCONT (default: ignored), SIGSTOP */
	kill(pids[0], SIGCONT);
	kill(pids[0], SIGWINCH);
	usleep(200000);
	result(c2 == count[0] && wait_frozen(grp(0, "freezer.state")), "non-fatal signals leave it frozen");
	teardown(g, "one frozen app", MAX);
	get(grp(0, "cgroup.procs"), b, sizeof(b));
	result(!b[0], "its group is empty");
	get(grp(0, "freezer.state"), b, sizeof(b));
	printf("  group left %s (hwpged writes THAWED to every Group_* when it starts)\n", b);

	g = guest(APPS, pids);
	for (ok = 1, i = 0; i < APPS; i++)
		ok &= freeze_app(i, pids[i]);
	result(ok, "five apps frozen, a group each");
	teardown(g, "five frozen apps", MAX);

	g = guest(APPS, pids);
	kill(pids[1], SIGSTOP);
	usleep(50000);
	freeze_app(1, pids[1]);
	freeze_app(2, pids[2]);
	kill(pids[2], SIGSTOP);
	teardown(g, "stopped, then frozen; frozen, then stopped", MAX);

	g = guest(APPS, pids);
	freeze_app(0, pids[0]);
	kill(pids[0], SIGKILL);  /* the guest's lmkd kills a frozen app: gone, the rest runs on */
	usleep(500000);
	get(grp(0, "cgroup.procs"), b, sizeof(b));
	c2 = count[1];
	usleep(100000);
	result(!b[0] || strtol(b, NULL, 10) == 0 || kill(pids[0], 0), "a frozen app killed alone leaves its group");
	result(count[1] != c2, "the other apps run on");
	teardown(g, "after that", MAX);

	/* the whole container frozen, v1 (init included, an app in a child group) */
	put(FRZ "/isulad/freezer.state", "THAWED");
	g = guest(APPS, pids);
	put(FRZ "/isulad/cgroup.procs", "%d", g);
	for (i = 1; i < APPS; i++)
		put(FRZ "/isulad/cgroup.procs", "%d", pids[i]);
	put(FRZ "/isulad/app/cgroup.procs", "%d", pids[0]);
	put(FRZ "/isulad/freezer.state", "FROZEN");
	result(wait_frozen(FRZ "/isulad/freezer.state"), "whole container frozen (v1)");
	teardown(g, "whole container frozen (v1)", MAX);
	put(FRZ "/isulad/freezer.state", "THAWED");

	/* the same with cgroup2, as lxc does it, plus one app in a frozen v1 group */
	g = guest(APPS, pids);
	put(CG2 "/isulad/cgroup.procs", "%d", g);
	for (i = 0; i < APPS; i++)
		put(CG2 "/isulad/cgroup.procs", "%d", pids[i]);
	freeze_app(0, pids[0]);
	put(CG2 "/isulad/cgroup.freeze", "1");
	usleep(300000);
	teardown(g, "whole container frozen (cgroup2) and an app frozen (v1)", MAX);
	put(CG2 "/isulad/cgroup.freeze", "0");

end:
	usleep(100000);
	get(grp(APPS, "freezer.state"), b, sizeof(b));
	result(c == count[20] && is_frozen(b), "the host app never ran and is still %s", b);
	put(grp(APPS, "freezer.state"), "THAWED");
	usleep(200000);
	result(c != count[20], "it runs again after its own thaw");
	put(grp(APPS, "freezer.state"), "FROZEN");
	wait_frozen(grp(APPS, "freezer.state"));
	kill(host, SIGTERM);
	i = reaped(host, 3) >= 0;
	result(i, "a frozen host app dies of SIGTERM");
	put(grp(APPS, "freezer.state"), "THAWED");
	if (!i)
		waitpid(host, &st, 0);
	for (ok = 1, i = 0; i <= APPS; i++)
		ok &= !rmdir(grp(i, ""));
	result(ok, "all groups empty and removable");
	printf("== DONE, %d failed\n", fails);
	return !!fails;
}
