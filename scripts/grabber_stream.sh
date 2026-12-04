#!/bin/sh
# Streams the HDMI grabber (video + audio) to udp://127.0.0.1:23000 as MPEG-TS, so tools that have no
# camera/microphone permission (the Claude Code helper) can read it:
#   ffmpeg -i udp://127.0.0.1:23000 -frames:v 1 frame.png
#   ffmpeg -i udp://127.0.0.1:23000 -t 5 -vn audio.wav
# Run it from Terminal.app (macOS asks Terminal for Camera and Microphone access once). Ctrl+C stops it.
# Usage: scripts/grabber_stream.sh [device-name] [WxH] [fps]
DEV="${1:-USB3.0 Capture}"
SIZE="${2:-1920x1080}"
FPS="${3:-30.000030}"
PORT="${PORT:-23000}"
echo "Grabber '$DEV' $SIZE@$FPS -> udp://127.0.0.1:$PORT (Ctrl+C to stop)"
exec ffmpeg -hide_banner -loglevel warning \
  -f avfoundation -video_size "$SIZE" -framerate "$FPS" -pixel_format uyvy422 -i "$DEV:$DEV" \
  -c:v h264_videotoolbox -b:v 8M -g 30 -realtime 1 \
  -c:a aac -b:a 192k \
  -f mpegts "udp://127.0.0.1:$PORT?pkt_size=1316"
