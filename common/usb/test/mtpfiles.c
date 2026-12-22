/* The PC's side of the file transfer test (scripts/usb-stage2.sh), on libmtp, the library KDE's file manager uses.
 *   mtpfiles <bus> <dev> copy <dir>              sends every file of <dir>/send, lists them, gets them into <dir>/back,
 *                                                waits (60 s) for <dir>/delete, then deletes them and the folder
 *   mtpfiles <bus> <dev> midlock <big> <small>   sends <big>; <small> must be refused if the phone was locked meanwhile
 *   mtpfiles <bus> <dev> interrupted <big>       the phone's side dies while <big> is sent: must end with an error
 *   mtpfiles <bus> <dev> locked                  the phone is locked: storage, folder making and listing must be refused
 * It works only in a folder it makes itself (asteroids-usb-test-<number>, printed), knows that folder from the phone's
 * answer to making it, and never lists anything else: the user's own files are neither read nor named.
 * Exit 0: everything as expected. Build: cc -D_GNU_SOURCE -O1 -Wall mtpfiles.c -lmtp -o mtpfiles */
#include <dirent.h>
#include <libmtp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define ROOT 0xffffffffu
static LIBMTP_mtpdevice_t *dev;
static uint32_t storage, folder;
static char fname[64];
static int fails;

static void ok(int c, const char *what, const char *name)
{
    printf("%s: %s%s%s\n", c ? "ok  " : "FAIL", what, name ? ": " : "", name ? name : "");
    if (!c) fails++;
}
/* The errors of the last call; 1 if one of them is a refusal (PTP "access denied"). */
static int errors(int show)
{
    int denied = 0;
    for (LIBMTP_error_t *e = LIBMTP_Get_Errorstack(dev); e; e = e->next) {
        if (e->error_text && (strstr(e->error_text, "200f") || strcasestr(e->error_text, "access denied"))) denied = 1;
        if (show) printf("      %s\n", e->error_text ? e->error_text : "?");
    }
    LIBMTP_Clear_Errorstack(dev);
    return denied;
}
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static double slow_t0;
static int progress(uint64_t sent, uint64_t total, void const *data)
{
    /* MTP_SLOW=<bytes per second>, until the file MTP_GO exists: a copy that lasts until somebody has locked the phone. */
    const char *slow = getenv("MTP_SLOW"), *go = getenv("MTP_GO");
    if (slow && go && total > 50000000)
        while (now() - slow_t0 < (double)sent / atof(slow) && access(go, F_OK)) usleep(20000);
    static int last = -1;
    (void)data;
    int p = total ? (int)(sent * 10 / total) : 10;
    if (p < last) last = -1;
    if (p != last && total > 50000000) printf("progress %d%%\n", p * 10);
    last = p;
    return 0;
}

static int open_storage(void)
{
    if (LIBMTP_Get_Storage(dev, LIBMTP_STORAGE_SORTBY_NOTSORTED) < 0 || !dev->storage) return -1;
    int n = 0;
    for (LIBMTP_devicestorage_t *s = dev->storage; s; s = s->next) n++;
    storage = dev->storage->id;
    printf("storages: %d, free in the first: %.1f GB\n", n, dev->storage->FreeSpaceInBytes / 1e9);
    return 0;
}
static int make_folder(void)
{
    snprintf(fname, sizeof fname, "asteroids-usb-test-%ld-%d", (long)time(NULL), (int)getpid());
    char n[64];
    strcpy(n, fname);
    folder = LIBMTP_Create_Folder(dev, n, 0, storage);
    if (!folder) {
        printf("no folder with parent 0, trying the root handle\n");
        errors(1);
        strcpy(n, fname);
        folder = LIBMTP_Create_Folder(dev, n, ROOT, storage);
    }
    if (folder) printf("folder %s\n", fname);
    return folder ? 0 : -1;
}
static uint32_t send_file(const char *path, const char *name, int must)
{
    struct stat st;
    if (stat(path, &st)) { ok(0, "no such file here", path); return 0; }
    LIBMTP_file_t *f = LIBMTP_new_file_t();
    f->filename = strdup(name);
    f->filesize = (uint64_t)st.st_size;
    f->filetype = LIBMTP_FILETYPE_UNKNOWN;
    f->parent_id = folder;
    f->storage_id = storage;
    double t = slow_t0 = now();
    int r = LIBMTP_Send_File_From_File(dev, path, f, progress, NULL);
    t = now() - t;
    uint32_t id = r ? 0 : f->item_id;
    /* The phone took the whole file (its answer to SendObject was OK) but not the question about it that libmtp asks next:
     * locked meanwhile. Sent, then; the errors stay for the caller to show. */
    for (LIBMTP_error_t *e = LIBMTP_Get_Errorstack(dev); r && e; e = e->next)
        if (e->error_text && strstr(e->error_text, "Could not retrieve updated metadata")) { id = ROOT; r = 0; printf("      all of it was taken; no details about it afterwards\n"); break; }
    if (must) ok(!r, "sent", name);
    if (r) { if (must) errors(1); }
    else printf("      %lld bytes, %.1f s, %.1f MB/s\n", (long long)st.st_size, t, st.st_size / 1e6 / (t > 0.001 ? t : 0.001));
    LIBMTP_destroy_file_t(f);
    return id;
}

static void copy(const char *dir)
{
    char p[4096], q[8192];
    struct { char name[300]; uint32_t id; uint64_t size; int seen; } v[64];
    int n = 0;
    struct dirent *e;
    snprintf(p, sizeof p, "%s/send", dir);
    DIR *d = opendir(p);
    if (!d) { ok(0, "no directory", p); return; }
    while ((e = readdir(d)) && n < 64) {
        if (e->d_name[0] == '.') continue;
        struct stat st;
        snprintf(q, sizeof q, "%s/send/%s", dir, e->d_name);
        stat(q, &st);
        snprintf(v[n].name, sizeof v[n].name, "%s", e->d_name);
        v[n].size = (uint64_t)st.st_size; v[n].seen = 0;
        v[n].id = send_file(q, e->d_name, 1);
        n++;
    }
    closedir(d);
    int extra = 0;
    LIBMTP_file_t *l = LIBMTP_Get_Files_And_Folders(dev, storage, folder), *x;
    while (l) {
        int hit = 0;
        for (int i = 0; i < n; i++)
            if (l->filename && !strcmp(l->filename, v[i].name)) { hit = 1; v[i].seen = l->filesize == v[i].size; }
        extra += !hit;
        x = l; l = l->next; LIBMTP_destroy_file_t(x);
    }
    errors(1);
    for (int i = 0; i < n; i++) ok(v[i].seen, "listed with its name and size", v[i].name);
    ok(!extra, "nothing else in the folder", NULL);
    snprintf(p, sizeof p, "%s/back", dir);
    mkdir(p, 0755);
    for (int i = 0; i < n; i++) {
        if (!v[i].id) continue;
        snprintf(q, sizeof q, "%s/back/%s", dir, v[i].name);
        double t = now();
        int r = LIBMTP_Get_File_To_File(dev, v[i].id, q, progress, NULL);
        t = now() - t;
        ok(!r, "got back", v[i].name);
        if (r) errors(1); else printf("      %.1f s, %.1f MB/s\n", t, v[i].size / 1e6 / (t > 0.001 ? t : 0.001));
    }
    snprintf(p, sizeof p, "%s/delete", dir);
    printf("WAITING for %s\n", p);
    for (int i = 0; i < 600 && access(p, F_OK); i++) usleep(100000);
    int left = 0;
    for (int i = 0; i < n; i++) if (v[i].id && LIBMTP_Delete_Object(dev, v[i].id)) left++;
    if (LIBMTP_Delete_Object(dev, folder)) left++;
    ok(!left, "deleted the test files and their folder", NULL);
    errors(1);
}

int main(int c, char **v)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (c < 4) { fprintf(stderr, "usage: mtpfiles <bus> <dev> copy <dir> | midlock <big> <small> | interrupted <big> | locked\n"); return 2; }
    LIBMTP_Init();
    /* Made by hand instead of LIBMTP_Detect_Raw_Devices, which would probe every USB device of the PC. */
    LIBMTP_raw_device_t raw = { { NULL, 0x1d6b, NULL, 0x0104, 0 }, (uint32_t)atoi(v[1]), (uint8_t)atoi(v[2]) };
    dev = LIBMTP_Open_Raw_Device_Uncached(&raw);
    if (!dev) { printf("FAIL: the device can't be opened (taken by another program?)\n"); return 1; }
    errors(0);
    int st = open_storage();
    if (!strcmp(v[3], "locked")) {
        int denied = errors(1);
        ok(st < 0, "no storage while locked", NULL);
        printf("      %s\n", denied ? "refused with access denied" : "no refusal code seen by libmtp");
        /* Even a program that guesses a storage's number gets nothing. The answer to the root listing is only counted. */
        LIBMTP_file_t *l = LIBMTP_Get_Files_And_Folders(dev, 0x00010001, ROOT);
        ok(l == NULL, "no names while locked", NULL);
        while (l) { LIBMTP_file_t *x = l; l = l->next; LIBMTP_destroy_file_t(x); }
        errors(1);
        char n[] = "asteroids-usb-test-locked";
        ok(!LIBMTP_Create_Folder(dev, n, 0, 0x00010001), "no folder can be made while locked", NULL);
        errors(1);
    } else if (st < 0) {
        ok(0, "storage (is the phone unlocked?)", NULL); errors(1);
    } else if (make_folder()) {
        ok(0, "test folder", NULL); errors(1);
    } else if (!strcmp(v[3], "copy") && c > 4) {
        copy(v[4]);
    } else if (!strcmp(v[3], "midlock") && c > 5) {
        ok(send_file(v[4], "big.bin", 0) != 0, "the running file was finished", NULL);
        errors(1);
        int refused = send_file(v[5], "after-lock.bin", 0) == 0;
        ok(refused && errors(1), "the next file was refused with access denied", NULL);
    } else if (!strcmp(v[3], "interrupted") && c > 4) {
        ok(send_file(v[4], "big.bin", 0) == 0, "the transfer ended with an error", NULL);
        errors(1);
    } else ok(0, "unknown command", v[3]);
    LIBMTP_Release_Device(dev);
    printf("%s\n", fails ? "FAILED" : "PASSED");
    return fails != 0;
}
