#!/bin/sh
# Downloads the release that builds selfhost/, checks it, and prints its path. From the repository
# root:
#   first=$(sh selfhost/first_compiler.sh) && sh selfhost/release.sh "$first"
# first-compiler.txt has the version and the hashes (6.1 of docs/spec/selfhost.md).
fail() {
    echo "first_compiler.sh: $*" >&2
    exit 1
}

list=selfhost/first-compiler.txt
[ -f "$list" ] || fail "run it from the root of the repository"
case "$(uname -s) $(uname -m)" in
    "Linux x86_64") name=dorothy-linux ;;
    "Darwin arm64") name=dorothy-macos ;;
    MINGW*x86_64 | MSYS*x86_64) name=dorothy-windows.exe ;;
    *) fail "no release has a program for $(uname -s) $(uname -m); build the version in C++" ;;
esac
version=$(grep '^v' "$list")
expected=$(awk -v name="$name" '$2 == name { print $1 }' "$list")
path=dist/$version/$name

# It gets its name only after the check.
mkdir -p "dist/$version" || exit 1
curl -fsSL --retry 3 -o "$path.new" "https://github.com/tombee-studio/dorothy/releases/download/$version/$name" ||
    fail "cannot download $name of $version"
if command -v sha256sum >/dev/null; then hash=$(sha256sum <"$path.new"); else hash=$(shasum -a 256 <"$path.new"); fi
hash=${hash%% *}
if [ "$hash" != "$expected" ]; then
    rm -f "$path.new"
    fail "$name of $version has the SHA-256 $hash, but $list says $expected"
fi
chmod +x "$path.new" && mv "$path.new" "$path" || exit 1
shown=$("$path" --version | tr -d '\r')
[ "$shown" = "dorothy ${version#v}" ] || fail "$path does not run, or shows another version: '$shown'"
echo "$path"
