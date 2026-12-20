// asteroids: memory-pressure generator for the memmgr / zswapd test (common/stress/memhog-run.sh, gaps.md D1-D4).
//   memhog <floor_mb> <hold_s> [oom_score_adj] [step_mb] [cap_mb]
// Allocates anonymous memory in steps until MemAvailable falls to floor_mb, keeps it there for hold_s seconds (it
// allocates more when something frees memory, up to cap_mb in all), then exits and frees everything. Pages are half
// pseudo-random and half zero, so they compress about 2:1, as app heaps roughly do. One line per step on stdout:
// "<uptime> hog_mb=<n> avail_mb=<n>". Stops at once when /data/asteroids/memhog.stop exists. Its own oom_score_adj
// (default -900, a foreground app's) keeps the kernel's OOM killer off it, so whatever is killed is chosen by score.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/mman.h>

static long avail_mb(void)
{
	char line[256];
	long kb = -1;
	FILE *f = fopen("/proc/meminfo", "r");

	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f))
		if (sscanf(line, "MemAvailable: %ld kB", &kb) == 1)
			break;
	fclose(f);
	return kb / 1024;
}

static double uptime(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_BOOTTIME, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
	long floor_mb, hold_s, adj = -900, step_mb = 64, cap_mb = 8192, hog_mb = 0;
	unsigned int seed = 1;
	double hold_end = 0;
	FILE *f;

	if (argc < 3) {
		fprintf(stderr, "usage: %s floor_mb hold_s [oom_score_adj] [step_mb] [cap_mb]\n", argv[0]);
		return 2;
	}
	floor_mb = atol(argv[1]);
	hold_s = atol(argv[2]);
	if (argc > 3)
		adj = atol(argv[3]);
	if (argc > 4)
		step_mb = atol(argv[4]);
	if (argc > 5)
		cap_mb = atol(argv[5]);
	f = fopen("/proc/self/oom_score_adj", "w");
	if (f) {
		fprintf(f, "%ld\n", adj);
		fclose(f);
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	for (;;) {
		long a = avail_mb();

		if (access("/data/asteroids/memhog.stop", F_OK) == 0) {
			printf("%.2f stop-file hog_mb=%ld avail_mb=%ld\n", uptime(), hog_mb, a);
			break;
		}
		if (a > floor_mb && hog_mb + step_mb <= cap_mb) {
			size_t len = (size_t)step_mb << 20;
			unsigned char *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

			if (p == MAP_FAILED) {
				printf("%.2f mmap-failed hog_mb=%ld avail_mb=%ld\n", uptime(), hog_mb, a);
				usleep(500000);
				continue;
			}
			for (size_t off = 0; off < len; off += 4096) {
				unsigned int *w = (unsigned int *)(p + off);

				for (int i = 0; i < 512; i++) {	/* first half of each page random, second half zero */
					seed = seed * 1103515245u + 12345u;
					w[i] = seed;
				}
			}
			hog_mb += step_mb;
			printf("%.2f hog_mb=%ld avail_mb=%ld\n", uptime(), hog_mb, avail_mb());
			continue;
		}
		if (!hold_end) {
			hold_end = uptime() + hold_s;
			printf("%.2f floor-reached hog_mb=%ld avail_mb=%ld\n", uptime(), hog_mb, a);
		}
		if (uptime() >= hold_end)
			break;
		usleep(250000);
	}
	printf("%.2f done hog_mb=%ld avail_mb=%ld\n", uptime(), hog_mb, avail_mb());
	return 0;
}
