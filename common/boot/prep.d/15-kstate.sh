# kstate (common/power/kstate.c, the app freezer's kernel channel, netlink unit 30) from the asteroids partition.
# vendor_boot carries a build too, loaded by M1 before the WLAN driver; a newer one ships in /asteroids/modules so a
# kstate change needs no boot-partition write. It replaces the loaded one when their versions (MODULE_VERSION) differ
# (vendor_boot's build before 2026-12-17 has none). Before the
# handoff nothing has the channel open, so the module can go; unit 30 stays free (the WLAN driver failed to take it
# when kstate had it, and doesn't try again). If the new module doesn't load, vendor_boot's goes back.
K=$A/modules/kstate.ko
sv() { tr '\0' '\n' < "$1" | sed -n 's/^version=//p'; }
if [ -f $K ] && grep -q '^kstate ' /proc/modules; then
    new=$(sv $K); cur=$(cat /sys/module/kstate/version 2>/dev/null)
    if [ -n "$new" ] && [ "$new" = "$cur" ]; then
        log "kstate: loaded build is the partition's ($cur)"
    elif rmmod kstate 2>/tmp/kstate.err; then
        if insmod $K 2>>/tmp/kstate.err; then
            log "kstate: partition build $new replaces vendor_boot's $cur"
        else
            old=$(find /lib/modules -name kstate.ko | head -1)
            insmod "$old" 2>>/tmp/kstate.err
            log "kstate: partition build failed to load ($(tr '\n' ' ' < /tmp/kstate.err)); vendor_boot's $cur back: $(grep -c '^kstate ' /proc/modules)"
        fi
    else
        log "kstate: vendor_boot's $cur stays, not unloaded ($(cat /tmp/kstate.err))"
    fi
elif [ -f $K ]; then
    insmod $K 2>/tmp/kstate.err && log "kstate: partition build loaded (none was)" ||
        log "kstate: not loaded ($(cat /tmp/kstate.err)); the app freezer has no kernel channel"
fi
