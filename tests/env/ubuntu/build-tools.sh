#!/usr/bin/env bash
# Is the PC ready to build: packages, git, disk space, tools. Changes nothing.
exec python3 "$(dirname "$0")/../env.py" build-tools
