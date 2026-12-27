#!/usr/bin/env bash
set -euo pipefail
umask 022
exec pwsh -NoProfile -File "$(dirname "$0")/build-libass.ps1" -WorkingDirectory "${1:-}"
