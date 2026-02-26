# 文件名: send_image_nv12_counted.py

import argparse
import socket
import struct
import time
import os
import cv2
import numpy as np
from typing import Tuple

# --- 协议与接收端保持一致 ---
PIXFMT_JPEG = 0
PIXFMT_NV12 = 1
HDR_FMT = "!QHHHHB"
HDR_SIZE = struct.calcsize(HDR_FMT)

# --- 核心函数 (无改动) ---
def make_header(frame_id: int, total_chunks: int, chunk_id: int, w: int, h: int, pixfmt: int) -> bytes:
    return struct.pack(HDR_FMT, frame_id, total_chunks, chunk_id, w, h, pixfmt)

def ensure_even_size(frame_bgr: np.ndarray) -> np.ndarray:
    h, w = frame_bgr.shape[:2]
    if (w & 1) or (h & 1):
        frame_bgr = frame_bgr[:h & ~1, :w & ~1, :]
    return frame_bgr

def bgr_to_nv12(frame_bgr: np.ndarray) -> Tuple[bytes, int, int]:
    frame_bgr = ensure_even_size(frame_bgr)
    h, w = frame_bgr.shape[:2]
    yuv444 = cv2.cvtColor(frame_bgr, cv2.COLOR_BGR2YUV)
    Y, U, V = cv2.split(yuv444)
    U_ds = cv2.resize(U, (w // 2, h // 2), interpolation=cv2.INTER_LINEAR)
    V_ds = cv2.resize(V, (w // 2, h // 2), interpolation=cv2.INTER_LINEAR)
    UV = np.empty((h // 2, w), dtype=np.uint8)
    UV[:, 0::2] = U_ds
    UV[:, 1::2] = V_ds
    nv12_bytes = Y.tobytes() + UV.tobytes()
    return nv12_bytes, w, h

# --- 主逻辑 ---
def main():
    parser = argparse.ArgumentParser(description="Send a single image as NV12 over UDP with packet counting.")
    parser.add_argument("image_path", help="Path to the image file to send.")
    parser.add_argument("--ip", default="127.0.0.1", help="Receiver IP")
    parser.add_argument("--port", type=int, default=5000, help="Receiver UDP port")
    parser.add_argument("--payload", type=int, default=1024, help="Max UDP packet bytes")
    args = parser.parse_args()

    if not os.path.exists(args.image_path):
        raise FileNotFoundError(f"Image not found at: {args.image_path}")

    frame = cv2.imread(args.image_path)
    if frame is None:
        raise IOError(f"Failed to read image file: {args.image_path}")
    print(f"Loaded image '{args.image_path}'")

    print("Encoding image to NV12...")
    image_data, w, h = bgr_to_nv12(frame)
    
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    addr = (args.ip, args.port)

    total_size = len(image_data)
    chunk_payload = args.payload - HDR_SIZE
    total_chunks = (total_size + chunk_payload - 1) // chunk_payload
    frame_id = int(time.time())

    print(f"Sending NV12 image as frame_id={frame_id} in {total_chunks} chunks to {addr}...")

    # --- 新增代码: 初始化计数器 ---
    sent_packets_count = 0

    offset = 0
    for chunk_id in range(total_chunks):
        end = min(offset + chunk_payload, total_size)
        data_part = image_data[offset:end]
        offset = end

        header = make_header(frame_id, total_chunks, chunk_id, w, h, PIXFMT_NV12)
        packet = header + data_part
        sock.sendto(packet, addr)
        
        # --- 新增代码: 计数器加一 ---
        sent_packets_count += 1
        
        time.sleep(0.002)

    # --- 新增代码: 打印最终统计 ---
    print("-" * 30)
    print("Sending complete.")
    print(f"Total packets SHOULD be sent: {total_chunks}")
    print(f"Total packets ACTUALLY sent: {sent_packets_count}")
    print("-" * 30)

    sock.close()

if __name__ == "__main__":
    main()