"""Helpers for the host protocol tests: independent MeshCore crypto/packet code (built on the
`cryptography` package, following the MeshCore docs) and a runner for harness.exe."""
import hashlib, hmac, os, struct, subprocess, sys
from cryptography.hazmat.primitives.asymmetric import ed25519, x25519
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

HERE = os.path.dirname(os.path.abspath(__file__))
P = 2**255 - 19
BASE = 1800000000          # the harness clock starts here
PUBLIC_KEY = bytes.fromhex('8b3387e9c5cdea6ac9e5edbaa115cd72')
TEST_KEY = hashlib.sha256(b'#test').digest()[:16]


def sha256(*parts):
    h = hashlib.sha256()
    for p in parts:
        h.update(p)
    return h.digest()


class Node:
    """An identity in the format of orlp/ed25519 (64 byte expanded private key)."""
    def __init__(self, seed_start):
        seed = bytes(range(seed_start, seed_start + 32))
        h = hashlib.sha512(seed).digest()
        a = bytearray(h[:32]); a[0] &= 248; a[31] &= 63; a[31] |= 64
        self.scalar = bytes(a)
        self.prv = self.scalar + h[32:]
        self.key = ed25519.Ed25519PrivateKey.from_private_bytes(seed)
        self.pub = self.key.public_key().public_bytes_raw()


def _ed_to_mont(pub):
    y = int.from_bytes(pub, 'little') & ((1 << 255) - 1)
    return ((1 + y) * pow(1 - y, P - 2, P) % P).to_bytes(32, 'little')


def ecdh(me, other_pub):
    return x25519.X25519PrivateKey.from_private_bytes(me.scalar).exchange(
        x25519.X25519PublicKey.from_public_bytes(_ed_to_mont(other_pub)))


def _aes(key16, data, encrypt):
    c = Cipher(algorithms.AES(key16), modes.ECB())
    x = c.encryptor() if encrypt else c.decryptor()
    return x.update(data) + x.finalize()


def enc_mac(secret32, plain):
    """MeshCore encrypt-then-MAC: AES-128-ECB (zero padded) + 2 byte HMAC-SHA256 with the 32 byte secret."""
    if len(plain) % 16:
        plain += b'\0' * (16 - len(plain) % 16)
    ct = _aes(secret32[:16], plain, True)
    return hmac.new(secret32, ct, 'sha256').digest()[:2] + ct


def mac_dec(secret32, blob):
    mac, ct = blob[:2], blob[2:]
    assert hmac.new(secret32, ct, 'sha256').digest()[:2] == mac, 'bad MAC'
    return _aes(secret32[:16], ct, False)


def channel_secret(key16):
    return key16 + b'\0' * 16


def pkt(route, ptype, payload, path=b''):
    return bytes([(ptype << 2) | route, len(path)]) + path + payload


def parse(raw):
    route, ptype, i = raw[0] & 3, (raw[0] >> 2) & 15, 1
    if route in (0, 3):
        i += 4
    path_len = raw[i]; i += 1
    n = (path_len & 63) * ((path_len >> 6) + 1)
    return dict(route=route, type=ptype, path_len=path_len, path=raw[i:i + n], payload=raw[i + n:])


def advert(node, name, ts, flags=0x81):
    app = bytes([flags]) + name
    return pkt(1, 4, node.pub + struct.pack('<I', ts) + node.key.sign(node.pub + struct.pack('<I', ts) + app) + app)


class Session:
    """Builds a script for harness.exe, runs it and sorts the output by MARK section."""
    def __init__(self, node):
        self.lines = ['IDENT %s %s' % (node.prv.hex(), node.pub.hex())]
        self.sections, self.raw = {}, ''
        self.fails = 0

    def cmd(self, b): self.lines.append('CMD ' + b.hex())
    def rx(self, b, snr=20): self.lines.append('RX %s %d' % (b.hex(), snr))
    def advance(self, ms): self.lines.append('ADVANCE %d' % ms)
    def mark(self, name): self.lines.append('MARK ' + name)

    def run(self):
        exe = os.path.join(HERE, 'harness.exe' if os.name == 'nt' else 'harness')
        res = subprocess.run([exe], input='\n'.join(self.lines) + '\n', capture_output=True, text=True)
        if res.returncode != 0:
            print(res.stderr)
            sys.exit('harness failed')
        self.raw = res.stdout
        cur = None
        for line in res.stdout.splitlines():
            if line.startswith('MARK '):
                cur = line[5:].split()[0]
                self.sections.setdefault(cur, [])
            elif cur and (line.startswith('FRAME ') or line.startswith('TX ')):
                kind, h = line.split(' ', 1)
                b = bytes.fromhex(h)
                if kind == 'FRAME' and b[0] == 0x88:   # RX log pushes are informational
                    continue
                self.sections[cur].append((kind, b))

    def frames(self, s): return [b for k, b in self.sections[s] if k == 'FRAME']
    def txs(self, s): return [b for k, b in self.sections[s] if k == 'TX']

    def check(self, cond, msg):
        print(('ok   ' if cond else 'FAIL ') + msg)
        if not cond:
            self.fails += 1

    def finish(self):
        print('\n%d failure(s)' % self.fails)
        return 1 if self.fails else 0
