/* tok <tokenid> <uid> <gid> <groups,comma|-> prog args: run prog with the given access token, uid, gid and groups
 * (test helper for the asteroids port; root only; never installed in an image). */
#include <fcntl.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#define SET_TOKEN _IOW('A', 2, unsigned long long)
int main(int c, char **v) {
    if (c < 6) { fprintf(stderr, "usage: tok <token> <uid> <gid> <g1,g2|-> prog args\n"); return 2; }
    unsigned long long t = strtoull(v[1], NULL, 0);
    int fd = open("/dev/access_token_id", O_RDWR);
    if (fd < 0 || ioctl(fd, SET_TOKEN, &t)) { perror("token"); return 1; }
    close(fd);
    gid_t g[32]; int n = 0;
    if (strcmp(v[4], "-")) for (char *s = strtok(v[4], ","); s && n < 32; s = strtok(NULL, ",")) g[n++] = atoi(s);
    if (setgroups(n, g) || setgid(atoi(v[3])) || setuid(atoi(v[2]))) { perror("set ids"); return 1; }
    execv(v[5], v + 5); perror("exec"); return 1;
}
