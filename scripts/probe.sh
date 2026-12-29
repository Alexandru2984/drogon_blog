#!/usr/bin/env bash
# Read what a visitor needs from a running blog: the page, every asset it names,
# and two answers that come from the database. /readyz can be fine while all of
# these fail. Sends GET requests only.
#
#   scripts/probe.sh [http://127.0.0.1:8092]
set -euo pipefail

url=${1:-http://127.0.0.1:8092}
fetch() { curl -fsS --max-time 10 "$url$1"; }

page=$(fetch /) || { echo "probe: the page does not load" >&2; exit 1; }
assets=$(grep -oE '(src|href)="/assets/[^"?#]+' <<<"$page" | cut -d'"' -f2 | sort -u)
[[ -n "$assets" ]] || { echo "probe: the page names no assets" >&2; exit 1; }
while read -r asset; do
    type=$(curl -fsS --max-time 10 -o /dev/null -w '%{content_type}' "$url$asset") ||
        { echo "probe: $asset does not load" >&2; exit 1; }
    [[ "$type" != text/html* ]] || { echo "probe: $asset is a page, not an asset" >&2; exit 1; }
done <<<"$assets"
grep -q '<feed' <<<"$(fetch /feed.xml)" || { echo "probe: the feed does not load" >&2; exit 1; }
grep -q '^ *[[{]' <<<"$(fetch '/posts?limit=1')" || { echo "probe: the list of posts does not load" >&2; exit 1; }
echo "probe passed: page, $(wc -l <<<"$assets") assets, feed, posts"
