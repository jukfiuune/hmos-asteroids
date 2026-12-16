# Sourced by the build steps that come after the sources are fetched (build-kernel.sh, build-ext-modules.sh,
# build-dtb.sh, assemble-boot.sh, build-android-helpers.sh), after env.sh: skips the step when nothing it reads has
# changed since it last succeeded, as build-asteroids.sh does for its components. A step sets, then calls
# step_skip <name> at its start and step_done <name> at its end:
#   STEP_SRC   repo paths it reads (files or directories): their contents
#   STEP_GIT   source checkouts under $HB it reads: HEAD, the diff against it and the untracked files' contents
#   STEP_EXT   other files or directories under $HB it reads (outputs of other steps, extracted firmware, the donor
#              images): path, size and mtime of every file (a rebuild that rewrites a file counts as a change)
#   STEP_ENV   names of environment variables that change its output
#   STEP_OUT   files it makes: the step runs if any is missing
# The pinned sources and tools come with build/fetch-sources.sh, which every step's fingerprint includes. The stamp
# is $HB/stamps/<name>, written after the step succeeded, from the state then (a step that rewrites one of its own
# inputs, as build-ext-modules.sh does with hapticdrv.ko, records the rewritten one). FORCE=1 runs the step anyway.

step_fp() {
    local p
    {
        for p in build/env.sh build/step.sh build/fetch-sources.sh $STEP_SRC; do
            [ -e $REPO/$p ] || { echo "step: no $p in the repo" >&2; return 1; }
            (cd $REPO && find $p -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum)
        done
        for p in $STEP_GIT; do
            echo "git $p $(git -C $HB/$p rev-parse HEAD)"
            git -C $HB/$p diff HEAD --binary | sha256sum
            (cd $HB/$p && git ls-files -z -o --exclude-standard | LC_ALL=C sort -z | xargs -0 -r sha256sum)
        done
        for p in $STEP_EXT; do
            [ -e $HB/$p ] || { echo "ext $p missing"; continue; }
            find -L $HB/$p -type f -printf '%p %s %T@\n' | LC_ALL=C sort
        done
        for p in $STEP_ENV; do echo "env $p=${!p}"; done
    } | sha256sum | cut -d' ' -f1
}

step_skip() {
    local o
    [ -z "$FORCE" ] || return 0
    for o in $STEP_OUT; do [ -e $HB/$o ] || return 0; done
    [ "$(cat $HB/stamps/$1 2>/dev/null)" = "$(GIT_OPTIONAL_LOCKS=0 step_fp)" ] || return 0
    echo "$1: unchanged"
    exit 0
}

step_done() {
    mkdir -p $HB/stamps
    GIT_OPTIONAL_LOCKS=0 step_fp > $HB/stamps/$1.new && mv $HB/stamps/$1.new $HB/stamps/$1
}
