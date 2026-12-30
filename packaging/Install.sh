#!/bin/sh
# Run after extracting all the files into a folder you want to keep.
set -eu
cd "$(dirname "$0")"
chmod u+x nfs4
python3 -I ./install-launcher.py
echo 'Added Need for Speed 4 to the applications menu.'
