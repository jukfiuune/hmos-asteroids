"""Plays the kernel (nl80211), qcacld and two access points for donor_wpa.c, with real key derivation, so the donor's
supplicant can be driven through roams and rekeys offline. Test only."""
import hashlib, hmac, os, select, socket, struct, subprocess, threading, time
from cryptography.hazmat.primitives.cmac import CMAC
from cryptography.hazmat.primitives.ciphers.algorithms import AES
from cryptography.hazmat.primitives.keywrap import aes_key_wrap

STA = bytes.fromhex("020000000001")
AP1, AP2 = bytes.fromhex("0200000000a1"), bytes.fromhex("0200000000a2")
IFINDEX, FAMILY, SSID = 7, 28, b"simnet"
CMD = dict(GET_WIPHY=1, NEW_WIPHY=3, GET_INTERFACE=5, NEW_INTERFACE=7, NEW_KEY=11, DEL_KEY=12, GET_REG=31, GET_SCAN=32,
           TRIGGER_SCAN=33, NEW_SCAN_RESULTS=34, CONNECT=46, ROAM=47, DISCONNECT=48, GET_PROTOCOL_FEATURES=95,
           VENDOR=103)
OUI_QCA, ROAM_AUTH = 0x1374, 51


def attr(t, data):
    if isinstance(data, int):
        data = struct.pack("<I", data)
    n = 4 + len(data)
    return struct.pack("<HH", n, t) + data + bytes(-n % 4)


def attrs(b):
    out, i = {}, 0
    while i + 4 <= len(b):
        n, t = struct.unpack_from("<HH", b, i)
        if n < 4:
            break
        out[t & 0x3fff] = b[i + 4:i + n]
        i += (n + 3) & ~3
    return out


def nlmsg(kind, flags, seq, pid, body):
    return struct.pack("<IHHII", 16 + len(body), kind, flags, seq, pid) + body


def ie(t, b):
    return bytes([t, len(b)]) + b


def rsne(akm, caps, pmkid=None):
    s = b"\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac" + bytes([akm]) + struct.pack("<H", caps)
    if pmkid:
        s += b"\x01\x00" + pmkid
    return ie(48, s)


# SAE (hunting and pecking, group 19), the access point's side
P = 2**256 - 2**224 + 2**192 + 2**96 - 1
B = 0x5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b
R = 0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551


def ec_add(a, b):
    if not a or not b:
        return a or b
    if a[0] == b[0]:
        if (a[1] + b[1]) % P == 0:
            return None
        m = (3 * a[0] * a[0] - 3) * pow(2 * a[1], -1, P)
    else:
        m = (b[1] - a[1]) * pow(b[0] - a[0], -1, P)
    x = (m * m - a[0] - b[0]) % P
    return x, (m * (a[0] - x) - a[1]) % P


def ec_mul(k, a):
    r = None
    while k:
        if k & 1:
            r = ec_add(r, a)
        a, k = ec_add(a, a), k >> 1
    return r


def kdf(key, label, ctx, bits):
    return b"".join(hmac.new(key, struct.pack("<H", i + 1) + label + ctx + struct.pack("<H", bits), hashlib.sha256)
                    .digest() for i in range(-(-bits // 256)))


class Sae:
    def __init__(self, ap, password):
        i = 0
        while True:
            i += 1
            seed = hmac.new(max(ap, STA) + min(ap, STA), password + bytes([i]), hashlib.sha256).digest()
            x = int.from_bytes(kdf(seed, b"SAE Hunting and Pecking", P.to_bytes(32, "big"), 256), "big")
            y2 = (x * x * x - 3 * x + B) % P
            y = pow(y2, (P + 1) // 4, P)
            if x < P and y * y % P == y2:
                break
        self.pwe = x, y if (y ^ seed[31]) & 1 == 0 else P - y
        self.rand, mask = (int.from_bytes(os.urandom(31), "big") for _ in range(2))
        self.scalar = (self.rand + mask) % R
        e = ec_mul(mask, self.pwe)
        self.element = e[0], P - e[1]

    def commit(self, peer):
        """Takes the peer's commit fields, returns ours."""
        b32 = lambda v: v.to_bytes(32, "big")
        s, e = int.from_bytes(peer[2:34], "big"), (int.from_bytes(peer[34:66], "big"), int.from_bytes(peer[66:98], "big"))
        k = ec_mul(self.rand, ec_add(ec_mul(s, self.pwe), e))[0]
        ctx = b32((self.scalar + s) % R)
        out = kdf(hmac.new(bytes(32), b32(k), hashlib.sha256).digest(), b"SAE KCK and PMK", ctx, 512)
        self.kck, self.pmk, self.pmkid = out[:32], out[32:], ctx[:16]
        self.mine, self.peer = b32(self.scalar) + b32(self.element[0]) + b32(self.element[1]), peer[2:98]
        return b"\x13\x00" + self.mine

    def confirm(self, peer):
        """Checks the peer's confirm, returns ours (None if the peer's is wrong)."""
        if hmac.new(self.kck, peer[:2] + self.peer + self.mine, hashlib.sha256).digest() != peer[2:34]:
            return None
        return b"\x01\x00" + hmac.new(self.kck, b"\x01\x00" + self.mine + self.peer, hashlib.sha256).digest()


class Keys:
    """A PTK and what is done with it. sae: AKM 8 (SHA-256 KDF, AES-CMAC); else AKM 2 (SHA-1 PRF, HMAC-SHA1)."""

    def __init__(self, sae, pmk, aa, anonce, snonce):
        self.sae = sae
        d = min(aa, STA) + max(aa, STA) + min(anonce, snonce) + max(anonce, snonce)
        label = b"Pairwise key expansion"
        if sae:
            k = b"".join(hmac.new(pmk, struct.pack("<H", i) + label + d + struct.pack("<H", 384), hashlib.sha256)
                         .digest() for i in (1, 2))
        else:
            k = b"".join(hmac.new(pmk, label + b"\0" + d + bytes([i]), hashlib.sha1).digest() for i in range(3))
        self.kck, self.kek, self.tk = k[:16], k[16:32], k[32:48]

    def mic(self, frame):
        if self.sae:
            c = CMAC(AES(self.kck))
            c.update(frame)
            return c.finalize()
        return hmac.new(self.kck, frame, hashlib.sha1).digest()[:16]


def eapol_key(info, replay, nonce=bytes(32), data=b"", keys=None, sae=True, keylen=16):
    info |= 0 if sae else 2
    if keys and data and info & 0x1000:
        if len(data) % 8 or len(data) < 16:
            data += b"\xdd"
            data += bytes(-len(data) % 8)
        data = aes_key_wrap(keys.kek, data)
    f = struct.pack(">BHHQ", 2, info, keylen, replay) + nonce + bytes(32) + bytes(16) + struct.pack(">H", len(data)) + data
    f = struct.pack(">BBH", 2, 3, len(f)) + f
    if keys:
        f = f[:81] + keys.mic(f) + f[97:]
    return f


class Sim:
    def __init__(self, work, launch, sae=True, preload=True):
        self.sae, self.akm = sae, 8 if sae else 2
        self.caps = 0xc0 if sae else 0
        self.pmk = {} if sae else dict.fromkeys((AP1, AP2), hashlib.pbkdf2_hmac("sha1", b"simulated", SSID, 4096, 32))
        self.pmkid, self.sae_run, self.mgmt, self.connecting = {}, {}, None, None
        self.assoc = None       # BSSID the "driver" is on
        self.nl, self.pkt, self.ctrl = [], [], None
        self.log = []           # (time, what, detail): what the supplicant asked for
        self.keys_set, self.rx = [], []
        self.cv = threading.Condition()
        self.igtk = os.urandom(16)
        for f in ("sim.sock", "wpa-roam-auth.txt", "ctrl.me", "ctrl/wlan0"):
            if os.path.exists(f"{work}/{f}"):
                os.unlink(f"{work}/{f}")
        self.srv = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        cwd = os.getcwd()
        os.chdir(work)          # AF_UNIX paths are short
        self.srv.bind("sim.sock")
        os.chdir(cwd)
        self.srv.listen(32)
        net = 'key_mgmt=SAE\n sae_password="simulated"\n ieee80211w=2' if sae else 'key_mgmt=WPA-PSK\n psk="simulated"'
        open(f"{work}/wpa.conf", "w").write("ctrl_interface=/data/local/tmp/ctrl\nap_scan=1\nnetwork={\n ssid=\"simnet\"\n proto=RSN\n "
                                            "pairwise=CCMP\n group=CCMP\n disabled=1\n %s\n}\n" % net)
        self.out = open(f"{work}/wpa.log", "w")
        self.work = work
        self.p = subprocess.Popen(launch(work, preload), stdout=self.out, stderr=subprocess.STDOUT)
        threading.Thread(target=self.serve, daemon=True).start()

    # plumbing
    def serve(self):
        info = {self.srv: None}
        while True:
            for s in select.select(list(info), [], [])[0]:
                if s is self.srv:
                    c = s.accept()[0]
                    kind, *rest = c.recv(64).decode().split()
                    info[c] = (kind, int(rest[0]) if rest else 0)
                    with self.cv:
                        if kind == "C":
                            self.ctrl = c
                            del info[c]
                        if kind == "N":
                            self.nl.append((c, info[c][1]))
                        if kind == "P":
                            self.pkt.append(c)
                        self.cv.notify_all()
                    continue
                try:
                    b = s.recv(65536)
                except OSError:
                    b = b""
                if not b:
                    kind = info.pop(s)[0]
                    with self.cv:
                        self.nl = [x for x in self.nl if x[0] is not s]
                        self.pkt = [x for x in self.pkt if x is not s]
                    s.close()
                    continue
                try:
                    if info[s][0] == "N":
                        self.genl(s, info[s][1], b)
                    elif info[s][0] == "R":
                        k, fl, seq = struct.unpack_from("<HHI", b, 4)
                        s.send(nlmsg(2, 0, seq, info[s][1], struct.pack("<i", 0) + b[:16]))
                    else:
                        with self.cv:
                            self.rx.append((time.monotonic(), b[:6], b[6:]))
                            self.cv.notify_all()
                except OSError:
                    pass

    def genl(self, s, pid, b):
        size, kind, flags, seq = struct.unpack_from("<IHHI", b)
        cmd, a = b[16], attrs(b[20:size])
        dump = flags & 0x300 == 0x300
        multi = 2 if dump else 0
        rep = []
        put = lambda c, body, fam=FAMILY: rep.append(nlmsg(fam, multi, seq, pid, bytes([c, 1, 0, 0]) + body))
        err = 0
        if kind == 16:  # nlctrl
            groups = b"".join(attr(i + 1, attr(1, g + b"\0") + attr(2, i + 2)) for i, g in
                              enumerate((b"scan", b"mlme", b"regulatory", b"vendor", b"config")))
            nl = attr(2, b"nl80211\0") + attr(1, struct.pack("<H", FAMILY)) + attr(3, 1) + attr(4, 0) + attr(5, 330)
            ct = attr(2, b"nlctrl\0") + attr(1, struct.pack("<H", 16)) + attr(3, 2) + attr(4, 0) + attr(5, 10)
            name = a.get(2, b"").rstrip(b"\0")
            if dump or name == b"nl80211":
                put(1, nl + attr(7, groups), 16)
            if dump or name == b"nlctrl":
                put(1, ct + attr(7, attr(1, attr(1, b"notify\0") + attr(2, 16))), 16)
            if not rep:
                err = -2
        elif kind == FAMILY:
            if cmd == 58 and a.get(101, b"")[:1] == b"\xb0":   # REGISTER_FRAME: where authentication frames go
                self.mgmt = s
            if cmd == CMD["CONNECT"]:   # EXTERNAL_AUTH goes only to the socket that owns the connection
                self.owner = s
            err = self.nl80211(cmd, a, put)
        if dump:
            rep.append(nlmsg(3, 2, seq, pid, struct.pack("<i", 0)))
            s.send(b"".join(rep))
            return
        for r in rep:
            s.send(r)
        if flags & 4 or err or not rep:
            s.send(nlmsg(2, 0, seq, pid, struct.pack("<i", err) + b[:16]))

    def bss(self, ap):
        body = ie(0, SSID) + ie(1, bytes([0x8c, 0x12, 0x98, 0x24, 0xb0, 0x48, 0x60, 0x6c])) + rsne(self.akm, self.caps)
        n = attr(1, ap) + attr(2, 5240 if ap == AP2 else 5180) + attr(3, struct.pack("<Q", 1000)) + \
            attr(4, struct.pack("<H", 100)) + attr(5, struct.pack("<H", 0x511)) + attr(6, body) + attr(11, body) + \
            attr(7, struct.pack("<i", -5000)) + attr(10, 100)
        return n + (attr(9, 1) if ap == self.assoc else b"")

    def nl80211(self, cmd, a, put):
        now = time.monotonic()
        with self.cv:
            self.log.append((now, cmd, a))
            self.cv.notify_all()
        if cmd == CMD["GET_PROTOCOL_FEATURES"]:
            put(cmd, attr(173, 1))
        elif cmd == CMD["GET_WIPHY"]:
            freqs = b"".join(attr(i, attr(1, f)) for i, f in enumerate((5180, 5240)))
            rates = b"".join(attr(i, attr(1, r)) for i, r in enumerate((60, 120, 240)))
            cmds = b"".join(attr(i + 1, c) for i, c in enumerate((46, 48, 33, 11, 59, 68)))
            put(CMD["NEW_WIPHY"], attr(1, 0) + attr(2, b"phy0\0") + attr(43, b"\x10") + attr(123, b"\x10") +
                attr(56, struct.pack("<H", 2000)) + attr(32, attr(2, b"") + attr(3, b"") + attr(8, b"")) +
                attr(22, attr(1, attr(1, freqs) + attr(2, rates))) + attr(50, cmds) + attr(104, b"") +
                attr(57, struct.pack("<III", 0x000fac04, 0x000fac02, 0x000fac06)) + attr(131, b"") +
                attr(143, 1 << 5) + attr(217, bytes(8)) + attr(70, b""))
        elif cmd == CMD["GET_INTERFACE"]:
            put(CMD["NEW_INTERFACE"], attr(3, IFINDEX) + attr(4, b"wlan0\0") + attr(5, 2) + attr(1, 0) + attr(6, STA) +
                attr(153, struct.pack("<Q", 1)))
        elif cmd == CMD["GET_REG"]:
            put(cmd, attr(33, b"BG\0") + attr(34, attr(0, attr(1, 0) + attr(2, 5150000) + attr(3, 5350000) +
                                                          attr(4, 160000) + attr(6, 2300))))
        elif cmd == CMD["GET_SCAN"]:
            for ap in (AP1, AP2):
                put(CMD["NEW_SCAN_RESULTS"], attr(3, IFINDEX) + attr(47, self.bss(ap)))
        elif cmd == CMD["TRIGGER_SCAN"]:
            head = attr(1, 0) + attr(3, IFINDEX) + attr(153, struct.pack("<Q", 1))
            tail = attr(45, attr(0, b"")) + attr(44, attr(0, 5180) + attr(1, 5240))
            threading.Timer(0.2, lambda: (self.event(CMD["TRIGGER_SCAN"], head + tail),
                                          self.event(CMD["NEW_SCAN_RESULTS"], head + tail))).start()
        elif cmd == CMD["CONNECT"]:
            self.connecting, self.req_ie = a.get(6) or a.get(200) or AP1, a.get(42, b"")
            pmkid = self.pmkid.get(self.connecting)
            if self.sae and not (pmkid and pmkid in self.req_ie):
                self.external_auth(self.connecting)
            else:
                threading.Timer(0.2, self.connected).start()
        elif cmd == 59:     # FRAME: an SAE frame for the access point
            put(cmd, attr(88, struct.pack("<Q", 1)))
            threading.Timer(0.02, self.sae_frame, (a[51],)).start()
        elif cmd == 127:    # EXTERNAL_AUTH: the supplicant is done with SAE
            if a.get(72) == b"\0\0" and self.connecting:
                threading.Timer(0.1, self.connected).start()
        elif cmd == CMD["DISCONNECT"]:
            self.assoc = None
            threading.Timer(0.05, lambda: self.event(CMD["DISCONNECT"], attr(1, 0) + attr(3, IFINDEX) +
                            attr(54, struct.pack("<H", 3)))).start()
        elif cmd == CMD["NEW_KEY"]:
            k = attrs(a.get(80, b"")) if 80 in a else {}
            with self.cv:
                self.keys_set.append((a.get(7) or k.get(1), a.get(6), (a.get(8) or k.get(2) or b"\xff")[0]))
                self.cv.notify_all()
        return 0

    def connected(self):
        ap, self.connecting = self.connecting, None
        if ap:
            self.assoc = ap
            self.event(CMD["CONNECT"], attr(1, 0) + attr(3, IFINDEX) + attr(6, ap) + attr(77, self.req_ie) +
                       attr(78, ie(1, b"\x8c\x12")) + attr(72, struct.pack("<H", 0)))

    def external_auth(self, ap):
        """The driver asks the supplicant to run SAE with ap (to connect, or for a roam candidate)."""
        self.sae_run[ap] = Sae(ap, b"simulated")
        body = attr(1, 0) + attr(3, IFINDEX) + attr(76, struct.pack(">I", 0x000fac08)) + attr(260, 0) + attr(245, ap) + \
            attr(52, SSID)
        threading.Timer(0.1, lambda: self.owner.send(nlmsg(FAMILY, 0, 0, 0, bytes([127, 1, 0, 0]) + body))).start()

    def sae_frame(self, f):
        ap, (alg, step, status) = f[4:10], struct.unpack_from("<HHH", f, 24)
        head = attr(1, 0) + attr(3, IFINDEX) + attr(153, struct.pack("<Q", 1))
        self.mgmt.send(nlmsg(FAMILY, 0, 0, 0, bytes([60, 1, 0, 0]) + head + attr(88, struct.pack("<Q", 1)) + attr(51, f) +
                             attr(92, b"")))
        run = self.sae_run.get(ap)
        if alg != 3 or status or not run:
            return
        body = run.commit(f[30:]) if step == 1 else run.confirm(f[30:])
        if step == 2 and body:
            self.pmk[ap], self.pmkid[ap] = run.pmk, run.pmkid
        if body:
            r = b"\xb0\0\0\0" + STA + ap + ap + b"\0\0" + struct.pack("<HHH", 3, step, 0) + body
            self.mgmt.send(nlmsg(FAMILY, 0, 0, 0, bytes([59, 1, 0, 0]) + head + attr(38, 5240 if ap == AP2 else 5180) +
                                 attr(51, r)))

    def event(self, cmd, body, pid=0):
        with self.cv:   # the second netlink socket the supplicant opens is the one for events
            if len(self.nl) < 2 or self.p.poll() is not None:
                return      # a timer that outlived the supplicant
            s = self.nl[1][0]
        s.send(nlmsg(FAMILY, 0, 0, pid, bytes([cmd, 1, 0, 0]) + body))

    def cmd(self, c):
        with self.cv:
            self.cv.wait_for(lambda: self.ctrl, 60)
        self.ctrl.settimeout(30)
        self.ctrl.send(c.encode())
        return self.ctrl.recv(8192).decode(errors="replace")

    def status(self):
        return dict(l.split("=", 1) for l in self.cmd("STATUS").splitlines() if "=" in l)

    def until(self, f, t=20):
        end = time.monotonic() + t
        while time.monotonic() < end:
            if f():
                return True
            time.sleep(0.1)
        return False

    # the access point
    def eapol(self, ap, frame):
        for s in self.pkt:
            s.send(ap + frame)

    def answer(self, since, t=3):
        """The supplicant's next EAPOL-Key frame after index since: (info, replay, nonce, frame) or None."""
        with self.cv:
            if not self.cv.wait_for(lambda: len(self.rx) > since, t):
                return None
            f = self.rx[since][2]
        return struct.unpack_from(">H", f, 5)[0], struct.unpack_from(">Q", f, 9)[0], f[17:49], f

    def mic_ok(self, keys, f):
        return hmac.compare_digest(keys.mic(f[:81] + bytes(16) + f[97:]), f[81:97])

    def handshake(self, ap, replay, pmkid=True):
        """The AP's side of a 4-way handshake; returns the keys, or None if the supplicant doesn't do its part. As a
        WPA3 access point does, message 1 names the PMK, unless pmkid is false: then the supplicant's current one."""
        kde = ie(0xdd, b"\x00\x0f\xac\x04" + self.pmkid[ap]) if self.sae and pmkid else b""
        anonce, n = os.urandom(32), len(self.rx)
        self.eapol(ap, eapol_key(0x0088, replay, anonce, kde, sae=self.sae))
        m2 = self.answer(n)
        if not m2:
            return None
        keys = Keys(self.sae, self.pmk[ap], ap, anonce, m2[2])
        if not self.mic_ok(keys, m2[3]):
            return None
        gtk, k0 = os.urandom(16), len(self.keys_set)
        data = rsne(self.akm, self.caps) + ie(0xdd, b"\x00\x0f\xac\x01\x01\x00" + gtk)
        if self.sae:
            data += ie(0xdd, b"\x00\x0f\xac\x09\x04\x00" + bytes(6) + self.igtk)
        n = len(self.rx)
        self.eapol(ap, eapol_key(0x13c8, replay + 1, anonce, data, keys, self.sae))
        m4 = self.answer(n)
        if not m4 or not self.mic_ok(keys, m4[3]):
            return None
        if not self.until(lambda: {keys.tk, gtk} <= {k[0] for k in self.keys_set[k0:]}, 3):
            return None
        return keys

    def group_rekey(self, ap, keys, replay, wait=3):
        """Returns (answered with a valid MIC, new group key installed)."""
        gtk, n = os.urandom(16), len(self.rx)
        data = ie(0xdd, b"\x00\x0f\xac\x01\x02\x00" + gtk)
        if self.sae:
            data += ie(0xdd, b"\x00\x0f\xac\x09\x05\x00" + bytes(6) + os.urandom(16))
        self.eapol(ap, eapol_key(0x1380, replay, data=data, keys=keys, sae=self.sae, keylen=16))
        g2 = self.answer(n, wait)
        return bool(g2 and self.mic_ok(keys, g2[3]) and g2[1] == replay), \
            self.until(lambda: any(k[0] == gtk for k in self.keys_set), 1)

    # the driver
    def connect(self):
        self.cmd("PING")
        r = self.cmd("SELECT_NETWORK 0")
        assert r.startswith("OK"), "SELECT_NETWORK: " + r
        assert self.until(lambda: self.assoc and self.status().get("wpa_state") in ("ASSOCIATED", "4WAY_HANDSHAKE")), \
            "no association: %s" % self.status()
        self.keys = self.handshake(self.assoc, 1)
        assert self.keys and self.until(lambda: self.status().get("wpa_state") == "COMPLETED"), "no first connection"

    def roam(self, order="vendor-first", authorized=1, replay=5, change=None, gap=0.0, vendor=True, between=None):
        """The firmware roams to the other AP by itself. change(dict) edits the vendor event's attributes, raw or
        parsed ones: {1 BSSID, 2 req IE, 3 resp IE, 4 authorized, 5 replay counter, 6 KCK, 7 KEK}, "ifindex", "pid"."""
        ap = AP2 if self.assoc == AP1 else AP1
        if self.sae and ap not in self.pmk:
            self.external_auth(ap)
            assert self.until(lambda: ap in self.pmk, 10), "no SAE with the roam candidate"
            time.sleep(1)
        self.assoc = ap
        keys = Keys(self.sae, self.pmk[ap], ap, os.urandom(32), os.urandom(32))
        req = ie(0, SSID) + rsne(self.akm, self.caps, self.pmkid[ap] if self.sae else None)
        resp = ie(1, b"\x8c\x12\x98\x24")
        v = {1: ap, 2: req, 3: resp, 4: bytes([authorized]), "ifindex": IFINDEX, "pid": 0}
        if authorized:
            v.update({5: struct.pack(">Q", replay), 6: keys.kck, 7: keys.kek, 14: b"\0\0"})
        if change:
            change(v)
        data = v.get("raw") or b"".join(attr(k, d) for k, d in v.items() if isinstance(k, int))
        ve = attr(1, 0) + attr(153, struct.pack("<Q", 1)) + attr(3, v["ifindex"]) + attr(195, OUI_QCA) + \
            attr(196, ROAM_AUTH) + attr(197, data)
        steps = [lambda: self.event(CMD["ROAM"], attr(1, 0) + attr(3, IFINDEX) + attr(6, ap) + attr(77, req) + attr(78, resp))]
        if vendor:
            steps.insert(0 if order == "vendor-first" else 1, lambda: self.event(CMD["VENDOR"], ve, v["pid"]))
        self.t_roam = time.monotonic()
        for i, f in enumerate(steps):
            if i:
                if between:
                    between()
                time.sleep(gap)
            f()
        return ap, keys

    def disconnects(self):
        return [round(t - self.t_roam, 1) for t, c, _ in self.log if c == CMD["DISCONNECT"] and t >= self.t_roam]

    def shim_log(self):
        try:
            return open(f"{self.work}/wpa-roam-auth.txt").read()
        except FileNotFoundError:
            return ""

    def close(self):
        self.p.kill()
        self.p.wait()
        self.out.close()
