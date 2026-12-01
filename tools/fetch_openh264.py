"""Download Cisco's prebuilt OpenH264 decoder DLL for Koppile's movies.

Koppile never builds OpenH264 from source and never ships or commits it: this script fetches Cisco's own binary
(which carries Cisco's H.264 patent licence) from Cisco's server, checks it, and puts it next to the game exe.
If it's missing, the game runs without movies (they stay black and can be skipped).

  python tools/fetch_openh264.py [--dest build/recomp]

The version matches the headers the runtime is built with (runtime/oh264/include, 2.4.1). The checksums below were
taken from Cisco's published, signed MD5 (openh264-2.4.1-win64.dll.signed.md5.txt) on 2026-11-25; the script checks
both the MD5 Cisco publishes and our pinned SHA-256 before it keeps the file.

OpenH264 Video Codec provided by Cisco Systems, Inc.
"""
import argparse, hashlib, os, sys, urllib.request
try:
    from bz2 import decompress as bunzip2
except ImportError:            # the small Python that comes with a packaged Koppile has no bz2
    from bunzip2 import bunzip2

VERSION = '2.4.1'
NAME = 'openh264-%s-win64.dll' % VERSION
URL = 'http://ciscobinary.openh264.org/%s.bz2' % NAME
MD5_URL = 'http://ciscobinary.openh264.org/%s.signed.md5.txt' % NAME
MD5 = 'c85406e6b73812ec3fb9da5f898c6a9e'          # Cisco's published MD5 of the DLL
SHA256 = '081b0c081480d177cbfddfbc90b1613640e702f875897b30d8de195cde73dd34'   # checked against Cisco's MD5;
                                                    # the DLL carries a valid Authenticode signature (Cisco WebEx LLC)

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def fetch(url):
    with urllib.request.urlopen(url, timeout=60) as r:
        return r.read()


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--dest', default=os.path.join(ROOT, 'build', 'recomp'), help='folder with the game exe')
    ap.add_argument('--from-file', help='use an already downloaded .bz2 instead of downloading')
    a = ap.parse_args()
    out = os.path.join(a.dest, NAME)
    if os.path.isfile(out):
        data = open(out, 'rb').read()
        if hashlib.md5(data).hexdigest() == MD5 and (not SHA256 or hashlib.sha256(data).hexdigest() == SHA256):
            print('OpenH264 %s already in place: %s' % (VERSION, out)); return 0
        print('the existing %s does not match, fetching it again' % NAME)
    raw = open(a.from_file, 'rb').read() if a.from_file else fetch(URL)
    data = bunzip2(raw)
    md5 = hashlib.md5(data).hexdigest(); sha = hashlib.sha256(data).hexdigest()
    if md5 != MD5:
        print('checksum mismatch: MD5 %s, Cisco publishes %s. Not installed.' % (md5, MD5)); return 1
    if SHA256 and sha != SHA256:
        print('checksum mismatch: SHA-256 %s, expected %s. Not installed.' % (sha, SHA256)); return 1
    if not a.from_file:   # Cisco's MD5 file must agree too
        try:
            pub = fetch(MD5_URL).decode('ascii', 'replace').split()[0].lower()
            if pub != MD5:
                print('Cisco now publishes MD5 %s for %s (expected %s). Not installed.' % (pub, NAME, MD5)); return 1
        except Exception as e:
            print('could not read Cisco\'s MD5 file (%s); the pinned checksums matched, going on' % e)
    os.makedirs(a.dest, exist_ok=True)
    tmp = out + '.part'
    with open(tmp, 'wb') as f: f.write(data)
    os.replace(tmp, out)
    print('OpenH264 %s installed: %s (%d bytes, SHA-256 %s)' % (VERSION, out, len(data), sha))
    print('OpenH264 Video Codec provided by Cisco Systems, Inc.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
