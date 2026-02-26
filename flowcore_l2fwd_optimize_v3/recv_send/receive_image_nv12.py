# 文件名: receive_image_nv12_counted.py

import argparse
import socket
import struct
import time
from typing import Dict
import cv2
import numpy as np

# --- 协议与发送端保持一致 ---
HDR_FMT = "!QHHHHB"
HDR_SIZE = struct.calcsize(HDR_FMT)
PIXFMT_NV12 = 1

class FrameBuffer:
    """缓存单帧的所有分片"""
    def __init__(self, total_chunks: int):
        self.total_chunks = total_chunks
        self.parts: Dict[int, bytes] = {}
        self.created = time.time()
        # --- 新增代码: 接收计数器 ---
        self.received_chunks = 0

    def add_part(self, chunk_id: int, data: bytes):
        # 只有当这个分片是新的、未收到过的，才增加计数器
        if chunk_id not in self.parts:
            self.received_chunks += 1
        self.parts[chunk_id] = data

    def complete(self) -> bool:
        return len(self.parts) == self.total_chunks

    def assemble(self) -> bytes:
        return b"".join(self.parts[i] for i in range(self.total_chunks))

# --- 核心函数 (无改动) ---
def nv12_to_bgr(buf: bytes, w: int, h: int) -> np.ndarray:
    y_size = w * h
    Y = np.frombuffer(buf[:y_size], dtype=np.uint8).reshape(h, w)
    UV = np.frombuffer(buf[y_size:], dtype=np.uint8).reshape(h // 2, w)
    U = UV[:, 0::2]
    V = UV[:, 1::2]
    U_up = cv2.resize(U, (w, h), interpolation=cv2.INTER_LINEAR)
    V_up = cv2.resize(V, (w, h), interpolation=cv2.INTER_LINEAR)
    yuv444 = cv2.merge([Y, U_up, V_up])
    bgr = cv2.cvtColor(yuv444, cv2.COLOR_YUV2BGR)
    return bgr

# --- 主逻辑 ---
def main():
    parser = argparse.ArgumentParser(description="Receive an NV12 image over UDP with packet counting.")
    parser.add_argument("--port", type=int, default=5000, help="Listen UDP port")
    parser.add_argument("--bufsize", type=int, default=65536, help="Socket recv buffer")
    parser.add_argument("--timeout", type=float, default=2.0, help="Frame assembly timeout (s)")
    parser.add_argument("--output", default="received_from_nv12.png", help="Path to save the received image.")
    args = parser.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("0.0.0.0", args.port))
    sock.settimeout(0.5)

    frames: Dict[int, FrameBuffer] = {}
    print(f"Listening on 0.0.0.0:{args.port} ... Waiting for NV12 image.")
    print("Press Ctrl+C to stop.")

    try:
        while True:
            try:
                packet, _ = sock.recvfrom(args.bufsize)
            except socket.timeout:
                # 清理过期帧
                now = time.time()
                stale_ids = [fid for fid, fb in frames.items() if now - fb.created > args.timeout]
                for fid in stale_ids:
                    fb = frames[fid]
                    # --- 修改代码: 打印详细的丢包统计 ---
                    print(f"\n[TIMEOUT] Frame {fid} discarded. "
                          f"Received {fb.received_chunks}/{fb.total_chunks} chunks.")
                    del frames[fid]
                continue

            if len(packet) < HDR_SIZE:
                continue

            frame_id, total_chunks, chunk_id, w, h, pixfmt = struct.unpack(HDR_FMT, packet[:HDR_SIZE])
            payload = packet[HDR_SIZE:]
            
            if pixfmt != PIXFMT_NV12:
                continue

            if frame_id not in frames:
                frames[frame_id] = FrameBuffer(total_chunks)
            
            fb = frames[frame_id]
            fb.add_part(chunk_id, payload)
            
            # --- 新增代码: 实时接收进度显示 ---
            # 使用 \r 让光标回到行首，实现单行刷新
            print(f"\r-> Receiving Frame {frame_id}: {fb.received_chunks}/{fb.total_chunks} chunks...", end="")

            if fb.complete():
                # 用换行符结束上面的进度条打印
                print() 
                print("-" * 30)
                print(f"Frame {frame_id} received completely.")
                print(f"Total packets received: {fb.received_chunks}/{fb.total_chunks}")
                print("-" * 30)

                raw_data = fb.assemble()
                del frames[frame_id]

                try:
                    image = nv12_to_bgr(raw_data, w, h)
                    cv2.imwrite(args.output, image)
                    print(f"Image successfully decoded and saved to '{args.output}'")
                    cv2.imshow(f"Received NV12 Image (ID: {frame_id})", image)
                    print("Press any key on the image window to continue...")
                    cv2.waitKey(0)
                    cv2.destroyAllWindows()
                except Exception as e:
                    print(f"Error decoding NV12 frame_id={frame_id}: {e}")

                print("\nListening again...")

    except KeyboardInterrupt:
        print("\nStopped by user.")
    finally:
        sock.close()
        cv2.destroyAllWindows()

if __name__ == "__main__":
    main()