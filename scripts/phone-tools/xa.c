/* xa get <path>: every xattr as name=hexvalue, one line; xa set <path> <name> <value>;
 * xa sync <ref> <target>: target's xattrs made exactly ref's (extra ones removed, the rest copied) */
#include <stdio.h>
#include <string.h>
#include <sys/xattr.h>
int main(int c, char **v) {
    if (c == 5 && !strcmp(v[1], "set")) return lsetxattr(v[2], v[3], v[4], strlen(v[4]), 0) ? (perror("set"), 1) : 0;
    if (c == 4 && !strcmp(v[1], "sync")) {
        char rn[8192], tn[8192], val[4096]; int bad = 0;
        ssize_t r = llistxattr(v[2], rn, sizeof(rn)), t = llistxattr(v[3], tn, sizeof(tn));
        if (r < 0 || t < 0) { perror("list"); return 1; }
        for (char *p = tn; p < tn + t; p += strlen(p) + 1) {
            int found = 0;
            for (char *q = rn; q < rn + r; q += strlen(q) + 1) if (!strcmp(p, q)) found = 1;
            if (!found && lremovexattr(v[3], p)) { perror(p); bad = 1; }
        }
        for (char *q = rn; q < rn + r; q += strlen(q) + 1) {
            ssize_t l = lgetxattr(v[2], q, val, sizeof(val));
            if (l < 0 || lsetxattr(v[3], q, val, l, 0)) { perror(q); bad = 1; }
        }
        return bad;
    }
    if (c != 3 || strcmp(v[1], "get")) { fprintf(stderr, "usage: xa get <path> | xa set <path> <name> <value>\n"); return 2; }
    char names[8192], val[4096]; ssize_t n = llistxattr(v[2], names, sizeof(names));
    if (n < 0) { printf("-\n"); return 0; }
    for (char *p = names; p < names + n; p += strlen(p) + 1) {
        ssize_t l = lgetxattr(v[2], p, val, sizeof(val));
        printf("%s=", p);
        for (ssize_t i = 0; i < l; i++) printf("%02x", (unsigned char)val[i]);
        printf(";");
    }
    printf("\n");
    return 0;
}
