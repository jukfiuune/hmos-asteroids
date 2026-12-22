#!/usr/bin/env python3
"""Lets the stock Email app (com.huawei.hmos.email 17.0.8.333, /system/app/AppEmail) add Gmail accounts.

    patch-email.py <donor AppEmail.hap or ExchangeService.hap> <out.hap>

The app refuses six mail domains before it opens any connection: AccountCheckSettingsViewModel.getUnsupportedSuffixArray
collects them from rawfile/MailSuffix.json, checkUnsupportedAccount compares the address's "@domain" with them, and
executeAccountChecking (both the login page's and the manual settings page's Sign in) shows "Unable to log in with this
account type." and stops. Past that check Gmail is an ordinary IMAP/SMTP account with a password: the app has its
servers (rawfile/providers_product.json) and uses OAuth for petalmail.com and aliyun.com only.

One byte changes: "gmailSuffix": "@gmail.com" becomes "#gmail.com". The compared string always starts with "@" (or is
empty), so the entry can't match; it must not be emptied, since phone clone's recovery compares logins without "@"
too. gmailSuffix has two readers, both of them this kind of list (the other: HmosCloneRecover.handleHostAuth). The
other five domains (Outlook, Yahoo, Hotmail, Live) stay refused. The entry is stored, not compressed, so nothing moves;
its CRC is updated in both zip headers. The bytecode is untouched. Sign the result (sign-email.sh).
"""
import hashlib
import struct
import sys
import zipfile
import zlib

DONOR = {
    "d093de730e7ff51554198beee3df9c24484d268b9459bb818492c4a4e438e1a5": "AppEmail.hap",
    "df160ccf74faf9631536450d6011dfc596c51e9ac4b67155129ebe90d2e6f1fb": "ExchangeService.hap",
}
NAME = "resources/rawfile/MailSuffix.json"
OLD, NEW = b'"gmailSuffix": "@gmail.com"', b'"gmailSuffix": "#gmail.com"'

src, out = sys.argv[1], sys.argv[2]
data = bytearray(open(src, "rb").read())
have = hashlib.sha256(data).hexdigest()
if have not in DONOR:
    sys.exit("%s: sha256 %s is not a donor HAP this patch was made for" % (src, have))

with zipfile.ZipFile(src) as z:
    info, central = z.getinfo(NAME), z.start_dir
if info.compress_type != zipfile.ZIP_STORED or info.flag_bits & 8:
    sys.exit("%s: expected a stored entry without a data descriptor" % NAME)
name_len, extra_len = struct.unpack_from("<HH", data, info.header_offset + 26)
start = info.header_offset + 30 + name_len + extra_len
body = bytes(data[start:start + info.file_size])
if body.count(OLD) != 1:
    sys.exit("%s: found the entry %d times, expected once" % (NAME, body.count(OLD)))
body = body.replace(OLD, NEW)
data[start:start + info.file_size] = body

crc = struct.pack("<I", zlib.crc32(body))
data[info.header_offset + 14:info.header_offset + 18] = crc
pos = central
while data[pos:pos + 4] == b"PK\x01\x02":
    n, e, c = struct.unpack_from("<HHH", data, pos + 28)
    if data[pos + 46:pos + 46 + n] == NAME.encode():
        data[pos + 16:pos + 20] = crc
        break
    pos += 46 + n + e + c
else:
    sys.exit("%s: not in the central directory" % NAME)

open(out, "wb").write(data)
with zipfile.ZipFile(out) as z:
    if z.testzip() or z.read(NAME) != body:
        sys.exit("%s: does not read back" % out)
print("%s: %s, gmail.com no longer refused" % (out, DONOR[have]))
