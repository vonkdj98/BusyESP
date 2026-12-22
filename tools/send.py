"""Send one command line to the BusyESP light over USB serial and print what it says back.
Usage: python send.py COM3 PING [seconds]"""
import sys, time
import serial

port, cmd = sys.argv[1], sys.argv[2]
wait = float(sys.argv[3]) if len(sys.argv) > 3 else 2.0

s = serial.Serial()
s.port = port; s.baudrate = 115200; s.timeout = 0.2
s.dtr = False; s.rts = False   # don't reset the board on open
s.open()
time.sleep(0.5)
s.reset_input_buffer()
s.write((cmd + "\n").encode()); s.flush()
got = False
end = time.time() + wait
while time.time() < end:
    line = s.readline().decode(errors="replace").strip()
    if line:
        print("board:", line); got = True
if not got:
    print("board: (no answer)")
s.close()
