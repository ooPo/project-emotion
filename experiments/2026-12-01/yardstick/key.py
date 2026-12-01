#!/usr/bin/env python3
"""key.py <keysym name> [hold seconds]: presses a key on the virtual display, pointer over the game."""
import ctypes, sys, time
x = ctypes.CDLL('libX11.so.6'); t = ctypes.CDLL('libXtst.so.6')
x.XOpenDisplay.restype = ctypes.c_void_p
d = ctypes.c_void_p(x.XOpenDisplay(b':99'))
x.XStringToKeysym.restype = ctypes.c_ulong
t.XTestFakeMotionEvent(d, 0, 500, 330, 0)
for name in sys.argv[1].split(','):
    code = x.XKeysymToKeycode(d, ctypes.c_ulong(x.XStringToKeysym(name.encode())))
    t.XTestFakeKeyEvent(d, code, 1, 0); x.XFlush(d)
    time.sleep(float(sys.argv[2]) if len(sys.argv) > 2 else 0.15)
    t.XTestFakeKeyEvent(d, code, 0, 0); x.XFlush(d)
    time.sleep(0.3)
