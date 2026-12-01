# fake_module.py
# Pretends to be a module so you can test the central Pico before any real
# module exists. Connect your laptop to the "bomb_net" Wi-Fi network, then run:
#     python fake_module.py 3
# The number is the module type. Run a second copy with a different number in
# another terminal to simulate two modules. Stop one with Ctrl+C and the other
# should see "modules connected" drop within about half a second.

import socket
import struct
import sys
import time

CENTRAL = ("192.168.4.1", 4210)
MSG_HELLO, MSG_STATUS, MSG_ACK = 1, 2, 3
FMT = "<BBBBI"   # same layout as packet_t: 4 bytes + one 32-bit number
MODULE_TYPE = int(sys.argv[1]) if len(sys.argv) > 1 else 3

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.settimeout(0.3)

def send(msg_type, seq, state=0):
    """Send one packet and return (slot, modules connected) from the ACK, or None."""
    pkt = struct.pack(FMT, msg_type, MODULE_TYPE, seq & 0xFF, state, 0)
    sock.sendto(pkt, CENTRAL)
    try:
        data, _ = sock.recvfrom(64)
        msg, _, ack_seq, slot, count = struct.unpack(FMT, data[:8])
        if msg == MSG_ACK:
            return slot, count
    except socket.timeout:
        pass
    return None

print(f"Fake module type {MODULE_TYPE} starting (Ctrl+C to stop)")
send(MSG_HELLO, 0)

seq = 1
while True:
    reply = send(MSG_STATUS, seq, state=1)
    if seq % 10 == 0:   # print once a second
        if reply:
            print(f"slot {reply[0]}, modules connected: {reply[1]}")
        else:
            print("no ACK")
    seq += 1
    time.sleep(0.1)