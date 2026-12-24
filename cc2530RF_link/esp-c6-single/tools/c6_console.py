#!/usr/bin/env python3
# -*- coding: utf-8 -*-
r"""
c6_console.py —— esp-c6-single 串口控制台（USB Serial/JTAG，115200 8N1）

用法:
    python tools\c6_console.py [COM口]

连接后可直接输入命令（回车发送）：
    p / push    再推一次演示图
    s / status  状态
    r / reboot  重启 C6
    h / help    帮助
    q           退出
"""
import sys

try:
    import serial
except ImportError:
    sys.exit("需要 pyserial: pip install pyserial")

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM24"


def main():
    ser = serial.Serial(PORT, 115200, timeout=0.2)
    print(f"已连接 {PORT}，输入 h 查看帮助，q 退出\n")
    try:
        while True:
            data = ser.read(4096)
            if data:
                print(data.decode("utf-8", "replace"), end="")
            cmd = sys.stdin.readline()
            if not cmd:
                continue
            cmd = cmd.strip()
            if cmd == "q":
                break
            ser.write((cmd + "\n").encode())
    except KeyboardInterrupt:
        pass
    finally:
        ser.close()
        print("\n已断开")


if __name__ == "__main__":
    main()