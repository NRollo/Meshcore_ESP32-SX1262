"""Path return, direct routing, contact import/export, signing, datagrams, auto-add policy and repeating."""
import struct, sys
from cryptography.hazmat.primitives.asymmetric import ed25519
from mcsim import *

NODE, PEER, PEER2, PEER3 = Node(1), Node(101), Node(51), Node(151)
SECRET = ecdh(NODE, PEER.pub)

s = Session(NODE)
s.mark('start');        s.cmd(b'\x01' + b'\0' * 7 + b'pytest'); s.cmd(b'\x16\x03')
s.mark('set_channel');  s.cmd(b'\x20\x01' + b'#test'.ljust(32, b'\0') + TEST_KEY)
s.mark('rx_advert');    s.rx(advert(PEER, b'PyPeer', BASE + 150))

# a text goes out; the peer answers with a PATH packet carrying the ACK and the route [AA BB]
t1 = BASE + 200
s.mark('send1');        s.cmd(b'\x02\x00\x00' + struct.pack('<I', t1) + PEER.pub[:6] + b'one'); s.advance(500)
ack1 = sha256(struct.pack('<I', t1) + b'\0one', NODE.pub)[:4]
s.mark('rx_path')
s.rx(pkt(1, 8, bytes([NODE.pub[0], PEER.pub[0]]) + enc_mac(SECRET, bytes([2, 0xAA, 0xBB, 3]) + ack1)), snr=8)
s.advance(1500)
t2 = BASE + 210
s.mark('send2');        s.cmd(b'\x02\x00\x00' + struct.pack('<I', t2) + PEER.pub[:6] + b'two'); s.advance(500)
txt = struct.pack('<I', BASE + 220) + b'\0direct hi'
s.mark('rx_direct');    s.rx(pkt(2, 2, bytes([NODE.pub[0], PEER.pub[0]]) + enc_mac(SECRET, txt))); s.advance(1000)

s.mark('export');       s.cmd(b'\x11' + PEER.pub)
s.mark('export_self');  s.cmd(b'\x11')
s.mark('import');       s.cmd(b'\x12' + advert(PEER2, b'Imported', BASE + 250))
s.mark('get_by_key');   s.cmd(b'\x1e' + PEER2.pub)
data = b'sign me please' * 20
s.mark('sign');         s.cmd(b'\x21'); s.cmd(b'\x22' + data[:100]); s.cmd(b'\x22' + data[100:]); s.cmd(b'\x23')

s.mark('chan_data');    s.cmd(b'\x3e\x01\xff\xff\xff\xa1\xb2\xc3'); s.advance(500)
gd = struct.pack('<HB', 0xFF01, 4) + b'\x01\x02\x03\x04'
s.mark('rx_chan_data'); s.rx(pkt(1, 6, bytes([sha256(TEST_KEY)[0]]) + enc_mac(channel_secret(TEST_KEY), gd)))
s.mark('sync_data');    s.cmd(b'\x0a'); s.cmd(b'\x0a')    # the first message is the direct text from above

s.mark('manual');       s.cmd(b'\x26\x01')
s.mark('rx_advert3');   s.rx(advert(PEER3, b'Stranger', BASE + 300))
s.mark('remove');       s.cmd(b'\x0f' + PEER2.pub)
s.mark('get_contacts'); s.cmd(b'\x04'); s.advance(500)

s.mark('repeat_on');    s.cmd(b'\x0b' + struct.pack('<II', 869495, 62500) + bytes([8, 5, 1]))
unknown_grp = pkt(1, 5, bytes([0x42]) + enc_mac(b'k' * 32, b'\0' * 20))
s.mark('rx_flood');     s.rx(unknown_grp); s.advance(8000)
direct_fwd = pkt(2, 2, bytes([0x77, 0x88]) + enc_mac(b'z' * 32, b'\0' * 20), path=bytes([NODE.pub[0], 0xCC]))
s.mark('rx_direct_fwd'); s.rx(direct_fwd); s.advance(1000)
s.mark('end')
s.run()
ok, fr, tx = s.check, s.frames, s.txs

f = fr('rx_path')
ok([x[0] for x in f][:2] == [0x81, 0x82] and f[0][1:33] == PEER.pub and f[1][1:5] == ack1,
   'PATH packet: PATH_UPDATED + SEND_CONFIRMED for the bundled ACK')
p = parse(tx('rx_path')[0])
ok(p['route'] == 2 and p['type'] == 8 and p['path'] == bytes([0xAA, 0xBB]), 'reciprocal PATH is sent direct along [AA BB]')
d = mac_dec(SECRET, p['payload'][2:])
ok(d[0] == 0 and d[1] == 0xFF, 'reciprocal PATH carries the inbound path and a dummy extra')
p = parse(tx('send2')[-1])
ok(p['route'] == 2 and p['type'] == 2 and p['path'] == bytes([0xAA, 0xBB]), 'next text goes direct with the learned path')
ok(mac_dec(SECRET, p['payload'][2:]).rstrip(b'\0') == struct.pack('<I', t2) + b'\0two', 'direct text decrypts')
acks = [parse(x) for x in tx('rx_direct') if parse(x)['type'] == 3]
ok(len(acks) == 1 and acks[0]['route'] == 2 and acks[0]['path'] == bytes([0xAA, 0xBB]) and len(acks[0]['payload']) == 6
   and acks[0]['payload'][:4] == sha256(txt[:5] + b'direct hi', PEER.pub)[:4], 'ACK for a direct message goes out direct')

f = fr('export')[0]; p = parse(f[1:]); pl = p['payload']
try:
    ed25519.Ed25519PublicKey.from_public_bytes(PEER.pub).verify(pl[36:100], pl[:36] + pl[100:]); verified = True
except Exception:
    verified = False
ok(f[0] == 11 and p['type'] == 4 and pl[:32] == PEER.pub and verified, 'EXPORT_CONTACT returns the stored advert with its original signature')
f = fr('export_self')[0]; ok(f[0] == 11 and parse(f[1:])['payload'][:32] == NODE.pub, 'EXPORT_CONTACT of this node')
f = fr('import'); ok(f[0] == bytes([0]) and f[1] == bytes([0x80]) + PEER2.pub, 'IMPORT_CONTACT: OK and contact added through the loopback')
f = fr('get_by_key')[0]; ok(f[0] == 3 and f[1:33] == PEER2.pub and f[100:108] == b'Imported', 'imported contact is retrievable')
f = fr('sign')
ok(f[0][0] == 19 and struct.unpack('<I', f[0][2:6])[0] == 8192 and f[1] == bytes([0]) and f[2] == bytes([0]) and f[3][0] == 20, 'sign flow frames')
try:
    ed25519.Ed25519PublicKey.from_public_bytes(NODE.pub).verify(f[3][1:65], data); verified = True
except Exception:
    verified = False
ok(verified, 'CMD_SIGN_* signature verifies')

p = parse(tx('chan_data')[0])
ok(p['type'] == 6 and p['route'] == 1 and mac_dec(channel_secret(TEST_KEY), p['payload'][1:])[:6] == struct.pack('<HB', 0xFFFF, 3) + b'\xa1\xb2\xc3',
   'channel datagram on the air')
ok(fr('chan_data') == [bytes([0])] and fr('rx_chan_data') == [bytes([0x83])], 'SEND_CHANNEL_DATA ok, received datagram: MSG_WAITING')
f = fr('sync_data')[1]
ok(f[0] == 0x1b and f[4] == 1 and f[6:8] == struct.pack('<H', 0xFF01) and f[8] == 4 and f[9:13] == b'\x01\x02\x03\x04', 'CHANNEL_DATA_RECV frame')

f = fr('rx_advert3'); ok(len(f) == 1 and f[0][0] == 0x8a and f[0][1:33] == PEER3.pub, 'manual-add mode: NEW_ADVERT push, contact not stored')
ok(fr('remove') == [bytes([0])], 'REMOVE_CONTACT ok')
f = fr('get_contacts'); ok(f[0][0] == 2 and struct.unpack('<I', f[0][1:5])[0] == 1 and f[-1][0] == 4, 'one contact left')

ok(fr('repeat_on') == [bytes([0])], 'repeat can be enabled on an allowed frequency')
t = tx('rx_flood'); p = parse(t[0]) if t else None
ok(p is not None and p['route'] == 1 and p['type'] == 5 and p['path'] == bytes([NODE.pub[0]]) and p['payload'] == parse(unknown_grp)['payload'],
   'flood packet repeated with our hash appended to the path')
t = tx('rx_direct_fwd'); p = parse(t[0]) if t else None
ok(p is not None and p['route'] == 2 and p['path'] == bytes([0xCC]) and p['payload'] == parse(direct_fwd)['payload'],
   'direct packet forwarded with our hop removed')
sys.exit(s.finish())
