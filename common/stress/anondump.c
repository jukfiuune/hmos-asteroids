// anondump <out> <max_mb> pid...: appends the resident, non-zero pages of each pid's private anonymous mappings
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
int main(int c, char **v) {
	FILE *o = fopen(v[1], "a"); long max = atol(v[2]) << 20, n = 0; static char pg[4096], z[4096];
	for (int i = 3; i < c && n < max; i++) {
		char p[64], line[512]; snprintf(p, sizeof p, "/proc/%s/maps", v[i]); FILE *m = fopen(p, "r");
		snprintf(p, sizeof p, "/proc/%s/pagemap", v[i]); int pm = open(p, O_RDONLY);
		snprintf(p, sizeof p, "/proc/%s/mem", v[i]); int mem = open(p, O_RDONLY);
		if (!m || pm < 0 || mem < 0) continue;
		while (fgets(line, sizeof line, m) && n < max) {
			unsigned long s, e, off; char perm[5]; unsigned dmaj, dmin; unsigned long ino;
			if (sscanf(line, "%lx-%lx %4s %lx %x:%x %lu", &s, &e, perm, &off, &dmaj, &dmin, &ino) != 7) continue;
			if (strcmp(perm, "rw-p") || ino) continue;
			for (unsigned long a = s; a < e && n < max; a += 4096) {
				uint64_t ent; if (pread(pm, &ent, 8, (a / 4096) * 8) != 8 || !(ent >> 63 & 1)) continue;
				if (pread(mem, pg, 4096, a) != 4096 || !memcmp(pg, z, 4096)) continue;
				fwrite(pg, 1, 4096, o); n += 4096;
			}
		}
		fclose(m); close(pm); close(mem);
	}
	fclose(o); printf("%ld MB\n", n >> 20); return 0;
}
