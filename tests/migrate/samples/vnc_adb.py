from sikuli import *

vnc = VNCScreen("192.0.2.1:1")
adb = ADBScreen("emulator-5554")
vnc.stop()
