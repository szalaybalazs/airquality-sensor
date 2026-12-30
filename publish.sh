#!/bin/bash
# Builds the ESPHome firmware and publishes it for all boards.
# Usage: AWS_PROFILE=personal ./publish.sh
set -euo pipefail
cd "$(dirname "$0")"

CONFIG=esphome/sen66.yaml
BUCKET=szalay-sensor-ota
SITE=https://ota.sensors.szalay.me/sen66

if grep -q '!secret' "$CONFIG"; then
  echo "$CONFIG uses a secret. The firmware is public, so it would leak." >&2
  exit 1
fi

VERSION=$(sed -n 's/^    version: "\([0-9.]*\)".*/\1/p' "$CONFIG")
[ -n "$VERSION" ] || { echo "No version found in $CONFIG" >&2; exit 1; }
KEY="sen66/sen66-$VERSION.bin"

FOUND=$(aws s3api list-objects-v2 --bucket "$BUCKET" --prefix "$KEY" --query 'length(Contents || `[]`)' --output text)
if [ "$FOUND" != 0 ]; then
  echo "Version $VERSION is already published. Raise the version in $CONFIG." >&2
  exit 1
fi

esphome compile "$CONFIG"
BIN=esphome/.esphome/build/sen66/build/firmware.ota.bin
MD5=$(openssl md5 -r "$BIN" | cut -d' ' -f1)

aws s3 cp "$BIN" "s3://$BUCKET/$KEY" --content-type application/octet-stream \
  --cache-control "public, max-age=31536000, immutable"

# Last, so boards never see a version that isn't there yet.
printf '{"name":"SEN66","version":"%s","builds":[{"chipFamily":"ESP32-C6","ota":{"path":"sen66-%s.bin","md5":"%s"}}]}\n' \
  "$VERSION" "$VERSION" "$MD5" |
  aws s3 cp - "s3://$BUCKET/sen66/manifest.json" --content-type application/json --cache-control no-cache

echo "Published $VERSION to $SITE/manifest.json"
