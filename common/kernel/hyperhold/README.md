# OpenHarmony memory management in our kernel (gaps.md D1-D4)

What the donor's memory manager (memmgrservice, SA 1909) needs from the kernel: the memcg extensions
(`memory.app_score`, `memory.name`, `memory.zswapd_single_memcg_param`, `memory.force_shrink_anon`, ...), zswapd
(background anon reclaim into zram, with eventfd pressure levels for the app killer) and the kswapd monitor
(`/proc/kswapd_monitor`). `ReclaimStrategyManager::Init` writes the first three to the root memcg, and memmgr's
reclaim and app-kill policy run only when they exist.

Applied to `src/kernel` by `build/fetch-sources.sh` (uncommitted there, like the other patches), in this order:

| Patch | What |
|---|---|
| `0001-ohos-memcg-zswapd.patch` | OpenHarmony's code, ported onto the GKI 6.6 base: `mm/memcg_control.c`, `mm/zswapd.c`, `mm/zswapd_control.c`, `mm/zswapd_internal.h`, `mm/memory_monitor.c`, `drivers/hyperhold/`, `drivers/block/zram/zram_group/` and the zram hooks, the core hooks (struct fields, vm events, zswapd wakeup in the allocator, the memmgr uid in cgroup v1's attach check), and four headers. Compile fixes for GKI's APIs and the bugs below are marked `asteroids:` |
| `0002-zswapd-mglru-reclaim.patch` | **Our own change** (gaps.md D4): memcg-targeted, anon-first reclaim that works under MGLRU, used by zswapd and `memory.force_shrink_anon` |
| `0003-zswapd-presure-show-name.patch` | **Our own change** (gaps.md D6): `memory.zswapd_presure_show` (sic), the name Huawei's memmgr reads, for OpenHarmony's `memory.zswapd_pressure_show`; without it memmgr's low-memory killer skips every round |
| `0004-zswapd-presure-show-huawei-format.patch` | **Our own change** (gaps.md D7): that file in the format Huawei's memmgr parses, `buffer_size <MB>` (a space, where OpenHarmony writes `buffer_size:<MB>`), same figures. memmgr reads it with `istringstream >> key >> value` and its fallback splits at `' '`, then `stoi << 10`; OpenHarmony's open memmgr turns `:` into a space first, Huawei's build does not (addresses in side-session-notes memmgr-d2-study.md, "D7"). `stability_rollup`, the other key memmgr asks for, is not written: no open source defines it |

Config: `common/kernel/harmony.config` (`HYPERHOLD`, `HYPERHOLD_MEMCG`, `HYPERHOLD_ZSWAPD`, `MEMORY_MONITOR`,
`ZRAM_GROUP`; no `ZRAM_GROUP_WRITEBACK`, `HYPERHOLD_FILE_LRU`, `RECLAIM_ACCT` or `MEM_PURGEABLE`). They change
`struct mem_cgroup`, `pglist_data` and the vm event list, so every module is rebuilt with them.

## Sources

- `OK66` = gitee openharmony/kernel_linux_6.6 at 05abe5cb (`ref/ohos-kernel-6.6`, fetch-sources.sh): the .c files,
  `mm/zswapd_internal.h`, the Kconfig entries and the core hunks (taken only where `CONFIG_HYPERHOLD*`,
  `CONFIG_ZRAM_GROUP` or `CONFIG_MEMORY_MONITOR` guard them).
- `include/linux/memcg_policy.h`, `zswapd.h`, `hyperhold_inf.h`: gitee openharmony/kernel_linux_5.10, master (GPL-2.0).
  kernel_linux_6.6 includes them but does not have them: its hyperhold code has never been built upstream (no
  OpenHarmony 6.6 config enables it).

## Left out, and why

- `HYPERHOLD_FILE_LRU` (`mm/memcg_reclaim.c`): reworks reclaim for the classic LRU and compiles MGLRU's reclaim out;
  our kernel runs MGLRU. Its anon reclaim is replaced by 0002.
- eswap (`ZRAM_GROUP_WRITEBACK` and a hyperhold backing device): zram written out to flash. The hyperhold driver is
  built (the memcg options depend on it) but gets no device, so eswap stays off.
- `RECLAIM_ACCT`, `MEM_PURGEABLE`, `PURGEABLE_ASHMEM`: not needed by memmgr; purgeable is off on the donor too
  (`persist.resourceschedule.memmgr.purgeable.enable=false`) and would change the LRU list count and page flags.
- OpenHarmony's unrelated changes in the same files (CMA reuse, cpu isolation in vmstat, zram's removed `page_index=`
  writeback): not ours to take.

## Bugs fixed in OpenHarmony's code (marked `asteroids:`)

- `memory.eswap_info` was registered in every build, but its show function existed only with `HYPERHOLD_DEBUG`.
- `zram_group_track_obj()`: `memcg || !memcg->id.id` dereferenced a NULL memcg; an already-tracked slot was a
  `BUG()` in the swap-out path (now untracked and logged).
- zram priority bits shifted as 32-bit values, now above bit 31 with the group id in the flags.
- hyperhold's block-device and blk-crypto calls updated to the 6.6/GKI signatures.
