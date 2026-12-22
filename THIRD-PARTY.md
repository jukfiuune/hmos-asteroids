# Licences

This port's own code is under the Apache License 2.0 ([LICENSE](LICENSE)), unless a file says otherwise. These parts
come from elsewhere or carry their own licence. The texts of the other licences are in [LICENSES/](LICENSES/) or in the
files themselves:

| Where | What | Licence |
|---|---|---|
| `common/kernel/hwlog/hwlog.c`, `common/kernel/dec/dec.c`, `common/power/kstate.c` | kernel modules | GPL-2.0 (SPDX headers) |
| every `*.patch` below `common/kernel/`, `common/kernel/apply-ohos-ipc.sh`, `binder-oneway-pid.py`, `device/asteroids/vibrator/hapticdrv-chip-init.patch`, `platform/qcom/wifi/icnss2-no-dms-mac.patch` | changes to the Linux kernel and its modules. `hyperhold/0001-*`, `hmdfs/` and `sharefs/` carry or change OpenHarmony's kernel code (Huawei Device Co., Ltd., gitee.com/openharmony/kernel_linux_6.6) | GPL-2.0, as the kernel |
| Files with an Apache-2.0 header (HDI headers and IDL under `*/include/`, `platform/qcom/sensors/idl/`, `common/usb/idl/`, HDI publishers) | derived from OpenHarmony | Apache-2.0 |
| `common/m1/etc-init/*.cfg` | init configs of samgr, hilogd, param_watcher and ueventd, after OpenHarmony's | Apache-2.0 |
| `common/pinauth/pin-data-with-sha256.patch`, `platform/qcom/modem/patch-ril-vendor.py` | changes to OpenHarmony's drivers_peripheral and telephony_ril_adapter | Apache-2.0 |
| Files with an MIT SPDX header | ours, or adapted from the sheng port (below) | MIT |
| `platform/qcom/audio/pd-mapper/` | Linaro's pd-mapper (github.com/linux-msm/pd-mapper) | BSD-3-Clause (headers) |
| `platform/qcom/gpu/patches/turnip-asteroids.patch`, `zink-ohos.patch`, `platform/qcom/gpu/zink/sheng/` | changes to Mesa | MIT, as Mesa |
| `*/sheng/` directories and files that name sheng | adapted from [AnyHarmonyOSNext/anyhmos_xiaomi_sheng](https://github.com/AnyHarmonyOSNext/anyhmos_xiaomi_sheng) (commit 8095782), a HarmonyOS port to a Xiaomi tablet | by Dev裴月笙 (peiyuesheng666) and INTERINIT; used with the developer's permission. That project sets no licence of its own for files without a header, and itself draws on YiKongk/AnyHarmonyOS and OpenHarmony (its docs/PROVENANCE.md), so ask its authors before reusing those files elsewhere |
| `device/asteroids/wifi/WCNSS_qcom_cfg.ini` | the WLAN driver's settings file from Android's vendor partition | Qualcomm's; a configuration file as shipped in public device trees |
| `device/asteroids/display/display_manager_config.xml`, `common/useriam/useriam.json` | the donor's small configuration files (15 and 45 lines), the first with this phone's values | Huawei's; interface facts, kept to what the port changes or needs |
| `platform/qcom/media/anco-codec2/vendor.qti.media.c2@1.0-service.rc` | the init entry of Qualcomm's Codec2 service in Nothing's vendor image, with two lines changed | Qualcomm's (12 lines) |
| `device/asteroids/boot/anco-identity/` | build identity strings from Evolution X's device tree (github.com/Evolution-X-Devices/device_nothing_Asteroids, 3c05fcc) | facts; that repository states no licence |
| Byte patches in `donor/`, `common/apps/patch-*.py`, `platform/qcom/modem/` and `platform/qcom/media/` | offsets with the old and new instruction words or short strings of Huawei's and Qualcomm's files; no code of theirs beyond those words | ours (Apache-2.0); the patched files are their owners' |

Not in this repository, and fetched or extracted by the scripts instead: Huawei's HarmonyOS firmware (the donor),
Huawei's preload package and Android container image, Nothing OS images and firmware (including the haptics
firmware), Google apps (MindTheGapps), the Linux kernel and modules, OpenHarmony's SDK and sources, and Mesa. Their
licences are their owners'; nothing here grants rights to them.
