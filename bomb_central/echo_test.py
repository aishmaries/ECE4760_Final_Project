# This is a scripting that sends message to the central pico through Wi-Fi
# This script is used to check if the central pico is echoing messages

import socket

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.settimeout(1.0)

while True:
    msg = input("Type a message: ")
    sock.sendto(msg.encode(), ("192.168.4.1", 4210))
    try:
        data, addr = sock.recvfrom(64)
        print("Echo from Pico:", data.decode())
    except socket.timeout:
        print("No reply")