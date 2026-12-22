#!/bin/sh
# Downloads the official STK 1.5 release once and puts its sha256 into the manifest.
set -e
cd "$(dirname "$0")"
URL=https://github.com/supertuxkart/stk-code/releases/download/1.5/SuperTuxKart-1.5-linux-x86_64.tar.gz
curl -L --fail -o /tmp/stk-1.5-data.tar.gz "$URL"
SUM=$(sha256sum /tmp/stk-1.5-data.tar.gz | cut -d' ' -f1)
sed -i "s/REPLACE_WITH_SHA256/$SUM/" org.k1.SuperTuxKartVR.yml
echo "sha256 set to $SUM"
