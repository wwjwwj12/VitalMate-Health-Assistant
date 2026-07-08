import cv2
import numpy as np
import socket
import struct
import argparse

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--ip', default='192.168.0.232')
    parser.add_argument('--port', type=int, default=12346)
    args = parser.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2**24)
    sock.bind((args.ip, args.port))
    print(f"[UDP] 监听 {args.ip}:{args.port}, 等待图像...")

    # 接收缓冲区: {total_size: {total: N, packets: {seq: data}}}
    bufs = {}

    while True:
        data, addr = sock.recvfrom(65507)
        if len(data) < 8:
            continue

        total_size = struct.unpack('<I', data[0:4])[0]
        seq        = struct.unpack('<I', data[4:8])[0]
        payload    = data[8:]

        if total_size not in bufs:
            bufs[total_size] = {'total': total_size, 'packets': {}}

        bufs[total_size]['packets'][seq] = payload

        # 检查是否收完
        recvd = bufs[total_size]['packets']
        n_pkt = (total_size + 1400 - 1) // 1400
        if len(recvd) == n_pkt:
            # 按顺序拼接
            jpg = b''
            for i in sorted(recvd.keys()):
                jpg += recvd[i]
            jpg = jpg[:total_size]

            del bufs[total_size]

            # 解码显示
            img = cv2.imdecode(np.frombuffer(jpg, dtype=np.uint8), cv2.IMREAD_COLOR)
            if img is not None:
                cv2.imshow('Depth View', img)
                cv2.setWindowTitle('Depth View', f'Depth View ({len(jpg)} bytes)')
                key = cv2.waitKey(1) & 0xFF
                if key == 27 or cv2.getWindowProperty('Depth View', cv2.WND_PROP_VISIBLE) < 1:
                    break

        # 清理过期缓冲区 (超过一定大小)
        if len(bufs) > 10:
            oldest = min(bufs.keys())
            del bufs[oldest]

    sock.close()
    cv2.destroyAllWindows()

if __name__ == '__main__':
    main()