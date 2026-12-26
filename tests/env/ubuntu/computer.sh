#!/usr/bin/env bash
# Does the PC keep up: CPU, video encoder and graphics card on a synthetic signal. No adapter needed, takes half a minute.
exec python3 "$(dirname "$0")/../env.py" computer
