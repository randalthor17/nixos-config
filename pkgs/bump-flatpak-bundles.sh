#!/usr/bin/env -S nix shell nixpkgs#bash nixpkgs#curl nixpkgs#jq nixpkgs#gawk nixpkgs#coreutils --command bash
# Bump the GitHub-release flatpak bundles in pkgs/flatpak-bundles.json to each
# repo's latest release. Run by .github/workflows/bump-flatpaks.yml, or locally:
#   ./pkgs/bump-flatpak-bundles.sh
# Locally the shebang brings curl, jq and awk via nix; in CI they are preinstalled.
# GITHUB_TOKEN (optional) raises the API rate limit.
set -euo pipefail

json="$(dirname "$0")/flatpak-bundles.json"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

api() {
  curl -fsSL ${GITHUB_TOKEN:+-H "Authorization: Bearer $GITHUB_TOKEN"} "https://api.github.com/$1"
}

for app in $(jq -r 'keys[]' "$json"); do
  repo=$(jq -r --arg a "$app" '.[$a].repo' "$json")
  suffix=$(jq -r --arg a "$app" '.[$a].asset' "$json")
  current=$(jq -r --arg a "$app" '.[$a].version' "$json")

  release=$(api "repos/$repo/releases/latest")
  tag=$(jq -r .tag_name <<<"$release")
  if [ "$tag" = "$current" ]; then
    echo "$app: $tag is current"
    continue
  fi

  url=$(jq -r --arg s "$suffix" '[.assets[] | select(.name | endswith($s))][0].browser_download_url // empty' <<<"$release")
  if [ -z "$url" ]; then
    echo "$app: $tag has no *$suffix asset, skipping" >&2
    continue
  fi
  name=$(basename "$url")

  # Hash from the release's SHA256SUMS when it has one (Nix re-checks the
  # download against it on rebuild); otherwise hash the file.
  sums=$(jq -r '[.assets[] | select(.name | test("^SHA256SUMS(\\.txt)?$"))][0].browser_download_url // empty' <<<"$release")
  sha256=""
  if [ -n "$sums" ]; then
    sha256=$(curl -fsSL "$sums" | awk -v n="$name" '{ f = $2; sub(/^\*/, "", f) } f == n { print $1 }')
  fi
  if [ -z "$sha256" ]; then
    curl -fsSL -o "$tmp/$name" "$url"
    sha256=$(sha256sum "$tmp/$name" | cut -d' ' -f1)
  fi

  echo "$app: $current -> $tag"
  jq --arg a "$app" --arg v "$tag" --arg u "$url" --arg h "$sha256" \
    '.[$a] += { version: $v, url: $u, sha256: $h }' "$json" >"$tmp/out.json"
  mv "$tmp/out.json" "$json"
done
