#!/usr/bin/env bash
# Builds the RPM and the source RPM from the checkout as it is, changes that
# aren't committed included. Needs git, rpm-build and the spec's BuildRequires.
# Usage: packaging/rpm/build.sh [output-dir]
set -euo pipefail

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
spec=$repo/packaging/rpm/textbook.spec
out=${1:-$repo/release}
name=$(rpmspec -q --srpm --qf '%{name}' "$spec")
version=$(rpmspec -q --srpm --qf '%{version}' "$spec")

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/SOURCES" "$out"

# What git tracks or would add, less what's deleted. The app takes its version
# from the folder the archive unpacks to.
epoch=${SOURCE_DATE_EPOCH:-$(git -C "$repo" log -1 --format=%ct)}
git -C "$repo" ls-files -z --cached --others --exclude-standard |
	while IFS= read -r -d '' file; do
		if [[ -e $repo/$file ]]; then printf '%s\0' "$file"; fi
	done |
	tar -C "$repo" --sort=name --mtime="@$epoch" --owner=0 --group=0 --numeric-owner \
		--transform="flags=r;s,^,$name-$version/," -czf "$work/SOURCES/$name-$version.tar.gz" \
		--null --files-from=-

rpmbuild --define "_topdir $work" -ba "$spec"
find "$work/RPMS" "$work/SRPMS" -name '*.rpm' -exec cp -- {} "$out/" \;
ls -1 -- "$out"/*.rpm
