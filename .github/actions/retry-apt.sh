#!/usr/bin/env bash
# Retry only APT download failures, including those from Playwright's installer.
set -eo pipefail
export LC_ALL=C
log=$(mktemp)
trap 'rm -f "$log"' EXIT
if bash -eo pipefail -c "$APT_SETUP" 2>&1 | tee "$log"; then
  exit 0
else
  status=$?
fi
# APT also returns 100 for missing packages and dpkg failures.
if ! grep -Eq '^[EW]: (Failed to fetch |Some index files failed to download|Unable to fetch some archives)' "$log"; then
  exit "$status"
fi
echo "::warning::APT download failed. Retrying in 10 seconds."
sleep 10
bash -eo pipefail -c "$APT_SETUP"
