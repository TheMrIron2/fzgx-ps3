#!/bin/sh
# Send a package to the PS3's /dev_hdd0/packages/ by FTP. The PS3 must be on, at the XMB, with its FTP server running.
# Usage: PS3_HOST=<address> tools/deploy.sh build/<name>.pkg
set -e
: "${PS3_HOST:?set PS3_HOST to the address of the PS3}"
[ -f "$1" ] || { echo "usage: PS3_HOST=<address> $0 <file.pkg>" >&2; exit 2; }
name=$(basename "$1")
curl -sS --connect-timeout 5 -T "$1" "ftp://$PS3_HOST/dev_hdd0/packages/$name"
size=$(wc -c < "$1" | tr -d ' ')
sent=$(curl -sS --connect-timeout 5 -I "ftp://$PS3_HOST/dev_hdd0/packages/$name" | tr -d '\r' | sed -n 's/^Content-Length: //p')
[ "$size" = "$sent" ] || { echo "size on the PS3: ${sent:-unknown}, expected $size" >&2; exit 1; }
echo "$name: $size bytes in /dev_hdd0/packages/"
