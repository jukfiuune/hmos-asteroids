# zram swap for the memory manager (gaps.md D2): before HarmonyOS starts, as the donor's vendor cfg does at its boot
# job (init.Kirin9010.cfg, which we don't ship). zram.ko and zsmalloc.ko come from this partition (built with the
# kernel, which has OpenHarmony's zswapd and memcg extensions: common/kernel/hyperhold). Size: the donor's own
# const.resourceschedule.memmgr.zram.disksize (MB). Compressor: lzo-rle (measured, common/stress/zram-algo-bench.sh,
# gaps.md D2). Group tracking (ZRAM_GROUP) "readonly": zram objects are counted per memcg, for zswapd and memmgr;
# no writeback (eswap is off). /data/asteroids/no-zram, or a step failing, leaves the phone without swap (logged).
Z=/sys/block/zram0
mb=$(sed -n 's/^const.resourceschedule.memmgr.zram.disksize=\([0-9]*\).*/\1/p' $R/system/etc/param/memmgr.para 2>/dev/null)
why=""
if [ -e /data/asteroids/no-zram ]; then why="/data/asteroids/no-zram"
elif [ -z "$mb" ]; then why="no zram.disksize in memmgr.para"
else
    for m in zsmalloc zram; do
        grep -q "^$m " /proc/modules || insmod $A/modules/$m.ko 2>/tmp/zram-insmod.err || why="$m.ko not loaded: $(cat /tmp/zram-insmod.err)"
    done
fi
if [ -z "$why" ]; then
    # ueventd would make the node, but before the handoff nothing does (measured: none after 2 s): made from sysfs.
    i=0; while [ ! -b /dev/block/zram0 ] && [ ! -b /dev/zram0 ] && [ $i -lt 3 ]; do sleep 0.1; i=$((i + 1)); done
    if [ -b /dev/block/zram0 ]; then B=/dev/block/zram0; elif [ -b /dev/zram0 ]; then B=/dev/zram0
    else B=/dev/zram0; mknod $B b $(cut -d: -f1 $Z/dev) $(cut -d: -f2 $Z/dev); log "zram: made $B from sysfs"; fi
    { echo readonly > $Z/group && echo lzo-rle > $Z/comp_algorithm && echo ${mb}M > $Z/disksize &&
      mkswap $B >/dev/null && swapon $B; } 2>/tmp/zram-setup.err || why="setup failed: $(tr '\n' ' ' < /tmp/zram-setup.err)"
fi
if [ -z "$why" ]; then
    log "zram: ${mb} MB swap on $B, $(cat $Z/comp_algorithm | grep -o '\[[^]]*\]'), groups $(cat $Z/group)"
else
    log "zram: OFF ($why); FALLBACK: no swap, zswapd has nothing to compress into (gaps D2)"
fi
