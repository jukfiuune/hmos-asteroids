# Apps

## Third-party apps launch (2026-11-13)

Every non-system app stayed on SceneBoard's starting window while the app itself ran: render_service dropped its UI
commits (`IsCallingPidValid check failed: callingPid = 0`). Commits are one-way binder calls, Linux binder reports
sender pid 0 for those, and render_service checks a non-system app's commands against the caller's pid (Huawei's
HongMeng kernel gives the real pid). sheng hit the same. Fixed in the kernel: `common/kernel/binder-oneway-pid.py`
sets `t->from_pid` for one-way calls and reports it as sender_pid ([kernel.md](kernel.md)). Commits stay async.

## Installing apps

- Preload apps: Huawei's preload package for this build (`update_full_preload_HBN-AL10_all_cn_R3.zip`, 537 MB,
  SHA-256 cc715607...affe0 per the CDN's filelist.xml) unpacked into preload.img (EROFS, 612 MB), now preload_b in
  super. prep.sh mounts it at `/preload`; cust init adds `/preload/HBN-AL10/all/cn` to the layer list from the command line's devmodel/vendorcountry (gaps.md A9). Eight apps
  (Ctrip, Kuaishou, Qunar, Toutiao, Vipshop, Weibo, Xiaohongshu, Youku).
- `asteroids_bundle` (uid system, INSTALL_BUNDLE; `common/boot/svc/bundle-install.sh`) runs bm install only on the directories
  listed in `/data/local/tmp/asteroids-install.list` and empties it, so apps the user removed stay removed. `aa start`
  and `bm` from a raw root shell fail with "caller invalid" (no token).
- Self-signed apps: our PKI (`common/signing/gen-pki.sh`: root CA → signing CA → app and profile leaves; private keystore
  only on the build PC in `~/harmony-build/tools/asteroids-signing/`, the public root cert in the repo) is merged into the donor's HAP
  trust config (`merge-trust.py`; prep.sh binds trusted_root_ca.json and trusted_apps_sources.json). `sign-hap.sh`
  makes a debug profile from the HAP's manifest (bundle name, its permissions as allowed-acls; device UDID scope).
  `patch-key-enable.py` no-ops EnableKeyInProfile's `/dev/code_sign` (our kernel lacks it).
- Store (AppGallery) apps: their code is encrypted and decrypted in Huawei's TEE; out of reach. AppGallery itself
  blocks its main thread ~3 s (Huawei services/account).
- Home screen: apps installed through bm fill free slots on page 2, not the last page.

## Our apps

- Keyboard (`common/keyboard`, built on the PC with hvigor 6.26 and the 6.1 SDK, `build.sh`): English QWERTY, Bulgarian
  phonetic, symbols, digits on long press, system colors and HM Symbol icons; keys follow raw touch events so
  overlapping presses keep order (2026-11-13). Enabled in Settings > System > Input methods. Not built
  into the current image or installed. Celia Keyboard's language packs need a Huawei app credential (the attestation
  wall below); English and Russian work without them (Celia Keyboard languages, below).
- Petrelgram (Telegram with forum topics, English UI): `common/apps/build-petrelgram.sh [version]` builds upstream's
  ArkTS side on the PC with Huawei's Command Line Tools 26.0.1.290 (PC `~/harmony-build/tools/hmos-cli-26`, API 26;
  the app targets API 26, runs from API 20), takes TDLib, tgcalls and libentry.so from the release (fetched and
  checked against a pinned SHA-256), packs the user's api_id/api_hash (on the PC only) and applies
  `common/apps/petrelgram/<version>/*.patch`. Default 1.7.0 (2026-12-10, versionCode 1003060); 1.5.9 (the 2026-11-14
  build) still builds with `1.5.9`. Patches: 01 title hidden, 02 thumbnail LRU and paused pulse timers during flings,
  03 an upstream diagnostic off (1.5.9 also a per-frame row probe, removed upstream in 1.7.0), 04 flat rows as in
  Messages (1.7.0's home list is upstream's flat shared panel and its contacts list too; ours keeps the archive flat
  and the system pressed highlight), 05 Messages' icons (`symbol-usage.py`; on 1.7.0 also its new back, send, attach
  and play icons), 06 forum views in system style, 07 instant tab switches, 08 (1.7.0) English for the 15 edge-blur
  settings upstream left untranslated. 1.7.0 needs ijkplayer 2.0.14-pg.14, which isn't published: the script builds
  its ArkTS side from the fork (fef466e0 plus upstream's pg.14 patch) and takes its native libraries (ijkplayer,
  FFmpeg, OpenSSL) from the release instead of building FFmpeg. The Cangjie runtime (from the
  `@cangjie-tpc/formula_hybrid` HAR) is the same file in 1.5.9 and 1.7.0 and still strips PAC with the 48-bit mask (P5).
  On the phone since 2026-12-20 (1.7.0, hap sha256 d1b5592c...1b69): installed through asteroids_bundle, opens to its
  login screen with no fault log. The 2026-11-14 hap was refused (9568423) because its debug profile holds an older
  UDID, replaced in `asteroids-signing/udid` on 2026-11-19; the wipe of 2026-12-16 did not change it. `aa start` from
  `port hsh` does not see user-100 apps (10103601); open it from its home-screen icon (`tap`).
  `sign-petrelgram.sh` (the earlier path: sign the upstream release) is superseded.
- Harlgram (`common/apps/build-harlgram.sh`, TDLib via Node-API, API lowered to 21): starts to its welcome screen, Chinese
  UI; superseded by Petrelgram.

## Celia Keyboard languages (2026-12-17)

Celia (com.huawei.hmos.inputmethod 1.2.6.467, /system/app/CeliaKeyboard: main HAP, previewscanHap, clipboardHap, skin
HSP) defines 29 languages in its HAP (rawfile/subtype/base/language_list_config.json; no Bulgarian), with JSON key
layouts on templates (rawfile/config/<device>/0/<mode>/*.json, config/template/). Latin and Cyrillic prediction is an
AOSP LatinIME port (libimeengine.so); it opens a language's dictionary at el1 `files/dict/<lang>/<lang>_0/<lang>_0`
(AOSP binary format; version 202 is read). Its "Add keyboard" downloads that pack from Huawei's cloud (UCS
credential: the attestation wall), so it fails; the region params don't gate the list.

- Working (on the phone): English (US) and Russian, enabled by writing Celia's active list (el1 preferences/setting.xml,
  `pref_active_language_list`) with `common/apps/celia/seed-celia.sh`. English predicts from the dictionary bundled in
  the HAP, Russian from AOSP's `main_ru.dict` (`build-dicts.sh`). Switch with a long press on the globe key. Search
  fields get no suggestions (Celia commits letters directly there). `scripts/health.sh` shows the state.
- Bulgarian phonetic (on the phone since 2026-12-17), in place of Filipino. `patch-celia.py` changes only rawfile
  data in Celia's main HAP, no bytecode: Filipino's language code "fil" and its subtype id InputFilService become
  Bulgarian (fil.json: Български, layout bg_phonetic, Cyrillic patterns, dictionary resource fil_0; the list item
  renamed; inputMethodLayoutById's InputFilService rows replaced by bg_phonetic, labelled Български) plus the new
  bg_phonetic layouts. Why borrow: the switcher (long press on the globe key) lists only subtypes the input method
  framework knows (from BMS at install), and pairs each with a language by title: SubTypeMapper's label for the
  subtype id (inputMethodLayoutById "label") must equal the language's languageName. A new id can't be registered
  (BMS refuses the re-signed install: 9568344, "signature verify failed in capability list", install_list_capability.json
  pins Celia to Huawei's signature). Filipino can't be used while this runs; the space bar still says Русский (a label
  in the bytecode keyed by the 31-key template).
  - Layout (`bg-phonetic.json`): our keyboard's rows я в е р т ъ у и о п ч / а с д ф г х й к л ш щ / з ь ц ж б н м ю,
    ѝ as the 9th key of the bottom row (Celia's 31-key Cyrillic template has one more than ours) and on long press of
    и, digits 1-0 on long press of the top row's first ten keys.
  - Dictionary: `build-dicts.sh` compiles AOSP's dicttool (LatinIME 127336e9) and builds it from hermitdave/FrequencyWords'
    bg 50k list (OpenSubtitles counts, CC-BY-SA-4.0; Bulgarian-alphabet words only), deterministic, sha checked;
    installed as el1 files/dict/fil/fil_0/fil_0. Russian is AOSP's own main_ru.dict.
  - Loading: `sign-celia.sh` re-signs all four Celia packages with our identity (contents of the three unchanged ones
    byte for byte); `stage-celia.sh` copies them to /data/asteroids/celia with the donor HAP's hash; prep.d/25-celia.sh
    binds them over /system/app/CeliaKeyboard each boot before HarmonyOS starts (about 0.6 s to hash the donor HAP),
    only over that donor HAP, logging every branch; /data/asteroids/no-celia switches it off. BMS keeps Celia's install
    record on reboot (same version), so data and privileges stay; nothing re-verifies the bound HAP (code signing is
    off on this port, C1/C2 in gaps.md). Cost: redo per Celia version (the patch is checked against 13f0e24f).
  - Rollback: `stage-celia.sh --remove` (or `touch /data/asteroids/no-celia`) and a reboot; `--unbind` at once.
    Tested 2026-12-18: with no-celia the boot log says "celia: /data/asteroids/no-celia, donor HAP left in place", the
    donor HAP (13f0e24f) runs, English and Russian type with suggestions, no IME crash log; the stored Bulgarian item
    stays in Settings > Manage (Български) but the switcher leaves it out, nothing falls over. Flag removed and
    rebooted: bound again, Bulgarian types with suggestions, health.sh keyboard lines ok. Cellular registered after
    both reboots.
    `seed-celia.sh` re-enables en_US, ru, bg and reinstalls the dictionaries after a wipe (after stage-celia.sh).
  - Checked 2026-12-17 on screen, before and after a reboot: Български in the switcher, the layout as above, "Здраве"
    typed with suggestions здраве/здравей, ѝ types; English, Russian (with suggestions) and Chinese pinyin still work;
    no IME crash logs. Where else it shows (2026-12-18): Settings > System > Input methods lists only "Celia Keyboard"
    (no subtypes), its "Current keyboard" menu the same, `hidumper -s 3703 -a -a` only the IME; Celia's Settings >
    Manage shows "Български / Bulgarian", its Add keyboard list has no Filipino. The framework's own record of
    InputFilService keeps Celia's profile label (Filipino, locale fil); nothing seen shows it. Not checked: a wipe.
- For a proper install of the re-signed Celia (not done): the pin is in system/variant/phone/base/etc/app/
  install_list_capability.json (Celia: 2 fingerprints; grants allowAppDesktopIconHide, runningResourcesApply,
  resourcesApply [2]) and the same two fingerprints in install_list_permissions.json next to it (user-cancellable
  CAMERA, MICROPHONE, READ_CONTACTS, READ_PASTEBOARD, ACTIVITY_MOTION); sys_prod's china variant copy has no Celia
  entry. Both would need our fingerprint added (the way 30-configs.sh binds configs over the donor's), and an install
  changes Celia's appIdentifier (inputmethod_framework_config.json keys the system panel to an appIdentifier).
- The proper alternative: our own keyboard (above) with the LatinIME engine ported (Apache-2.0, as Huawei did), which
  needs no patching of a closed app.

## Email and Gmail (2026-12-22)

The stock Email app (com.huawei.hmos.email 17.0.8.333, /system/app/AppEmail: AppEmail.hap and ExchangeService.hap)
refuses Gmail itself, before any connection: "Unable to log in with this account type."

- The check: `AccountCheckSettingsViewModel.executeAccountChecking` calls `checkUnsupportedAccount`, which compares the
  address's "@domain" with `getUnsupportedSuffixArray`: outlook.com, yahoo.com, gmail.com, hotmail.com, live.cn and
  live.com, from the HAP's rawfile/MailSuffix.json. It runs before the app's own network check. Both ways to add an
  account go through it (login page: `LoginFormViewModel.clickToLogin`; manual settings:
  `ManualSettingViewModel.manualLogin`), so manual server settings don't help. It tests the address only, never the
  server names. Signing in again (`reLoginCheck`) and syncing don't test it. The one other list with the same domains
  is phone clone's recovery (`HmosCloneRecover.handleHostAuth`, also in ExchangeService.hap), which skips such accounts.
- The list ships in the HAP; no server or cloud config feeds it.
- After the check these are ordinary accounts with a password (login page: IMAP, or POP3 if the IMAP login is refused);
  the app uses OAuth for petalmail.com and aliyun.com only. Servers from the app's own tables (providers_product.json,
  then providers.json), checked against the system's CAs. What the servers offered on 2026-12-22, without an account:

  | Domain | Incoming (IMAP; POP3) | Outgoing | With a password |
  |---|---|---|---|
  | gmail.com | imap.gmail.com:993; pop.gmail.com:995 | smtp.gmail.com:465 | yes, an app password |
  | yahoo.com | imap.mail.yahoo.com:993; "pop.mail.yahoo":995 (a typo in the app) | smtp.mail.yahoo.com:465 | likely, an app password: Yahoo documents this for other mail apps (help.yahoo.com SLN15241; not every account may create one), servers match SLN4075, IMAP and SMTP offer password login |
  | outlook.com, hotmail.com, live.cn, live.com | imap-mail.outlook.com:993; pop3.live.com:995 | smtp-mail.outlook.com:587 | no: Microsoft ended password login for all Outlook accounts on 2024-09-16 and lists OAuth2 only; the IMAP server says LOGINDISABLED, AUTH=XOAUTH2 |

  The app's Microsoft entries would also fail on sending: they mean TLS from the first byte ("ssl", "tls") on 587, which
  is a STARTTLS port. Exchange (EAS; the app has m.hotmail.com for hotmail.com, live.cn and live.com, nothing for
  outlook.com or yahoo.com) is no way around it: the app sends a password there too, and Microsoft's end of password
  login covers it. These accounts need OAuth in the app. The manual settings page keeps its button off while the
  password has spaces.
- The patch (`common/apps/email/patch-email.py`): one byte of MailSuffix.json per domain in each HAP, "@gmail.com" ->
  "#gmail.com", which no address can match; also yahoo.com, outlook.com, hotmail.com and live.cn. Each key's only
  readers are these two lists. No bytecode changes, and the app has no AOT code (none in the HAPs, none compiled on the
  phone).
- live.com stays refused: the app's Exchange entry for it says "trustallcerts" (providers_exchange.json), and
  `eas_base_task.initHttpClient` then turns the certificate check off, so an Exchange sign-in would send the password to
  whoever answers. Allowing it safely means fixing that entry too.
- Install: as Celia Keyboard above (the app is pinned to Huawei's signature in install_list_capability.json, so no
  re-signed update). `sign-email.sh` patches and signs both HAPs, `stage-email.sh` copies them to /data/asteroids/email,
  prep.d/26-email.sh binds them over /system/app/AppEmail each boot, only over the donor HAPs they were made from.
  `stage-email.sh --bind` binds at once. Staging a new build leaves the running one bound until then and keeps it as
  AppEmail.prev. A wipe loses the staged copies; run it again.
- Rollback: `stage-email.sh --previous` for the build before, `stage-email.sh --remove`, or `touch /data/asteroids/no-email` and a reboot; `--unbind` at once.
- State: the second build (`apps/email/domains5`, AppEmail.hap 49561c9d, ExchangeService.hap 546007e6) is staged and
  bound on the phone since 2026-12-22 (asteroids 02192bda, three boots); its logins are not tested. The first (Gmail
  only, c4566625) was bound before it, and the user's Gmail login worked with that one. Same signing certificate and profile identity in both; the app's identity and data
  belong to its install record, which a bind doesn't touch.

## Walls

- Huawei device attestation: OUCS/TSMS app credentials need a key attestation from the device certificate in
  Huawei's TEE; our HUKS is software with no certificate. Hits Weather (401; TSMS also has no route for this country),
  Petal Maps, Celia's language packs and DroiTong's image download.
- DroiTong / Android apps (the measured description, verdicts and reinstall steps are in [anco.md](anco.md)): Huawei runs Android apps in a container (the `anco_hmos` image, run by iSulad) with DroiTong
  as the front end. Normally DroiTong downloads that image, but the download needs Huawei device attestation we can't do
  (no TEE device cert), so it's a dead end.
  - Instead we install the image locally. `common/apps/build-anco-preset.sh` builds a preset package (the real 1.2 GB
    Android image + its signed config) from a genuine Huawei phone OTA. `common/apps/stage-anco.sh` (laptop) puts it in
    `/data/asteroids/anco` (preset/, anco_hmos.part, rvt.img; a wiped userdata needs it again), and
    `common/boot/prep.d/65-anco.sh` shows it where the container manager looks for a preinstalled image. No download,
    no attestation.
  - The container runs: Android 16 boots to `sys.boot_completed=1` (2026-11-16) on the Adreno GPU. The kernel needed
    IPC namespaces, POSIX mqueue and the devices cgroup, and `loop.max_part=0` (the guest's apexd numbers loop devices
    by index). The guest loads its GPU driver from the host's `/vendor/anco_spec/vendor` (Kirin's on Huawei phones);
    `common/apps/build-anco-adreno.sh` builds an Adreno/QTI-gralloc one from Nothing's vendor.
  - Boot steps: 65-anco.sh (a normal boot reason, the preset on /sys_prod, loop devices for anco_hmos and rvt, hwlog
    nodes from hwlog.ko, the container overrides: /proc/tty, binderfs nodes bound in, /sys/fs/cgroup read-write, a
    cgroup2 hierarchy for iSulad's lxc) and `platform/qcom/boot/prep.d/85-anco-adreno.sh` (the GPU overlay from
    asteroids.img's anco/ over /vendor/anco_spec/vendor, kgsl and the dma-buf heaps, the patched libgui). The overlay
    also undeclares Huawei's sensor HAL (it needs Kirin's sensor hub). It carries the guest's SELinux labels as xattrs
    (build-asteroids.sh): the guest's init won't start a service whose binary has no exec type.
  - Display bridge (2026-11-16): Android apps render in the guest (hwui frames, Adreno). Needed: Adreno's core shader
    compiler (libllvm-qgl, dlopened) and AOSP's libdmabufheap in place of the guest vendor's Huawei build, which
    passed ION flags as dma-buf heap_flags (EINVAL on Linux, so no buffers at all). Frames still don't reach the
    screen. The app's BLAST queue hands each buffer to the host through Huawei's surface delegator. The guest probes
    the broker's version with SetAlphaWithWindowId(-999, 115); our donor broker answers with an error (243), which
    the guest takes for a version with the newer "token" protocol (request 101, unknown to every libdelegator we
    have). `build-anco-adreno.sh` patches the guest's libgui to stay on the old protocol (85-anco-adreno.sh binds it
    into the guest). The host then gets the buffers but can't convert them: libdelegator dlopens a vendor
    `libgralloc_priv.z.so` for `convert_buffer_handle(native_handle *, BufferHandle **)` (Kirin's turns a Kirin
    private_handle_t into a HarmonyOS BufferHandle). Ours, for QTI handles, is `platform/qcom/display/gralloc_priv.cpp`
    (514228f). With it, the Android app store's Discover page shows on screen (2026-11-16).
  - Touch works (the user, 2026-11-16).
  - Google Play (2026-11-16): Play services, the Services Framework and the Play Store from MindTheGapps 16.0.0 arm64
    (20261023, sha256 6929...5810), built into bind trees by `common/apps/build-anco-gapps.sh` and staged on /data
    as one read-only EROFS image by `common/apps/stage-anco-gapps.sh` (277 MB; too big for asteroids_b; why an image:
    gaps.md Q14). 65-anco.sh mounts it and binds the trees over the guest's
    priv-app and configuration directories. They install as privileged system apps; Huawei's signature allowlist for
    those names (emui/china/xml/hwDiffSignature.xml, microG's) didn't get in the way. Sign-in works (the user).
    Not yet checked: Play Protect certification (the guest reports a Huawei fingerprint).
  - The Play Store's home-screen icon (2026-11-17): the guest's package converter (hwServices.jar,
    `com.android.server.pm.ancoproxy.converter.Converter.isHideDesktopIcon`) marks the Play Store's and Play services'
    icons hidden while `ro.pms.hide_anco_icon` is true (the default). HarmonyOS's BMS broker
    (libservicebroker_bms.z.so) then records the user in `hideDesktopIconUserIds` in its database
    (/data/service/el1/public/bundle_framework_broker), and it checks again only on an install. The gapps trees carry
    /product's build.prop with the property off, and 65-anco.sh clears the stored entry before the broker starts. The
    launcher then adds the icon, and it opens the Play Store.
  - Found on the way: the guest's hiview_anco spun a core reading /dev/hwlog_jank when it was a /dev/null node (hence
    hwlog.ko); the guest sleeps whenever the host screen goes off and its activities stop, so test with the screen on.
  - Container freeze (2026-11-17): with the screen off, the low-power manager pauses the container. iSulad's lxc
    freezes the cgroup, then fails on HongMeng's deep freeze (`/dev/frz/isulad/<id>/anco_deep_frozen`,
    `hm.freezer.pin_state`) and reports the pause failed (`runtime errno -205`) with the freeze left on. Everyone
    then treats the container as running, nobody resumes it, and every Android app hung on launch. 65-anco.sh's
    watcher (inotifyd on the cgroup's cgroup.events) undoes any freeze left on. Not at once (2026-11-19): lxc waits
    for `frozen 1` in cgroup.events before the deep freeze, and a thaw before it read that kept it waiting forever with
    the container's lock held, so iSulad answered every later query with "trylock timeout" and the brokers took the
    container for gone. The watcher now waits for `frozen 1` and gives lxc 2 s; the pause then fails at once (-205)
    and lxc undoes its own freeze (checked: no stuck pause threads, apps answer after a screen-off). Just before the pause, the guest's
    freezer (hwpged, Pged-Freezer) has also frozen every app's processes in /dev/frz groups, and it thaws them only on
    a resume. So the watcher also thaws the frozen groups that hold container processes; HarmonyOS's own app groups
    stay as they are. That is the state HarmonyOS believes in. Each thaw is logged to /data/local/tmp/anco-thaw.txt.
    Checked with a real screen-off pause: the Play Store and Viber open afterwards. The container is never
    paused, so the Android side gets no screen-off power saving beyond its own.
  - Keys (2026-11-17): the guest's keymaster (keymaster 3.0 with Huawei's keystore_anco module from the Kirin
    anco_spec) keeps keys in iTrustee through teecd, and this phone has no iTrustee. Every key failed with
    TEEC_ERROR_GENERIC (keystore2 `Error::Km(-65536)`), and Instagram's login ended in "An unexpected error occurred".
    build-anco-adreno.sh drops the module, and 65-anco.sh binds the host's keymaster.para with
    const.tee.hwkeymaster.enable off (the guest's ro.tee.anco.hwkeymaster.enbale comes from it). The keymaster
    then takes AOSP's software-only path: keys work, but none are hardware-backed and attestation can't pass.
  - Mobile data (2026-11-19): on mobile data the guest's network is a cellular data network from its own
    telephony, which reaches the modem through a virtual RIL (`libvirtual_ril.so`, socket
    `/data/virt_service/virt_comm/rgm_hmos/uds/virt_ril/virt_ril.sock`). Huawei's host end, `libril_msgtransfer.z.so`,
    normally sits in the RIL host in front of the Balong modem RIL. Here `anco_vrild` (common/anco/vril, an init
    service) loads it on its own, answers its parameters, and puts `libanco_vril.z.so` (Android's RIL_Init interface)
    behind it, answering from slot 1's state as `asteroids_atd` writes it to /data/asteroids/modem-state: SIM, LTE
    registration, operator, and the phone's data call, which anco_vrild activates once through msgtransfer's host
    side. The guest's data call is its cellular link: a veth pair the network broker (libservicebroker_netmanager)
    builds when the phone's default network is cellular, host `ancormnet_data0` at 172.17.0.1, guest `rmnet_data0` at
    172.17.0.2/24, routing table 2019 and NAT. (On Wi-Fi it is `ancowlan0`/`wlan0`, 172.17.1.x; `anco-wlan0`,
    172.17.11.x, exists only with the hotspot on.) Huawei's container engine couldn't build the cellular link from
    this phone's interface name (Kirin's is `rmnet0`): it took only letters and digits in veth names ("host Veth Name
    is invalid"), and its iptables chains (prefix + "_" + host veth name) passed iptables' 28 characters. 65-anco.sh
    binds a patched `librgm_engine_plugin_server.z.so` (any name accepted, shorter chain prefixes; the original bytes
    are checked first). Checked: the guest's MOBILE[LTE] network is VALIDATED and reaches the internet. SIM file reads
    (SIM_IO) and signal strength aren't answered. Container networking isn't set up again until the phone's default
    network changes, so a link that fails to build stays down until then.
  - Identity and Play Protect (2026-11-19): Android's init (Huawei's) takes part of its identity from HarmonyOS
    parameters over /dev/PropBridge (the host's /system/etc/param/param_to_prop.cfg) and the rest from Huawei's
    hw_product props, which made it a Huawei Pura 70 Pro (`HUAWEI/default/HWHBN:...:user/release-keys`) with this
    phone's model number. 65-anco.sh now gives it this phone's identity with a build of its own: the identity lines go
    from param_to_prop.cfg, and a layer over the /sys_prod preset carries hw_product's local.prop with brand and
    manufacturer Nothing, device Asteroids, model A059, name asteroids_anco and fingerprint
    `Nothing/asteroids_anco/Asteroids:16/BP2A.250605.031.A3/104.5.5.111DHSP3:user/release-keys` (not Nothing OS's).
    No Huawei service in the guest minded. Google certifies neither: every check-in that reaches Google comes back
    with `uncertified_status` 3 in Play services' gservices, and Play services then shows its UncertifiedDeviceActivity,
    turns its APIs off ("GoogleAuth.API is not available") and some of its modules crash on that. Sign-in had worked
    on 2026-11-16, before a check-in got through over mobile data. Play services lacks READ_PHONE_STATE, so the IMEI
    isn't part of the check-in.
    Since 2026-12-19 the guest presents Evolution X's certified Nothing Phone (3a) identity instead (per-device file
    `device/asteroids/boot/anco-identity/`, gaps Q8): after one manual clear of GSF, Play services and Play Store data
    the check-in passes, the uncertified notification is gone and the Play Store opens at Sign in. The clear gave GSF a
    new ID.
  - Open: a sensors bridge. 32-bit apps go through Huawei's exagear translator (this
    CPU has no AArch32) and are untested.
- Cangjie apps crashed in their runtime's stack walk with pointer authentication on: the runtime strips the PAC with a
  48-bit mask, our kernel had a 39-bit user address space (gaps.md P5). Fixed at the source on 2026-12-20 with a 48-bit
  kernel, PAC on: Petrelgram 1.7.0 opens (it crashed on the 39-bit kernel with PAC on). Weibo not retested (not installed).
