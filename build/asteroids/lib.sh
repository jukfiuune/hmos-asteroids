# Sourced by build/build-asteroids.sh for each component (build/asteroids/<name>.sh). A component declares
#   DEPS   components that must be built first (their outputs are inputs here)
#   SRC    repo paths it reads (files or directories, relative to the repo)
#   EXT    other paths whose contents it reads (outputs of other steps, absolute); the pinned sources, SDK and donor
#          are covered by fetch-sources.sh and the sha256 lists, which every fingerprint includes
# and a build function that puts its files under $R, laid out as in the asteroids partition (bin/, system/, vendor/,
# init/, etc/, android/, ...). It runs in $WORK, where the sub-builds keep their out-* directories. Labels (SELinux
# contexts for paths under $R) go to $C/labels as "<label> <path>".
N=$HB/ohos/sdk/native
DONOR=$HB/donor/pura70proplus-7.0.0.107/x/system/system
# The inputs every component has: the scripts that pin and lay out everything else.
GLOBAL_SRC="build/env.sh build/asteroids/lib.sh build/fetch-sources.sh donor/pura70proplus-7.0.0.107/images.sha256
    device/asteroids/android/inputs.sha256"

# fingerprint <name>: sha256 over the component's script, its declared inputs (paths and contents) and the global ones.
fingerprint() {
    local p
    {
        for p in build/asteroids/$1.sh $GLOBAL_SRC $SRC; do
            [ -e $REPO/$p ] || { echo "$1: no $p in the repo" >&2; return 1; }
            (cd $REPO && find $p -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum)
        done
        for p in $EXT; do
            [ -e $p ] || { echo "$1: no $p" >&2; return 1; }
            find $p -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum
        done
        echo "ASTEROIDS_ANCO=${ASTEROIDS_ANCO:-1} ASTEROIDS_ROOT_CA=${ASTEROIDS_ROOT_CA:-}"
        # A component that builds differently per flavor sets FLAVORED=1; dev fingerprints carry no flavor.
        [ -n "$FLAVORED" ] && [ "$FLAVOR" = user ] && echo "ASTEROIDS_FLAVOR=user"
    } | sha256sum | cut -d' ' -f1
}

# manifest <root> <labels>: every path under <root>, sorted: "d <mode> <path>", "f <mode> <path> <sha256>" or
# "l 777 <path> <target>", then the label if one is given for it.
manifest() {
    python3 -I - "$1" "$2" <<'PY'
import hashlib, os, stat, sys
root, labels_file = sys.argv[1], sys.argv[2]
labels = {}
if os.path.exists(labels_file):
    for line in open(labels_file):
        label, path = line.split()
        labels[os.path.normpath(path)] = label
paths = sorted(os.path.relpath(os.path.join(dp, n), root) for dp, dns, fns in os.walk(root) for n in dns + fns)
missing = set(labels) - set(paths)
if missing:
    sys.exit("labelled but not in the tree: " + ", ".join(sorted(missing)))
for p in paths:
    full = os.path.join(root, p)
    st = os.lstat(full)
    if stat.S_ISLNK(st.st_mode):
        line = "l 777 %s %s" % (p, os.readlink(full))
    elif stat.S_ISDIR(st.st_mode):
        line = "d %o %s" % (stat.S_IMODE(st.st_mode), p)
    elif stat.S_ISREG(st.st_mode):
        line = "f %o %s %s" % (stat.S_IMODE(st.st_mode), p, hashlib.sha256(open(full, "rb").read()).hexdigest())
    else:
        sys.exit("%s: not a file, directory or link" % full)
    if " " in p:
        sys.exit("%s: space in path" % p)
    print(line + (" label=" + labels[p] if p in labels else ""))
PY
}

# The C compiler the framework and Wi-Fi libraries are built with (sheng's key stores and fallbacks: HUKS headers).
H=$HB/ohos/src/security_huks/interfaces/inner_api/huks_standard/main/include
CC="$N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -fuse-ld=lld -I$H \
    -std=gnu11 -Wno-misleading-indentation -shared -fPIC -Wl,-z,relro,-z,now"
