#!/usr/bin/env bash
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
#
# Re-render this folder's diagrams. All the real work is in ../build-d2.sh.

export LC_ALL=C
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
exec "${here}/../../../../ctam/diagrams/build-d2.sh" "${here}"
