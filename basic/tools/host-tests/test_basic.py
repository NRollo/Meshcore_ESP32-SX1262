"""App commands, adverts, group channels, direct texts and ACKs against independent MeshCore crypto."""
import struct, sys
from cryptography.hazmat.primitives.asymmetric import ed25519
from mcsim import *

NODE, PEER = Node(1), Node(101)
SECRET = ecdh(NODE, PEER.pub)
assert SECRET == ecdh(PEER, NODE.pub)

s = Session(NODE)
s.mark('app_start');    s.cmd(b'\x01' + b'\0' * 7 + b'pytest')
s.mark('device_query'); s.cmd(b'\x16\x03')
s.mark('sync_empty');   s.cmd(b'\x0a')
s.mark('get_channel0'); s.cmd(b'\x1f\x00')
s.mark('set_channel1'); s.cmd(b'\x20\x01' + b'#test'.ljust(32, b'\0') + TEST_KEY)
s.mark('get_channel1'); s.cmd(b'\x1f\x01')
s.mark('set_time');     s.cmd(b'\x06' + struct.pack('<I', BASE + 100))
s.mark('self_advert');  s.cmd(b'\x07\x01'); s.advance(1000)
s.mark('chan_send');    s.cmd(b'\x03\x00\x01' + struct.pack('<I', BASE + 101) + b'Hello group'); s.advance(1000)

s.mark('rx_advert');    s.rx(advert(PEER, b'PyPeer', BASE + 150))
gt = struct.pack('<I', BASE + 160) + b'\0PyPeer: hi there'
s.mark('rx_group');     s.rx(pkt(1, 5, bytes([sha256(PUBLIC_KEY)[0]]) + enc_mac(channel_secret(PUBLIC_KEY), gt)))
s.mark('sync_group');   s.cmd(b'\x0a')
txt = struct.pack('<I', BASE + 170) + b'\0Hello node'
s.mark('rx_text');      s.rx(pkt(1, 2, bytes([NODE.pub[0], PEER.pub[0]]) + enc_mac(SECRET, txt)), snr=-12); s.advance(1000)
s.mark('sync_text');    s.cmd(b'\x0a')
s.mark('get_contacts'); s.cmd(b'\x04'); s.advance(500)
reply_ts = BASE + 180
s.mark('send_text');    s.cmd(b'\x02\x00\x00' + struct.pack('<I', reply_ts) + PEER.pub[:6] + b'Reply!'); s.advance(1000)
expected_ack = sha256(struct.pack('<I', reply_ts) + b'\0Reply!', NODE.pub)[:4]
s.mark('rx_ack');       s.rx(pkt(1, 3, expected_ack))
s.mark('radio_params'); s.cmd(b'\x0b' + struct.pack('<II', 915000, 250000) + bytes([10, 5]))
s.mark('stats');        s.cmd(b'\x38\x02')
s.mark('battery');      s.cmd(b'\x14')
s.mark('end')
s.run()
ok, fr, tx = s.check, s.frames, s.txs

f = fr('app_start')[0]
ok(f[0] == 5 and f[4:36] == NODE.pub, 'SELF_INFO carries our public key')
freq, bw = struct.unpack('<II', f[48:56])
ok((freq, bw, f[56], f[57]) == (869618, 62500, 8, 5), 'SELF_INFO radio params')
ok(f[58:].decode() == NODE.pub[:4].hex().upper(), 'default node name is the first 4 key bytes')
f = fr('device_query')[0]
ok(f[0] == 13 and f[1] == 14 and f[2] == 50 and f[3] == 8 and len(f) == 82, 'DEVICE_INFO')
ok(fr('sync_empty') == [bytes([10])], 'SYNC_NEXT_MESSAGE with nothing queued -> NO_MORE_MESSAGES')
f = fr('get_channel0')[0]
ok(f[0] == 18 and f[1] == 0 and f[2:8] == b'Public' and f[34:50] == PUBLIC_KEY, 'built-in Public channel')
ok(fr('set_channel1') == [bytes([0])], 'SET_CHANNEL ok')
f = fr('get_channel1')[0]
ok(f[2:7] == b'#test' and f[34:50] == TEST_KEY, 'channel 1 read back')
ok(fr('set_time') == [bytes([0])], 'SET_DEVICE_TIME ok')

t = tx('self_advert'); ok(len(t) == 1, 'one advert transmitted')
p = parse(t[0]); pl = p['payload']
ok(p['route'] == 1 and p['type'] == 4 and p['path_len'] == 0, 'advert header: flood/ADVERT/no path')
pub, ts, sg, ad = pl[:32], pl[32:36], pl[36:100], pl[100:]
try:
    ed25519.Ed25519PublicKey.from_public_bytes(pub).verify(sg, pub + ts + ad); verified = True
except Exception:
    verified = False
ok(pub == NODE.pub and verified, 'advert signature verifies with a standard Ed25519 implementation')
ok(ad[0] == 0x81 and ad[1:].decode() == NODE.pub[:4].hex().upper(), 'advert appdata: chat + name')
ok(struct.unpack('<I', ts)[0] >= BASE + 100, 'advert timestamp follows the clock set by the app')

t = tx('chan_send'); ok(len(t) == 1, 'one group message transmitted')
p = parse(t[0]); pl = p['payload']
ok(p['route'] == 1 and p['type'] == 5 and pl[0] == sha256(TEST_KEY)[0], 'group message header and channel hash')
plain = mac_dec(channel_secret(TEST_KEY), pl[1:]).rstrip(b'\0')
ok(plain[5:].decode() == NODE.pub[:4].hex().upper() + ': Hello group' and struct.unpack('<I', plain[:4])[0] == BASE + 101,
   'group message decrypts (MAC ok)')
ok(fr('chan_send') == [bytes([0])], 'CMD_SEND_CHANNEL_TXT_MSG ok')

ok(fr('rx_advert') == [bytes([0x80]) + PEER.pub], 'advert from peer: contact auto-added, PUSH_CODE_ADVERT')
ok(fr('rx_group') == [bytes([0x83])], 'group text: MSG_WAITING')
f = fr('sync_group')[0]
ok(f[0] == 0x11 and f[4] == 0 and f[6] == 0 and f[7:11] == struct.pack('<I', BASE + 160) and f[11:] == b'PyPeer: hi there',
   'channel message V3 frame')
ok(fr('rx_text')[:1] == [bytes([0x83])], 'direct text: MSG_WAITING')
t = tx('rx_text') + tx('sync_text'); ok(len(t) == 1, 'bundled ACK transmitted')
p = parse(t[0]); pl = p['payload']
ok(p['route'] == 1 and p['type'] == 8 and pl[0] == PEER.pub[0] and pl[1] == NODE.pub[0], 'ACK goes out as a flooded PATH packet')
data = mac_dec(SECRET, pl[2:])
ok(data[0] == 0 and data[1] == 3, 'PATH body: empty path, extra type ACK')
ok(data[2:6] == sha256(txt[:5] + b'Hello node', PEER.pub)[:4], 'ACK = SHA256(timestamp|flags|text|sender key)')
f = fr('sync_text')[0]
ok(f[0] == 0x10 and f[1] == (-12 & 0xFF) and f[4:10] == PEER.pub[:6] and f[12:16] == struct.pack('<I', BASE + 170) and f[16:] == b'Hello node',
   'contact message V3 frame (with SNR*4)')
f = fr('get_contacts')
ok(f[0][0] == 2 and struct.unpack('<I', f[0][1:5])[0] == 1 and f[1][0] == 3 and f[1][1:33] == PEER.pub and f[1][33] == 1
   and f[1][100:106] == b'PyPeer' and f[2][0] == 4, 'contact list: start / contact / end')

f, t = fr('send_text'), tx('send_text')
ok(f[0][0] == 6 and f[0][1] == 1 and f[0][2:6] == expected_ack, 'SENT frame: flood, expected ACK matches')
p = parse(t[0]); pl = p['payload']
ok(len(t) == 1 and p['route'] == 1 and p['type'] == 2 and pl[0] == PEER.pub[0] and pl[1] == NODE.pub[0], 'TXT_MSG header and hashes')
ok(mac_dec(SECRET, pl[2:]).rstrip(b'\0') == struct.pack('<I', reply_ts) + b'\0Reply!', 'TXT_MSG decrypts to timestamp|flags|text')
f = fr('rx_ack'); ok(len(f) == 1 and f[0][0] == 0x82 and f[0][1:5] == expected_ack, 'ACK received: PUSH_CODE_SEND_CONFIRMED')
ok(any('NOTE radio 915000 250000 10 5' in l for l in s.raw.splitlines()) and fr('radio_params') == [bytes([0])], 'SET_RADIO_PARAMS applied')
f = fr('stats')[0]; ok(f[0] == 24 and f[1] == 2 and len(f) == 30, 'packet stats frame')
f = fr('battery')[0]; ok(f[0] == 12 and len(f) == 11, 'battery/storage frame')
sys.exit(s.finish())
