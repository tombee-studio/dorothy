#!/bin/sh
# Installs the Z3 that CI tests with from the official release, and sets DOROTHY_Z3
# for the following steps. All systems use the same version, since another one may
# give other results.
#   sh .github/install-z3.sh <directory>
set -eu
version=4.16.0
case $(uname -s) in
    Linux)  name=x64-glibc-2.39     sum=7288c49a5bd6dbafd7b0b0d1f65956b91672da24b08f09242919af159be3418e ;;
    Darwin) name=arm64-osx-15.7.3   sum=41828fa07d5cb77bfaee326e8e6dac074f26329c09c633f9e66012bb917cf8ae ;;
    *)      name=x64-win            sum=de4d813e47202394a093547dbdb5699ee076529aa853463e007539775cd7e836 ;;
esac
mkdir -p "$1"
cd "$1"
curl -fsSL --retry 3 -o z3.zip "https://github.com/Z3Prover/z3/releases/download/z3-$version/z3-$version-$name.zip"
if command -v sha256sum >/dev/null; then check=sha256sum; else check="shasum -a 256"; fi
echo "$sum  z3.zip" | $check -c -
# The Git Bash of the Windows runner has no unzip, but the tar of Windows reads zip files
case $(uname -s) in
    Linux|Darwin) unzip -q z3.zip ;;
    *)            "$(cygpath -u "$SYSTEMROOT")/System32/tar.exe" -xf z3.zip ;;
esac
program=$(pwd)/z3-$version-$name/bin/z3
if [ -f "$program.exe" ]; then program=$(cygpath -w "$program.exe"); fi
"$program" --version
if [ -n "${GITHUB_ENV:-}" ]; then echo "DOROTHY_Z3=$program" >>"$GITHUB_ENV"; fi
