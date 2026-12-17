/*
 * user_acl <uid> <dir> [skip...]: give one uid read/write access to a directory tree through POSIX ACLs, for
 * svc/booted.sh. Children of <dir> named in skip are left alone (system folders in Docs).
 * user_acl -x <path>: remove both ACLs from one path (its group bits then show what the mask was).
 *
 * Apps' /storage/Users is meant to be sharefs, which presents the user's Docs to each app with ownership and modes
 * made for that app. This kernel has no sharefs, so apps get a plain bind of Docs (20001006:file_manager,
 * drwxrws--x), which only apps holding gid file_manager (ohos.permission.FILE_ACCESS_MANAGER) can list. The Files app
 * (com.huawei.hmos.files) isn't granted that permission. This adds, on every directory and regular file under <dir>,
 * an access ACL entry for <uid> (rwx on directories, rw on files) with a mask that leaves the group's own bits as they
 * were, and on directories the same entry as a default ACL so files made later inherit it. Owner, group and other
 * bits are kept. Symlinks are skipped. Run again it rewrites the same ACLs.
 */
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/xattr.h>

enum { USER_OBJ = 1, USER = 2, GROUP_OBJ = 4, MASK = 0x10, OTHER = 0x20 };

static uint32_t uid;
static int done, failed;

static size_t put(uint8_t *b, size_t o, uint16_t tag, uint16_t perm, uint32_t id)
{
    b[o] = tag; b[o + 1] = tag >> 8; b[o + 2] = perm; b[o + 3] = perm >> 8;
    b[o + 4] = id; b[o + 5] = id >> 8; b[o + 6] = id >> 16; b[o + 7] = id >> 24;
    return o + 8;
}

/* version 2 header, then the entries in tag order */
static size_t acl(uint8_t *b, unsigned own, unsigned user, unsigned grp, unsigned oth)
{
    size_t o = 0;
    b[0] = 2; b[1] = b[2] = b[3] = 0;
    o = 4;
    o = put(b, o, USER_OBJ, own, 0xffffffff);
    o = put(b, o, USER, user, uid);
    o = put(b, o, GROUP_OBJ, grp, 0xffffffff);
    o = put(b, o, MASK, grp | user, 0xffffffff);
    return put(b, o, OTHER, oth, 0xffffffff);
}

static void walk(const char *path, int top, char **skip, int nskip)
{
    struct stat st;
    uint8_t b[64];
    if (lstat(path, &st) != 0) { perror(path); failed++; return; }
    int dir = S_ISDIR(st.st_mode);
    if (!dir && !S_ISREG(st.st_mode)) return;
    unsigned m = st.st_mode;
    size_t n = acl(b, (m >> 6) & 7, dir ? 7 : 6, (m >> 3) & 7, m & 7);
    int bad = setxattr(path, "system.posix_acl_access", b, n, 0) != 0;
    if (dir && !bad) bad = setxattr(path, "system.posix_acl_default", b, n, 0) != 0;
    if (bad) { if (!failed) perror(path); failed++; } else done++;
    if (!dir) return;
    DIR *d = opendir(path);
    if (!d) { perror(path); failed++; return; }
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        int skipped = 0;
        for (int i = 0; top && i < nskip; i++) skipped |= !strcmp(e->d_name, skip[i]);
        if (skipped) continue;
        char sub[4096];
        if (snprintf(sub, sizeof sub, "%s/%s", path, e->d_name) >= (int)sizeof sub) { failed++; continue; }
        walk(sub, 0, skip, nskip);
    }
    closedir(d);
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "-x")) {
        int r = removexattr(argv[2], "system.posix_acl_access");
        removexattr(argv[2], "system.posix_acl_default");
        if (r) perror(argv[2]);
        return r ? 1 : 0;
    }
    if (argc < 3) { fprintf(stderr, "usage: user_acl <uid> <dir> [skip...] | user_acl -x <path>\n"); return 2; }
    uid = strtoul(argv[1], NULL, 10);
    if (!uid) { fprintf(stderr, "user_acl: bad uid %s\n", argv[1]); return 2; }
    walk(argv[2], 1, argv + 3, argc - 3);
    printf("%d entries, %d failed\n", done, failed);
    return failed ? 1 : 0;
}
