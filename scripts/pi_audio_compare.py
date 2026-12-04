#!/usr/bin/env python3
"""Compares what the Pi played (HDMI grabber recording) with a reference render of the same song on the
Mac (T10). Both are decoded with ffmpeg to mono 8 kHz, aligned by cross-correlating their loudness
envelopes, then checked window by window:

  - tempo / clock: the lag of each 4 s window against the reference; its slope over time is the
    speed error in ppm (a wrong sample rate would show as thousands of ppm: 44100 vs 48000 = 8.8 %);
  - dropouts / clicks: 10 ms frames where the reference is loud and the recording is near silent, and
    sample-to-sample jumps far above what the reference ever has (at 8 kHz, clicks are still sharp);
  - similarity: the correlation of the 50 ms loudness envelopes (1.0 = the same music, same dynamics).

  scripts/pi_audio_compare.py ref.wav grab.wav [--start-ref S] [--seconds N] [--json out.json]
Needs numpy and ffmpeg.
"""
import argparse
import json
import subprocess
import sys

import numpy as np

RATE = 8000


def load(path, by_timestamps=False):
    # by_timestamps: place the audio by its timestamps and fill holes with exact zeros. The cheap HDMI
    # grabber (through scripts/grabber_stream.sh) delivers its sound in pieces (~130 ms of sound, ~240 ms
    # missing); this keeps the time line right, and the holes are masked out below.
    af = ["-af", "aresample=async=1000:first_pts=0"] if by_timestamps else []
    raw = subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", path] + af +
                         ["-ac", "1", "-ar", str(RATE), "-f", "f32le", "-"], capture_output=True, check=True).stdout
    return np.frombuffer(raw, dtype=np.float32).astype(np.float64)


def envelope(x, hop):
    n = len(x) // hop
    return np.sqrt(np.mean(x[: n * hop].reshape(n, hop) ** 2, axis=1) + 1e-12)


def first_sound(x, level=0.03):
    env = envelope(x, RATE // 100)
    idx = np.nonzero(env > level)[0]
    return idx[0] * (RATE // 100) / RATE if len(idx) else 0.0


def xcorr_lag(a, b, max_lag):
    """Lag (samples) of b relative to a that maximises their correlation, |lag| <= max_lag."""
    a = a - a.mean()
    b = b - b.mean()
    n = 1 << int(np.ceil(np.log2(len(a) + len(b))))
    c = np.fft.irfft(np.fft.rfft(b, n) * np.conj(np.fft.rfft(a, n)), n)
    c = np.concatenate([c[-max_lag:], c[: max_lag + 1]])
    i = int(np.argmax(c))
    return i - max_lag, c[i] / (np.linalg.norm(a) * np.linalg.norm(b) + 1e-12)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("ref")
    ap.add_argument("grab")
    ap.add_argument("--start-ref", type=float, default=None, help="music start in the reference (s); default: first sound")
    ap.add_argument("--seconds", type=float, default=40.0, help="length compared")
    ap.add_argument("--json")
    a = ap.parse_args()

    ref = load(a.ref)
    grab = load(a.grab, by_timestamps=True)
    # Same loudness scale (HDMI path / grabber gain differ)
    ref /= np.max(np.abs(ref)) + 1e-12
    grab /= np.max(np.abs(grab)) + 1e-12

    s_ref = a.start_ref if a.start_ref is not None else first_sound(ref)
    s_grab = first_sound(grab)
    # Coarse alignment on 10 ms envelopes over the first 8 s of music, then fine on samples.
    hop = RATE // 100
    er = envelope(ref[int(s_ref * RATE):int((s_ref + 8) * RATE)], hop)
    eg = envelope(grab[max(0, int((s_grab - 1) * RATE)):int((s_grab + 9) * RATE)], hop)
    lag, _ = xcorr_lag(np.pad(er, (0, len(eg) - len(er))) if len(eg) > len(er) else er, eg, 200)
    offset = max(0, int((s_grab - 1) * RATE)) + lag * hop - int(s_ref * RATE)  # grab index = ref index + offset

    seconds = min(a.seconds, (len(ref) - s_ref * RATE) / RATE - 1, (len(grab) - offset - s_ref * RATE) / RATE - 1)
    if seconds < 8:
        sys.exit("pi_audio_compare: less than 8 s of music in common (recording too short or not aligned)")
    win = 4 * RATE
    times, lags, corrs = [], [], []
    t = 0.0
    center = 0  # follows the lag, so a speed error of a few % is still tracked
    while t + 4 <= seconds:
        r0 = int((s_ref + t) * RATE)
        rw = ref[r0:r0 + win]
        g0 = r0 + offset + center
        gw = grab[g0 - 400:g0 + win + 400]
        if g0 < 400 or len(gw) < win + 800 or np.std(rw) < 1e-3:
            t += 2
            continue
        # Envelopes at 2.5 ms, the reference masked where the grabber has holes (exact zeros): the
        # sample-level correlation of a recording that is 2/3 holes is too noisy for the lag.
        h = 20
        eg = envelope(gw, h)
        mask = eg > 1e-6
        if np.mean(mask) < 0.15:
            t += 2
            continue
        er = envelope(np.pad(rw, (400, 400)), h)
        best, bl = -2.0, 0
        for k in range(-400 // h, 400 // h + 1):
            seg = np.roll(er, k)
            m = mask & (np.arange(len(er)) >= 400 // h) & (np.arange(len(er)) < len(er) - 400 // h)
            a1, b1 = seg[m], eg[m]
            if len(a1) < 50:
                continue
            cc = np.corrcoef(a1, b1)[0, 1]
            if cc > best:
                best, bl = cc, k
        l, c = bl * h, best
        times.append(t)
        lags.append(center + l)
        corrs.append(c)
        center += int(round(l * 0.5))  # damped: a noisy window must not drag the next ones
        t += 2
    times = np.array(times)
    lags = np.array(lags, dtype=np.float64)
    slope = np.polyfit(times, lags / RATE, 1)[0] if len(times) >= 3 else 0.0
    ppm = slope * 1e6

    # Envelope similarity and dropouts (10 ms) over the aligned section.
    # The recording, re-cut 2 s at a time at the lag measured there (follows a speed error).
    r0 = int(s_ref * RATE)
    rs_parts, gs_parts = [], []
    for tt, lg in zip(times, lags):
        a0 = r0 + int(tt * RATE)
        g0 = a0 + offset + int(lg)
        part = grab[g0:g0 + 2 * RATE]
        if len(part) == 2 * RATE:
            rs_parts.append(ref[a0:a0 + 2 * RATE])
            gs_parts.append(part)
    rs = np.concatenate(rs_parts)
    gs = np.concatenate(gs_parts)
    er10 = envelope(rs, RATE // 100)
    eg10 = envelope(gs, RATE // 100)
    # Frames the grabber delivered at all (its holes are exact zeros), with a 10 ms guard on both sides.
    present = np.convolve((eg10 > 1e-6).astype(int), np.ones(3, int), "same") == 3
    loud = (er10 > 0.05) & present
    gain = np.median(eg10[loud] / er10[loud]) if np.any(loud) else 1.0
    dropouts = int(np.sum(loud & (eg10 < 0.1 * gain * er10)))
    env_corr = float(np.corrcoef(er10[present], eg10[present])[0, 1]) if np.sum(present) > 100 else float("nan")
    jr = np.max(np.abs(np.diff(rs)))
    keep = np.repeat(present, RATE // 100)[: len(gs) - 1]
    clicks = int(np.sum((np.abs(np.diff(gs))[: len(keep)] > 1.5 * jr / max(gain, 1e-3)) & keep[: len(gs) - 1]))

    result = {
        "ref_music_start_s": round(s_ref, 3),
        "grab_music_start_s": round((r0 + offset) / RATE, 3),
        "compared_s": round(seconds, 1),
        "windows": len(times),
        "window_corr_min": round(float(np.min(corrs)), 3) if corrs else None,
        "window_corr_median": round(float(np.median(corrs)), 3) if corrs else None,
        "lag_ms_first_last": [round(lags[0] / RATE * 1000, 2), round(lags[-1] / RATE * 1000, 2)] if len(lags) else None,
        "speed_error_ppm": round(ppm, 1),
        "envelope_corr": round(env_corr, 4),
        "dropout_frames_10ms": dropouts,
        "clicks": clicks,
        "level_ratio": round(float(gain), 3),
        "grabber_coverage": round(float(np.mean(present)), 3),
    }
    print(json.dumps(result, indent=1))
    if a.json:
        with open(a.json, "w") as f:
            json.dump(result, f, indent=1)


if __name__ == "__main__":
    main()
