#!/usr/bin/env python3
"""PocketlumeOS USB DEVTOOLS Capture Tool (Screen + Simultaneous Speaker & USB Audio).

Requires firmware built with `[env:devtools]` (`-DDEVTOOLS`).
Audio plays through the CYD speaker AND streams over USB at the same time.

Examples:
  # Instant screenshot:
  /root/.platformio/penv/bin/python scripts/usb_capture.py shot --out screen.png

  # Record live CYD audio (Music/FLAC/Drums/chimes) to WAV (mono or --stereo):
  /root/.platformio/penv/bin/python scripts/usb_capture.py audio --out music.wav --seconds 20 --stereo

  # Record synced live screen video + live CYD audio into an MP4:
  /root/.platformio/penv/bin/python scripts/usb_capture.py video --out demo.mp4 --seconds 20
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import wave
import zlib
import serial


def write_png(path, w, h, rgb24):
    raw = bytearray()
    stride = w * 3
    for y in range(h):
        raw.append(0)
        raw.extend(rgb24[y * stride : (y + 1) * stride])

    def chunk(tag, data):
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    idat = zlib.compress(bytes(raw), 1)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", ihdr))
        f.write(chunk(b"IDAT", idat))
        f.write(chunk(b"IEND", b""))


def decode_rsh1_to_rgb24(w, h, swap, payload):
    total_px = w * h
    out = bytearray(total_px * 3)
    oi = 0
    pi = 0
    n = len(payload)

    def px_to_rgb(b0, b1):
        v = (b0 << 8) | b1 if swap else (b1 << 8) | b0
        return ((v >> 11) & 0x1F) * 255 // 31, ((v >> 5) & 0x3F) * 255 // 63, (v & 0x1F) * 255 // 31

    px_done = 0
    while pi < n and px_done < total_px:
        flag = payload[pi]
        pi += 1
        if flag & 0x80:
            cnt = (flag & 0x7F) + 1
            if pi + 2 > n:
                break
            r, g, b = px_to_rgb(payload[pi], payload[pi + 1])
            pi += 2
            end_px = min(total_px, px_done + cnt)
            run = bytes((r, g, b)) * (end_px - px_done)
            out[oi : oi + len(run)] = run
            oi += len(run)
            px_done = end_px
        else:
            cnt = flag + 1
            for _ in range(cnt):
                if pi + 2 > n or px_done >= total_px:
                    break
                r, g, b = px_to_rgb(payload[pi], payload[pi + 1])
                pi += 2
                out[oi] = r
                out[oi + 1] = g
                out[oi + 2] = b
                oi += 3
                px_done += 1
    return bytes(out)


def resample_pcm16(pcm_bytes, src_rate, dst_rate, channels):
    """Simple linear resampler for int16le PCM when device sample rate changes mid-capture."""
    if not pcm_bytes or src_rate <= 0 or src_rate == dst_rate:
        return pcm_bytes
    n_samples = len(pcm_bytes) // 2
    n_frames = n_samples // channels
    if n_frames < 2:
        return pcm_bytes
    samples = struct.unpack(f"<{n_samples}h", pcm_bytes)
    out_frames = max(1, int(round(n_frames * dst_rate / src_rate)))
    ratio = (n_frames - 1) / max(1, out_frames - 1)
    out = []
    for i in range(out_frames):
        pos = i * ratio
        idx = int(pos)
        frac = pos - idx
        nxt = min(n_frames - 1, idx + 1)
        for ch in range(channels):
            a = samples[idx * channels + ch]
            b = samples[nxt * channels + ch]
            out.append(int(a + (b - a) * frac))
    return struct.pack(f"<{len(out)}h", *out)


class DevtoolsLink:
    def __init__(self, port="/dev/ttyACM0"):
        self.ser = serial.Serial(port, 115200, timeout=0.05)
        self.ser.dtr = False
        self.ser.rts = False
        time.sleep(0.1)
        self.ser.reset_input_buffer()

    def close(self):
        self.ser.close()

    def send(self, cmd):
        self.ser.write((cmd + "\n").encode("ascii"))
        self.ser.flush()

    def _read_framed(self, magic, timeout=2.5):
        buf = bytearray()
        deadline = time.time() + timeout
        magic_pos = -1
        while time.time() < deadline:
            chunk = self.ser.read(8192)
            if chunk:
                buf.extend(chunk)
                if magic_pos < 0:
                    magic_pos = buf.find(magic)
                    if magic_pos > 0:
                        del buf[:magic_pos]
                        magic_pos = 0
                if magic_pos == 0 and len(buf) >= 14:
                    sz = struct.unpack("<I", buf[10:14])[0]
                    need = 14 + sz
                    if len(buf) >= need:
                        return bytes(buf[4:14]), bytes(buf[14:need])
        raise TimeoutError(f"{magic.decode()} timed out (got {len(buf)} bytes)")

    def grab_frame(self, timeout=2.5):
        self.ser.reset_input_buffer()
        self.send("RSHOT")
        hdr, payload = self._read_framed(b"RSH1", timeout=timeout)
        w, h, swap, _pad, _sz = struct.unpack("<HHBBI", hdr)
        return w, h, decode_rsh1_to_rgb24(w, h, swap, payload)

    def audio_start(self, channels=1):
        self.ser.reset_input_buffer()
        self.send(f"AUDON {2 if channels == 2 else 1}")
        time.sleep(0.1)
        self.ser.reset_input_buffer()

    def audio_stop(self):
        self.send("AUDOFF")
        time.sleep(0.05)

    def audio_pull(self, timeout=1.5):
        self.ser.reset_input_buffer()
        self.send("AUDPULL")
        hdr, payload = self._read_framed(b"AUD1", timeout=timeout)
        rate, ch, bits, _sz = struct.unpack("<IBBI", hdr)
        return rate, ch, bits, payload


def cmd_shot(args):
    c = DevtoolsLink(args.port)
    try:
        w, h, rgb = c.grab_frame()
        write_png(args.out, w, h, rgb)
        print(f"Saved {w}x{h} screenshot -> {args.out}")
    finally:
        c.close()


def cmd_audio(args):
    channels = 2 if args.stereo else 1
    out_rate = 44100
    c = DevtoolsLink(args.port)
    pcm = bytearray()
    total_frames = 0
    try:
        c.audio_start(channels)
        t0 = time.monotonic()
        end = t0 + args.seconds
        print(f"Recording live USB + speaker audio ({channels}ch -> {out_rate} Hz WAV) for {args.seconds}s...")
        while time.monotonic() < end:
            now = time.monotonic()
            rate, ch, _bits, chunk = c.audio_pull()
            if chunk:
                res = resample_pcm16(chunk, rate, out_rate, ch)
                pcm.extend(res)
                total_frames += len(res) // (2 * channels)
            else:
                # Pad wall-clock silence when CYD audio output is idle
                target_frames = int((now - t0) * out_rate)
                if target_frames > total_frames:
                    pad = target_frames - total_frames
                    pcm.extend(b"\x00" * (pad * 2 * channels))
                    total_frames += pad
                time.sleep(0.04)
        # Final drain
        rate, ch, _bits, chunk = c.audio_pull()
        if chunk:
            pcm.extend(resample_pcm16(chunk, rate, out_rate, ch))
    finally:
        c.audio_stop()
        c.close()

    with wave.open(args.out, "wb") as wf:
        wf.setnchannels(channels)
        wf.setsampwidth(2)
        wf.setframerate(out_rate)
        wf.writeframes(bytes(pcm))
    dur = len(pcm) / (out_rate * 2 * channels)
    print(f"Saved {dur:.2f}s WAV ({len(pcm)//1024} KB) -> {args.out}")


def cmd_video(args):
    channels = 2 if args.stereo else 1
    out_rate = 44100
    tmp = tempfile.mkdtemp(prefix="pl_av_")
    c = DevtoolsLink(args.port)
    frames = []
    pcm = bytearray()
    aud_frames = 0
    try:
        c.audio_start(channels)
        t0 = time.monotonic()
        end = t0 + args.seconds
        print(f"Recording live screen + USB audio ({args.seconds}s)...")
        while time.monotonic() < end:
            try:
                w, h, rgb = c.grab_frame(timeout=2.0)
                ts = time.monotonic() - t0
                p = os.path.join(tmp, f"f_{len(frames):04d}.png")
                write_png(p, w, h, rgb)
                frames.append((ts, p))
            except TimeoutError:
                pass
            try:
                rate, ch, _bits, chunk = c.audio_pull(timeout=1.5)
                now = time.monotonic() - t0
                if chunk:
                    res = resample_pcm16(chunk, rate, out_rate, ch)
                    # Keep audio loosely synced to wall-clock start if preceding silence occurred
                    chunk_frames = len(res) // (2 * channels)
                    target = int(now * out_rate) - chunk_frames
                    if target > aud_frames + out_rate // 10:
                        pad = target - aud_frames
                        pcm.extend(b"\x00" * (pad * 2 * channels))
                        aud_frames += pad
                    pcm.extend(res)
                    aud_frames += chunk_frames
                else:
                    target = int(now * out_rate)
                    if target > aud_frames:
                        pad = target - aud_frames
                        pcm.extend(b"\x00" * (pad * 2 * channels))
                        aud_frames += pad
            except TimeoutError:
                pass
    finally:
        c.audio_stop()
        c.close()

    if not frames:
        shutil.rmtree(tmp, ignore_errors=True)
        print("No video frames captured!", file=sys.stderr)
        sys.exit(1)

    wav_path = os.path.join(tmp, "audio.wav")
    with wave.open(wav_path, "wb") as wf:
        wf.setnchannels(channels)
        wf.setsampwidth(2)
        wf.setframerate(out_rate)
        wf.writeframes(bytes(pcm))

    concat_path = os.path.join(tmp, "concat.txt")
    with open(concat_path, "w") as f:
        for i, (ts, p) in enumerate(frames):
            dur = max(0.04, min(0.8, frames[i + 1][0] - ts)) if i + 1 < len(frames) else 0.4
            f.write(f"file '{p}'\nduration {dur:.4f}\n")
        f.write(f"file '{frames[-1][1]}'\n")

    subprocess.run(
        [
            "ffmpeg", "-y", "-loglevel", "error",
            "-f", "concat", "-safe", "0", "-i", concat_path,
            "-i", wav_path,
            "-vf", "scale=640:960:flags=neighbor,fps=30,format=yuv420p",
            "-c:v", "libx264", "-profile:v", "high", "-crf", "18", "-movflags", "+faststart",
            "-c:a", "aac", "-b:a", "192k", "-shortest",
            args.out,
        ],
        check=True,
    )
    shutil.rmtree(tmp, ignore_errors=True)
    print(f"Saved synced video+audio ({len(frames)} frames) -> {args.out}")


def main():
    ap = argparse.ArgumentParser(description="PocketlumeOS USB DEVTOOLS screen & audio capture")
    ap.add_argument("--port", default="/dev/ttyACM0", help="Serial port (default: /dev/ttyACM0)")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_shot = sub.add_parser("shot", help="Capture a single PNG screenshot")
    p_shot.add_argument("--out", default="screen.png")

    p_aud = sub.add_parser("audio", help="Capture simultaneous speaker + USB audio to WAV")
    p_aud.add_argument("--out", default="capture.wav")
    p_aud.add_argument("--seconds", type=float, default=15.0)
    p_aud.add_argument("--stereo", action="store_true", help="Capture stereo 16-bit PCM instead of mono")

    p_vid = sub.add_parser("video", help="Capture synced screen video + live USB audio to MP4")
    p_vid.add_argument("--out", default="capture.mp4")
    p_vid.add_argument("--seconds", type=float, default=15.0)
    p_vid.add_argument("--stereo", action="store_true")

    args = ap.parse_args()
    if args.cmd == "shot":
        cmd_shot(args)
    elif args.cmd == "audio":
        cmd_audio(args)
    elif args.cmd == "video":
        cmd_video(args)


if __name__ == "__main__":
    main()
