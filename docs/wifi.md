# Wi-Fi

QCA6750 (WPSS remoteproc, qcacld `qca_cld3_qca6750` over icnss2). Scans, connects (WPA2, DHCP), reaches the internet
(checked 2026-11-14: connected, `wlan0` has an address). Wi-Fi 6 is reported to the UI.

## Bring-up (2026-11-12)

- Firmware: `qca6750/wpss.mdt` is on the modem partition (M1 mounts it at `/vendor/firmware_mnt`); prep.sh bind-mounts
  it onto an empty `firmware_mnt` in our overlay. `echo 1 > /sys/kernel/icnss/wpss_boot` boots WPSS.
- Driver config: qcacld wants `wlan/qca_cld/qca6750/WCNSS_qcom_cfg.ini` (Android's, in `platform/qcom/wifi/`, installed under our
  `/vendor/firmware`); without it the probe fails silently with -1.
- HarmonyOS: the donor's `wifi_host` (hdf host 14), `wpa_host` (15) and `hostapd_host` (16) from chip_prod's
  hdf_devhost.cfg, plus `/data/service/el1/public/wifi`. The donor's Wi-Fi HAL works over nl80211 as is.
- Category: sheng's preload in wifi_host (`platform/qcom/wifi/sheng`) answers Huawei's private `CMD_WIFI_CATEGORY` ioctl (HE,
  so Wi-Fi 6; log `/data/local/tmp/sheng-wifi-category-v134.txt`).

## MAC and timing

- The device tree's `use-nv-mac` made icnss2 wait for the modem's DMS service for the MAC (200 × 50 ms) and then fail.
  `platform/qcom/wifi/icnss2-no-dms-mac.patch` asks once and goes on; vendor_boot carries the rebuilt icnss2.ko (applied in the PC's module tree).
  Before it, the driver came up at ~41 s and wifi_manager's one restore of the saved state (~13 s into boot) found
  nothing, so Wi-Fi stayed off after boot; now it connects ~50 s after boot.
- Since the modem runs ([modem.md](modem.md)), icnss2 gets the real MAC from DMS. Without the modem, the firmware
  reports the chip's own (its factory address); this qcacld build ignores wlan_mac.bin (WLAN_MAC_ADDR_UPDATE_DISABLE)
  and cnss_utils' debugfs MAC write rejects everything.

## Roaming (2026-12-22)

qcacld's firmware roams between access points by itself, 4-way handshake included (`key_mgmt_offload`). It reports a roam
twice: nl80211's `CMD_ROAM`, and Qualcomm's vendor event `KEY_MGMT_ROAM_AUTH` (OUI 0x1374, 51) with whether it
authenticated, the new KCK and KEK, and the EAPOL-Key replay counter. Upstream's wpa_supplicant reads the vendor event only
when built with `CONFIG_DRIVER_NL80211_QCA`; Huawei's `libwpa.z.so` isn't. It took every such roam for one with the
handshake still to come, waited 10 s and disconnected (reason 3, "locally generated"), then connected again about 2 s later:
Wi-Fi dropping out for a few seconds, at random. In the kernel log: "Roam with ..." and 10 s later `disconnect_sync`.

- Fix: `platform/qcom/wifi/roam-auth/roam_auth.c`, preloaded into wpa_host. It is the missing driver half: it reads the
  vendor event and puts its contents in the roam event the donor's driver gives its core, whose own code for authorized
  roams (still in the binary) ends the timeout and takes over the PMK, KCK, KEK and replay counter. So the access point's
  later group and pairwise rekeys work, and replayed ones are refused.
- A roam counts as authenticated only if the firmware's event says so, it is from the kernel, belongs to the same roam
  (interface, BSSID, request and response IEs, within 2 s) and has valid keys and a replay counter (which only FT may
  lack). Otherwise the supplicant gets what it got before, 10 s timeout included. Either event may come first.
- How: its constructor loads libwpa and points three of libwpa's import slots at itself (no code is changed). Only the
  donor build it was made for (build ID checked) is touched. **With another donor: check the offsets of `assoc_info` and
  the build ID in roam_auth.c**; until then it is off and says so.
- Log: `/data/local/tmp/wpa-roam-auth.txt` ("roam: on" at each start of wpa_host, one line per roam; no names, addresses or
  keys). `scripts/health.sh` checks it.
- Tests, on the PC: `platform/qcom/wifi/roam-auth/test/run.sh` runs the donor's own supplicant under qemu against a
  simulated kernel and access points (WPA2 and WPA3, both orders, rekeys, replays, and 21 ways an event can be unusable;
  also that without the fix it does disconnect after 10 s). The events themselves are written after qcacld's source, not
  recorded from the phone.

Measured on the phone (2026-12-22, image f1af2743d1fc0f60, a WPA3 network with a 2.4 and a 5 GHz access point in range, on
the charger):

- Boot: connected, and a roam the firmware did by itself 12 s later. No disconnect after it.
- 12 firmware roams, all "authenticated by the firmware", none followed by a disconnect. Two were the firmware's own
  decision; ten were asked of it with qcacld's FASTREASSOC (`scripts/phone-tools/wifi-roam-test.c`: the same firmware roam
  and handshake, only the trigger differs), each 0.10-0.31 s and held 12 s or more. The vendor event came second in 2 of the
  12. A ping each second over five of them: 70 of 70 answered.
- Group rekey: 42 min after a roam of the firmware's own, with no handshake by the supplicant in between, the access point
  sent a group key message with replay counter 3; it was accepted and answered, and the connection stayed (15 of 15 pings).
  So the firmware's KCK and replay counter are usable as they come, byte order included.
- Wi-Fi off and on in Control Center, three times: an address after about 2 s, "roam: on" each time (wpa_host is a new
  process each time). No crash of a Wi-Fi process.

Not checked on the phone: a WPA2 network, a roam during or after a real suspend (needs the cable out), walking between access
points, a pairwise rekey, the hotspot with this image.

To take it out: remove its line from the preloads in `build/asteroids/services.sh`.

## Suspend

With no wake-on-WLAN triggers, cfg80211 disconnects at suspend and qcacld's teardown aborts it. `platform/qcom/wifi/wowlan.c`
sets "any" over nl80211 (svc/booted.sh, once phy0 exists: "wowlan: phy0 wakes on any"). [power.md](power.md).

## Hotspot (2026-11-16)

Control Center's Personal hotspot starts it: wifi_manager turns wlan0 into the access point (Wi-Fi as a client stops
meanwhile), hostapd_host runs hostapd on it ("AP-ENABLED"), wifi_manager's own DHCP server serves 192.168.43.0/24, and
netmanager's sharing puts in the NAT (MASQUERADE out of rmnet_data0) and forwarding rules, taking our mobile data
connection ([modem.md](modem.md)) as the upstream. Checked with another device as the client: it gets an address and reaches the internet.

- What stopped it: before starting hostapd, wifi_manager sets a country code on the AP interface and gives up on the
  hotspot if that fails ("set countryCode=CN failed", "Ap start fail"). The donor's vendor HAL (libwifi_hal_hw) sends
  it as a vendor command of Huawei's chip (OUI 0x1018), which qcacld doesn't know. The Wi-Fi preload in wifi_host
  (`platform/qcom/wifi/sheng/country_code_v134.c`) patches that HAL function (SetCountryCodeCommand, its function
  table's wifiSetCountryCode) to return success once the HAL is loaded, after checking its first instructions; the
  regulatory domain stays the driver's. The code asked for is the framework's default (CN), not the SIM's
  country, so applying it would be wrong. `/data/local/tmp/wifi-country-code.txt` says whether the patch went in.
- Wrapping the HAL's dlsym lookup instead broke wifi_host (and with it Wi-Fi): its linker namespaces resolve dlsym by
  the caller, which became the preload.
- Swapping files into wifi_host by bind mounts in init's namespace doesn't reach it (its sandbox keeps the image's).
- Control Center's tile can keep a stale "on" after a failed start; the next tap then turns it off.

## Open

- Sharing Wi-Fi (STA+AP at once).
- Wi-Fi Direct and 5/6 GHz behaviour: untested.
- Roaming: what "Not checked on the phone" lists above.
