#!/bin/bash
# Builds OpenHarmony's HDI code generator (hdi-gen) on the build PC, in its own source directory
# ($HARMONY_BUILD/ohos/src/drivers_hdf_core/framework/tools/hdi-gen/hdi-gen, where the HDI builds look for it), with the
# host's C++ compiler. Its Makefile links in ohos/third_party/bounds_checking_function (fetch-sources.sh); the host's
# newer libstdc++ needs <cstdint> included. Only its output (the generated HDI headers and stubs) reaches the phone.
set -e
HB=${HARMONY_BUILD:-$HOME/harmony-build}
D=$HB/ohos/src/drivers_hdf_core/framework/tools/hdi-gen
[ -x $D/hdi-gen ] && exit 0
make -C $D -s -j10 CXXFLAGS="-std=c++14 -O2 -Wall -fno-common -fno-strict-aliasing -s -include cstdint" >/dev/null
ls -l $D/hdi-gen
