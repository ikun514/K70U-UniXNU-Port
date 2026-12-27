#!/usr/bin/env bash
# The former workflow passes --os 17. Never fall back to its tablet image.
set -euo pipefail
DEVICE=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
if [[ $# == 1 && $1 == --check ]]; then
  exec "${PYTHON:-python3}" "$DEVICE/scripts/verify-rothko.py"
fi
echo "iOS 27.2.1 packaging unavailable: MT6989 kernel, UEFI and storage validation pending." >&2
exit 2
