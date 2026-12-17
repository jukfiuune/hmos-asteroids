/*
 * anco_lxc: the Android container's state as lxc keeps it, and an unfreeze through lxc, for 65-anco.sh's freeze guard.
 *   anco_lxc <container id> [unfreeze]      prints "state <STATE>" (RUNNING, FREEZING, FROZEN, ...), then unfreezes
 * Runs in init's mount namespace with the donor's liblxc (iSulad's, /system/lib/virt_service/rgm_engine/isula/lib),
 * loaded with dlopen. liblxc's API is a struct of function pointers with Huawei's fields in it, so the offsets of
 * state(), freeze() and unfreeze() were read from this build's lxc_container_new (lxc 5.0.2 in the 7.0.0.107 donor):
 * a fresh container's pointers are checked against them first, and any other build gets "unknown liblxc build" and
 * exit status 3 with nothing done.
 *
 * Why: a cgroup2 freeze undone behind lxc's back (the old freeze watcher wrote cgroup.freeze directly) left lxc's state
 * at FROZEN, and every later pause failed at once ("is in FROZEN state", iSulad -205, fusion manager 141; 2026-12-17).
 * Thawing through lxc keeps its state right.
 */
#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define LXCPATH "/mnt/isula/var/lib/isulad/engines/lcr"
#define LIB "/system/lib/virt_service/rgm_engine/isula/lib/liblxc.so.1"
/* This build: lxc_container_new at 0x12ad60; struct offsets and the functions stored there. */
#define NEW_AT 0x12ad60
static const struct { unsigned off; uintptr_t fn; } expect[] = {
	{ 0x78, 0x12d2c0 },  /* state */
	{ 0x88, 0x12d408 },  /* freeze */
	{ 0x90, 0x12d554 },  /* unfreeze */
};

int main(int argc, char **argv)
{
	void *h, *c;
	void *(*new_container)(const char *, const char *);
	uintptr_t base;
	unsigned i;

	if (argc < 2)
		return 2;
	h = dlopen(LIB, RTLD_NOW);
	new_container = h ? (void *(*)(const char *, const char *))dlsym(h, "lxc_container_new") : NULL;
	if (!new_container) {
		printf("no liblxc (%s)\n", dlerror());
		return 3;
	}
	base = (uintptr_t)new_container - NEW_AT;
	c = new_container(argv[1], LXCPATH);
	if (!c) {
		printf("no container %s\n", argv[1]);
		return 1;
	}
	for (i = 0; i < sizeof(expect) / sizeof(expect[0]); i++)
		if (*(uintptr_t *)((char *)c + expect[i].off) != base + expect[i].fn) {
			printf("unknown liblxc build\n");
			return 3;
		}
	const char *(*state)(void *) = *(const char *(**)(void *))((char *)c + 0x78);
	bool (*unfreeze)(void *) = *(bool (**)(void *))((char *)c + 0x90);
	printf("state %s\n", state(c));
	if (argc > 2 && !strcmp(argv[2], "unfreeze")) {
		bool ok = unfreeze(c);
		printf("unfreeze %d, state %s\n", ok, state(c));
		return ok ? 0 : 1;
	}
	return 0;
}
