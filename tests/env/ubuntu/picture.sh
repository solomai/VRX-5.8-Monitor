#!/usr/bin/env bash
# Live picture: channel, latency, losses. Turn on the transmitter and close VRX, takes half a minute.
exec python3 "$(dirname "$0")/../env.py" picture
