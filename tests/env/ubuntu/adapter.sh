#!/usr/bin/env bash
# Is the adapter ready: access, USB 3 port, losses at 40 MS/s. No transmitter needed, takes half a minute. VRX must be closed.
exec python3 "$(dirname "$0")/../env.py" adapter
